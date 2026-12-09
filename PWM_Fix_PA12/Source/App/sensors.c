#include "sensors.h"
#include "board.h"
#include "vl53l4cd_api.h"
#include <string.h>

#define TOF_LEFT_ADDRESS 0x30u
#define TOF_RIGHT_ADDRESS 0x31u

static SensorFrame frame;
static VL53L4CD_Object_t tof[2];
static uint32_t gray_next, gray_check, tof_next, echo_start;
static bool tof_online[2], echo_wait;
static unsigned next_tof;

static int32_t tof_write(uint16_t addr, uint8_t *data, uint16_t count)
{
    return Board_TofTransfer((uint8_t)(addr >> 1), data, count, NULL, 0) ? 0 : 1;
}

static int32_t tof_read(uint16_t addr, uint8_t *data, uint16_t count)
{
    bool ok = Board_TofTransfer((uint8_t)(addr >> 1), NULL, 0, data, count);
    if (!ok) memset(data, 0, count);
    return ok ? 0 : 1;
}

static int32_t tof_tick(void)
{
    return (int32_t)Board_Millis();
}

static bool tof_id(VL53L4CD_Object_t *device, uint8_t addr)
{
    uint16_t id = 0;
    device->IO.Address = (uint16_t)(addr << 1);
    return VL53L4CD_GetSensorId(device, &id) == 0u && id == VL53L4CD_ID;
}

static bool tof_configure(VL53L4CD_Object_t *device, uint8_t target)
{
    if (!tof_id(device, target)) {
        if (!tof_id(device, 0x29u) ||
            VL53L4CD_SetI2CAddress(device, (uint8_t)(target << 1)) != 0u ||
            !tof_id(device, target)) return false;
    }
    if (VL53L4CD_StopRanging(device) != 0u ||
        VL53L4CD_SensorInit(device) != 0u) return false;
    return VL53L4CD_SetRangeTiming(device, 33u, 0u) == 0u &&
           VL53L4CD_StartRanging(device) == 0u;
}

static bool gray_register(uint8_t command, uint8_t *result)
{
    return Board_GrayTransfer(frame.gray_address, &command, 1, result, 1);
}

static bool gray_setting(uint8_t command, uint8_t value)
{
    uint8_t tx[2] = {command, value};
    uint8_t check = 0;
    return Board_GrayTransfer(frame.gray_address, tx, 2, NULL, 0) &&
           gray_register(command, &check) && check == value;
}

static bool gray_setup(void)
{
    uint8_t addr, test, version, found = 0;
    for (addr = 0x48; addr <= 0x4F; ++addr) {
        frame.gray_address = addr;
        if (gray_register(0xAA, &test) && test == 0x66u) {
            if (found) {
                frame.gray_address = 0;
                return false;
            }
            found = addr;
        }
    }
    frame.gray_address = found;
    if (!found || !gray_register(0xC1, &version) || version < 0x36u ||
        !gray_setting(0xCE, 0xFFu) || !gray_setting(0xCF, 0xFFu)) {
        frame.gray_address = 0;
        return false;
    }
    return true;
}

static void poll_gray(uint32_t now)
{
    uint8_t command = 0xB0u;
    uint8_t normalization = 0, channels = 0, data[8], error = 0;
    if (!frame.gray_address || (int32_t)(now - gray_next) < 0) return;
    gray_next = now + 10u;
    if ((int32_t)(now - gray_check) >= 0) {
        gray_check = now + 200u;
        if (!gray_register(0xDE, &error) ||
            !gray_register(0xCF, &normalization) || normalization != 0xFFu ||
            !gray_register(0xCE, &channels) || channels != 0xFFu) {
            frame.gray_error = 0x80u;
            return;
        }
        frame.gray_error = (uint8_t)(error & 3u);
    }
    if (!frame.gray_error &&
        Board_GrayTransfer(frame.gray_address, &command, 1, data, sizeof(data))) {
        memcpy(frame.gray, data, sizeof(data));
        frame.gray_ms = Board_Millis();
        ++frame.gray_seq;
    }
}

