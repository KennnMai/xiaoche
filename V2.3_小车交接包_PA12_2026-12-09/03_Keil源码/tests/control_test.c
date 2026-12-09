#include "control.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static CarConfig cfg;
static SensorFrame sensors;
static RaceInput input;
static RaceControl race;
static RaceDemand demand;
static int32_t left_tenths, right_tenths;

static void dark(bool wide, bool visible)
{
    memset(sensors.gray, visible && wide ? 16 : 255, sizeof(sensors.gray));
    if (visible && !wide) sensors.gray[3] = sensors.gray[4] = 16;
}

static void begin(void)
{
    memset(&cfg, 0, sizeof(cfg));
    memset(&sensors, 0, sizeof(sensors));
    memset(&input, 0, sizeof(input));
    cfg.value[CFG_SPEED] = 180;
    cfg.value[CFG_FRONT] = 415;
    cfg.value[CFG_LTURN] = cfg.value[CFG_RTURN] = 220;
    cfg.value[CFG_GRAY_AHEAD] = 60;
    cfg.value[CFG_SIDE] = 1;
    input.sensors = &sensors;
    input.now = 1000;
    left_tenths = right_tenths = 0;
    demand = (RaceDemand){0, 0, false};
    dark(false, true);
    Race_Start(&race, &input);
}

static void tick(void)
{
    input.now += 10;
    left_tenths += demand.left_mm_s / 10;
    right_tenths += demand.right_mm_s / 10;
    input.left_mm = left_tenths / 10;
    input.right_mm = right_tenths / 10;
    sensors.gray_ms = input.now;
    ++sensors.gray_seq;
    sensors.front.stamp_ms = sensors.left.stamp_ms = sensors.right.stamp_ms = input.now;
    ++sensors.front.seq;
    ++sensors.left.seq;
    ++sensors.right.seq;
    demand = Race_Step(&race, &cfg, &input);
}

static void ticks(unsigned count)
{
    while (count--) tick();
}

static void detour(int side)
{
    unsigned i, seen = 0;
    begin();
    cfg.value[CFG_SIDE] = -side;
    if (side > 0) sensors.right = (RangeFrame){0, 0, 200, 9, true};
    else sensors.left = (RangeFrame){0, 0, 200, 9, true};
    sensors.front.valid = true;
    sensors.front.mm = 390;
    ticks(1);
    assert(race.phase == RACE_FOLLOW);
    ticks(1);
    assert(race.phase == RACE_TURN_OUT && race.side == side);
    assert(race.pass_mm == 601);
    assert(demand.brake);
    for (i = 0; i < 2200u; ++i) {
        seen |= 1u << race.phase;
        sensors.front.valid = false;
        sensors.left.valid = sensors.right.valid = false;
        if (race.phase == RACE_SEEK) {
            int32_t advance = (input.left_mm + input.right_mm - race.left_base - race.right_base) / 2;
            dark(false, advance > 265);
        } else dark(false, race.phase == RACE_REJOIN || race.phase == RACE_FOLLOW);
        tick();
        assert(race.phase != RACE_FAULT);
        if (race.phase == RACE_FOLLOW) break;
    }
    assert(race.phase == RACE_FOLLOW && i < 2200u);
    assert(seen & (1u << RACE_CROSS_IN));
    assert(seen & (1u << RACE_REJOIN_ALIGN));
    assert(seen & (1u << RACE_PASS));
}

int main(void)
{
    detour(1);
    detour(-1);
    puts("PASS detour left and right: odometry phases, actual line event, rejoin");
    begin();
    ticks(80);
    assert(race.phase == RACE_FOLLOW && demand.left_mm_s > 0);
    assert(!sensors.front.valid);
    puts("PASS completed cycles without ultrasonic echo do not assert a collision");
    sensors.front.valid = true;
    sensors.front.mm = 90;
    tick();
    assert(race.phase == RACE_FAULT && race.fault == FAULT_BLOCKED && demand.brake);
    puts("PASS close target commands brake");

    begin();
    sensors.front.valid = true;
    sensors.front.mm = 300;
    ticks(2);
    assert(race.phase == RACE_FAULT && race.fault == FAULT_BLOCKED);
    puts("PASS late obstacle reading halts before dogleg");

    begin();
    ticks(10);
    input.now += 230;
    sensors.gray_ms = sensors.front.stamp_ms = input.now;
    demand = Race_Step(&race, &cfg, &input);
    assert(race.phase == RACE_FAULT && race.fault == FAULT_SENSORS && demand.brake);
    puts("PASS stale ToF stream halts independently of no-target range status");

    begin();
    dark(false, false);
    ticks(400);
    assert(race.phase == RACE_FAULT && race.fault == FAULT_NO_LINE);
    puts("PASS bounded line search ends on missing line");

    begin();
    cfg.value[CFG_FINMIN] = 300;
    cfg.value[CFG_FINMAX] = 900;
    dark(true, true);
    ticks(50);
    assert(race.phase == RACE_FOLLOW);
    dark(false, true);
    ticks(190);
    assert(race.route_twice_mm / 2 >= 300);
    dark(true, true);
    ticks(3);
    assert(race.phase == RACE_DONE && demand.brake);
    puts("PASS wide mark stops in measured finish window, not on starting line");

    begin();
    input.now = race.started + 300000;
    tick();
    assert(race.phase == RACE_FAULT && race.fault == FAULT_RACE_TIMEOUT);
    puts("PASS 300-second run limit");

    begin();
    input.now = UINT32_MAX - 30;
    Race_Start(&race, &input);
    ticks(8);
    assert(race.phase == RACE_FOLLOW);
    puts("PASS clock rollover");
    return 0;
}