static bool tof_read_block(uint8_t addr, uint16_t reg, uint8_t *rx, uint8_t count)
{
    uint8_t prefix[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    return Board_TofTransfer(addr, prefix, 2, rx, count);
}

static void poll_tof(unsigned side)
{
    RangeFrame *result = side ? &frame.right : &frame.left;
    uint8_t addr = side ? TOF_RIGHT_ADDRESS : TOF_LEFT_ADDRESS;
    uint8_t ready[2], data[15];
    uint16_t distance;
    if (!tof_online[side] || !tof_read_block(addr, VL53L4CD_GPIO_HV_MUX__CTRL, ready, 2))
        return;
    if ((ready[1] & 1u) != ((ready[0] & 0x10u) ? 0u : 1u)) return;
    /* One coherent burst. Raw range status 9 is the ST ULD's valid status 0. */
    if (!tof_read_block(addr, VL53L4CD_RESULT__RANGE_STATUS, data, sizeof(data)) ||
        VL53L4CD_ClearInterrupt(&tof[side]) != 0u) return;
    result->status = data[0] & 0x1Fu;
    distance = (uint16_t)(((uint16_t)data[13] << 8) | data[14]);
    result->mm = distance;
    result->valid = result->status == 9u && distance <= 1300u;
    result->stamp_ms = Board_Millis();
    ++result->seq;
}

static void poll_echo(uint32_t now)
{
    uint16_t us;
    if (echo_wait && Board_EchoFetch(&us)) {
        frame.front.mm = (uint16_t)(((uint32_t)us * 343u + 1000u) / 2000u);
        frame.front.valid = us >= 115u && us <= 23500u;
        frame.front.status = frame.front.valid ? 0u : 1u;
        frame.front.stamp_ms = now;
        ++frame.front.seq;
        echo_wait = false;
    }
    if (echo_wait && (uint32_t)(now - echo_start) >= 32u) {
        frame.front.valid = false;
        frame.front.mm = 0;
        frame.front.status = 2u; /* A completed cycle with no echo. */
        frame.front.stamp_ms = now;
        ++frame.front.seq;
        echo_wait = false;
    }
    if (!echo_wait && (uint32_t)(now - echo_start) >= 62u) {
        Board_EchoTrigger();
        echo_start = now;
        echo_wait = true;
    }
}

void Sensors_Init(void)
{
    unsigned i;
    Board_Coast();
    Board_LeftTofEnable(false);
    Board_RightTofEnable(false);
    Board_Delay(15u);
    memset(&frame, 0, sizeof(frame));
    memset(tof, 0, sizeof(tof));
    frame.left.status = frame.right.status = frame.front.status = 255u;
    for (i = 0; i < 2u; ++i) {
        tof[i].IO.GetTick = tof_tick;
        tof[i].IO.ReadReg = tof_read;
        tof[i].IO.WriteReg = tof_write;
        tof_online[i] = false;
    }
    /* A response with both LPn outputs low indicates a wiring fault. */
    if (!tof_id(&tof[1], 0x29u)) {
        Board_RightTofEnable(true);
        Board_Delay(5u);
        tof_online[1] = tof_configure(&tof[1], TOF_RIGHT_ADDRESS);
        Board_FeedWatchdog();
        if (!tof_online[1]) {
            Board_RightTofEnable(false);
            Board_Delay(5u);
        }
        /* A missing or failed right sensor can be isolated for left diagnostics. */
        if (tof_online[1] || !tof_id(&tof[1], 0x29u)) {
            Board_LeftTofEnable(true);
            Board_Delay(5u);
            tof_online[0] = tof_configure(&tof[0], TOF_LEFT_ADDRESS);
            if (!tof_online[0]) Board_LeftTofEnable(false);
        }
    }
    Board_FeedWatchdog();
    if (!gray_setup()) frame.gray_error = 0x80u;
    gray_next = gray_check = tof_next = Board_Millis();
    next_tof = 0;
    echo_start = Board_Millis() - 62u;
    echo_wait = false;
}

void Sensors_Poll(void)
{
    uint32_t now = Board_Millis();
    poll_echo(now);
    poll_gray(now);
    if ((int32_t)(now - tof_next) >= 0) {
        tof_next = now + 5u;
        poll_tof(next_tof);
        next_tof ^= 1u;
    }
}

const SensorFrame *Sensors_Get(void)
{
    return &frame;
}
