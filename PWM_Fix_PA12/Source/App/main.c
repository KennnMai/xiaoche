#include "board.h"
#include "config.h"
#include "control.h"
#include "sensors.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { MODES = 7, PREP_MS = 3000, SETTLE_MS = 480, CONTROL_MS = 20 };
typedef enum { SELECTING, PREPARING, MOTION_TEST, SETTLING, RUNNING, RESULT } AppMode;

typedef struct {
    bool input, stable;
    uint32_t changed, held;
} Button;

typedef struct {
    uint32_t previous_count[2], previous_ms, wrong_since[2];
    int32_t integral[2];
    int16_t speed[2];
    int8_t direction[2];
    bool initialized;
} Drive;

static CarConfig config;
static BoardEncoder diagnostic_zero, movement_start, movement_stop;
static Drive drive;
static RaceControl race;
static AppMode mode;
static uint8_t menu = 1, result_digit = 8;
static uint32_t stage_at, last_report, next_control, last_race_ms;
static bool stream, command_overflow;
static char command[80], out[232], last_result[232];
static unsigned command_length;

static int32_t cap(int32_t value, int32_t lo, int32_t hi)
{
    if (value < lo) return lo;
    if (value > hi) return hi;
    return value;
}

static int32_t ticks_delta(uint32_t count, uint32_t baseline)
{
    return (int32_t)(count - baseline);
}

static int32_t distance_um(int32_t ticks, unsigned index)
{
    int32_t cpr = config.value[index ? CFG_RCPR : CFG_LCPR];
    int32_t circ = config.value[index ? CFG_RCIRC : CFG_LCIRC];
    int32_t sign = config.value[index ? CFG_RENC : CFG_LENC];
    int64_t distance;
    if (cpr < 20) return 0;
    distance = (int64_t)ticks * circ * 1000 * sign / cpr;
    if (distance > 1000000000) return 1000000000;
    if (distance < -1000000000) return -1000000000;
    return (int32_t)distance;
}

static RaceInput race_input(uint32_t now, BoardEncoder encoder)
{
    RaceInput in;
    in.now = now;
    in.sensors = Sensors_Get();
    in.left_mm = distance_um(ticks_delta(encoder.left, movement_start.left), 0) / 1000;
    in.right_mm = distance_um(ticks_delta(encoder.right, movement_start.right), 1) / 1000;
    return in;
}

static void motor_output(int16_t left, int16_t right)
{
    Board_Drive((int16_t)(left * config.value[CFG_LMOTOR]),
                (int16_t)(right * config.value[CFG_RMOTOR]));
}

static int16_t wheel_duty(Drive *d, unsigned i, int16_t target, uint32_t now, bool *good)
{
    int8_t direction = target > 0 ? 1 : (target < 0 ? -1 : 0);
    int32_t speed, goal, error, power;
    if (d->direction[i] != direction) {
        d->integral[i] = 0;
        d->direction[i] = direction;
        d->wrong_since[i] = now;
    }
    if (!direction) return 0;
    goal = target * direction;
    speed = d->speed[i] * direction;
    if (speed >= 15) d->wrong_since[i] = now;
    else if ((uint32_t)(now - d->wrong_since[i]) > 500u) *good = false;
    error = goal - speed;
    d->integral[i] = cap(d->integral[i] + error, -3300, 3300);
    power = config.value[CFG_MINPWM] * 10 + goal + error + d->integral[i] / 9;
    return (int16_t)(direction * cap(power, 0, 750));
}

static bool close_speed_loop(RaceDemand target, BoardEncoder encoder, uint32_t now)
{
    uint32_t elapsed = now - drive.previous_ms;
    bool good = true;
    int16_t left, right;
    if (!drive.initialized || target.brake || (!target.left_mm_s && !target.right_mm_s)) {
        memset(&drive, 0, sizeof(drive));
        drive.previous_count[0] = encoder.left;
        drive.previous_count[1] = encoder.right;
        drive.previous_ms = now;
        drive.initialized = true;
        if (target.brake) Board_Brake();
        else Board_Coast();
        if (target.brake || (!target.left_mm_s && !target.right_mm_s)) return true;
        elapsed = 0;
    }
    if (elapsed >= CONTROL_MS) {
        int32_t left_um = distance_um(ticks_delta(encoder.left, drive.previous_count[0]), 0);
        int32_t right_um = distance_um(ticks_delta(encoder.right, drive.previous_count[1]), 1);
        drive.speed[0] = (int16_t)cap(left_um / (int32_t)elapsed, -3000, 3000);
        drive.speed[1] = (int16_t)cap(right_um / (int32_t)elapsed, -3000, 3000);
        drive.previous_count[0] = encoder.left;
        drive.previous_count[1] = encoder.right;
        drive.previous_ms = now;
    }
    left = wheel_duty(&drive, 0, target.left_mm_s, now, &good);
    right = wheel_duty(&drive, 1, target.right_mm_s, now, &good);
    if (good) motor_output(left, right);
    return good;
}

static void select_menu(uint32_t now)
{
    mode = SELECTING;
    stage_at = now;
    Board_Coast();
}

static void show_result(uint32_t now, uint8_t digit, const char *message)
{
    Board_Brake();
    mode = RESULT;
    stage_at = now;
    result_digit = digit;
    (void)snprintf(last_result, sizeof(last_result), "%s", message);
    Board_Print(message);
}

static bool button_released(Button *key, uint32_t now, bool *long_press)
{
    bool down = Board_KeyDown();
    if (down != key->input) {
        key->input = down;
        key->changed = now;
    }
    if (key->input == key->stable || (uint32_t)(now - key->changed) < 22u) return false;
    key->stable = key->input;
    if (down) {
        key->held = now;
        return false;
    }
    *long_press = (uint32_t)(now - key->held) >= 1200u;
    return true;
}

static void begin_motion(uint32_t now)
{
    RaceInput in;
    if (menu == 7u && !Config_RaceReady(&config)) {
        show_result(now, 9u, "ERR CONFIG: set LCPR/RCPR/LTURN/RTURN and valid finish window\r\n");
        return;
    }
    Board_Encoders(&movement_start);
    if (menu == 7u) {
        in = race_input(now, movement_start);
        if (!Race_SensorsReady(&in)) {
            show_result(now, 9u, "ERR SENSOR: check DIAG grey, left ToF, right ToF, echo cycle\r\n");
            return;
        }
        memset(&drive, 0, sizeof(drive));
        Race_Start(&race, &in);
        next_control = last_race_ms = now;
        mode = RUNNING;
        Board_Print("RACE START\r\n");
    } else {
        mode = MOTION_TEST;
    }
    stage_at = now;
}

static void test_step(uint32_t now)
{
    int16_t pwm = (int16_t)(config.value[CFG_TESTPWM] * 10);
    int16_t left = pwm, right = pwm;
    const RangeFrame *front = &Sensors_Get()->front;
    if ((uint32_t)(now - stage_at) >= (uint32_t)config.value[CFG_TESTMS]) {
        Board_Brake();
        Board_Encoders(&movement_stop);
        stage_at = now;
        mode = SETTLING;
        return;
    }
    if (menu >= 4u && front->valid && front->seq &&
        (uint32_t)(now - front->stamp_ms) <= 150u && front->mm < 95u) {
        show_result(now, 9u, "ERR TEST_BLOCKED\r\n");
        return;
    }
    if (menu == 2u) right = 0;
    if (menu == 3u) left = 0;
    if (menu == 5u) left = (int16_t)-pwm;
    if (menu == 6u) right = (int16_t)-pwm;
    motor_output(left, right);
}

static void report_test(uint32_t now)
{
    BoardEncoder end;
    int32_t left, right;
    Board_Encoders(&end);
    left = ticks_delta(end.left, movement_start.left);
    right = ticks_delta(end.right, movement_start.right);
    (void)snprintf(out, sizeof(out),
        "TEST %u PWM=%ld MS=%ld POWERED_TICKS L=%ld R=%ld STOPPED_TICKS L=%ld R=%ld MM L=%ld R=%ld BAD L=%u R=%u\r\n",
        (unsigned)menu, (long)config.value[CFG_TESTPWM], (long)config.value[CFG_TESTMS],
        (long)ticks_delta(movement_stop.left, movement_start.left),
        (long)ticks_delta(movement_stop.right, movement_start.right),
        (long)left, (long)right, (long)(distance_um(left, 0) / 1000),
        (long)(distance_um(right, 1) / 1000),
        (unsigned)(uint16_t)(end.left_errors - movement_start.left_errors),
        (unsigned)(uint16_t)(end.right_errors - movement_start.right_errors));
    show_result(now, 8u, out);
}

static void race_step(uint32_t now)
{
    BoardEncoder encoder;
    RaceInput in;
    RaceDemand demand;
    RacePhase previous;
    if ((int32_t)(now - next_control) < 0) return;
    next_control = now + 10u;
    if ((uint32_t)(now - last_race_ms) > 85u) {
        show_result(now, 9u, "ERR CONTROL_DEADLINE\r\n");
        return;
    }
    last_race_ms = now;
    Board_Encoders(&encoder);
    in = race_input(now, encoder);
    previous = race.phase;
    demand = Race_Step(&race, &config, &in);
    if (!close_speed_loop(demand, encoder, now)) {
        Race_SetFault(&race, FAULT_MOTOR, now);
        Board_Brake();
    }
    if (race.phase == RACE_FAULT || race.phase == RACE_DONE) {
        (void)snprintf(out, sizeof(out), "%s %s ROUTE_MM=%lu ELAPSED_MS=%lu\r\n",
                       race.phase == RACE_DONE ? "FINISH" : "ERR",
                       Race_FaultName(race.fault), (unsigned long)(race.route_twice_mm / 2u),
                       (unsigned long)(now - race.started));
        show_result(now, race.phase == RACE_DONE ? 8u : 9u, out);
    } else if (stream && previous != race.phase) {
        (void)snprintf(out, sizeof(out), "PHASE %u ROUTE_MM=%lu\r\n",
                       (unsigned)race.phase, (unsigned long)(race.route_twice_mm / 2u));
        Board_Print(out);
    }
}

static void stop_from_button(uint32_t now)
{
    if (mode == RUNNING) {
        (void)snprintf(out, sizeof(out), "STOP KEY ROUTE_MM=%lu ELAPSED_MS=%lu\r\n",
                       (unsigned long)(race.route_twice_mm / 2u),
                       (unsigned long)(now - race.started));
        show_result(now, 8u, out);
    } else show_result(now, 8u, "STOP KEY\r\n");
}

static void print_status(void)
{
    const SensorFrame *s = Sensors_Get();
    BoardEncoder e;
    Board_Encoders(&e);
    (void)snprintf(out, sizeof(out),
        "ENC %ld %ld BAD %u %u | GRAY(%02X err=%02X) %u %u %u %u %u %u %u %u | TOF L=%d[%u] R=%d[%u] US=%d[%u] | frames=%lu/%lu/%lu/%lu\r\n",
        (long)ticks_delta(e.left, diagnostic_zero.left),
        (long)ticks_delta(e.right, diagnostic_zero.right),
        (unsigned)(uint16_t)(e.left_errors - diagnostic_zero.left_errors),
        (unsigned)(uint16_t)(e.right_errors - diagnostic_zero.right_errors),
        (unsigned)s->gray_address, (unsigned)s->gray_error,
        (unsigned)s->gray[0], (unsigned)s->gray[1], (unsigned)s->gray[2],
        (unsigned)s->gray[3], (unsigned)s->gray[4], (unsigned)s->gray[5],
        (unsigned)s->gray[6], (unsigned)s->gray[7],
        s->left.valid ? (int)s->left.mm : -1, (unsigned)s->left.status,
        s->right.valid ? (int)s->right.mm : -1, (unsigned)s->right.status,
        s->front.valid ? (int)s->front.mm : -1, (unsigned)s->front.status,
        (unsigned long)s->gray_seq, (unsigned long)s->left.seq,
        (unsigned long)s->right.seq, (unsigned long)s->front.seq);
    Board_Print(out);
}

static void print_config(void)
{
    unsigned i;
    for (i = 0; i < CFG_COUNT; ++i) {
        (void)snprintf(out, sizeof(out), "%s=%ld\r\n", config_fields[i].name,
                       (long)config.value[i]);
        Board_Print(out);
    }
}

static void run_command(char *text)
{
    char *key, *p, *end;
    long value;
    if (!strcmp(text, "HELP")) {
        Board_Print("HELP STATUS ZERO LAST SHOW SET <key> <int> SAVE DIAG QUIET SENSORS\r\n");
        Board_Print("PA15: tap 1-7, hold 1.2s then release to start, press to stop.\r\n");
    } else if (!strcmp(text, "STATUS")) print_status();
    else if (!strcmp(text, "LAST"))
        Board_Print(last_result[0] ? last_result : "No result since reset\r\n");
    else if (!strcmp(text, "ZERO")) {
        Board_Encoders(&diagnostic_zero);
        Board_Print("OK ZERO\r\n");
    } else if (!strcmp(text, "SHOW")) print_config();
    else if (!strcmp(text, "SAVE"))
        Board_Print(Config_Save(&config) ? "OK SAVED\r\n" : "ERR FLASH\r\n");
    else if (!strcmp(text, "SENSORS")) {
        Sensors_Init();
        Board_Print("OK SENSOR INIT; see STATUS\r\n");
    } else if (!strcmp(text, "DIAG") || !strcmp(text, "QUIET")) {
        stream = text[0] == 'D';
        Board_Print(stream ? "OK STREAM ON\r\n" : "OK STREAM OFF\r\n");
    } else if (!strncmp(text, "SET ", 4)) {
        key = text + 4;
        while (*key == ' ') ++key;
        p = strchr(key, ' ');
        if (!p) {
            Board_Print("ERR SET\r\n");
            return;
        }
        *p++ = '\0';
        value = strtol(p, &end, 10);
        if (end != p && *end == '\0' && Config_Set(&config, key, value))
            Board_Print("OK SET; SAVE to keep\r\n");
        else Board_Print("ERR SET value or key\r\n");
    } else if (*text) Board_Print("ERR COMMAND; HELP\r\n");
}

static void poll_console(void)
{
    char ch;
    unsigned i;
    for (i = 0; i < 64u && Board_ReadChar(&ch); ++i) {
        if (mode != SELECTING) {
            command_length = 0;
            command_overflow = false;
        } else if (ch == '\n' || ch == '\r') {
            if (command_overflow) Board_Print("ERR LINE_TOO_LONG\r\n");
            else if (command_length) {
                command[command_length] = '\0';
                run_command(command);
            }
            command_length = 0;
            command_overflow = false;
        } else if (ch >= ' ' && ch <= '~') {
            if (command_length < sizeof(command) - 1u) command[command_length++] = ch;
            else command_overflow = true;
        }
    }
}

int main(void)
{
    Button button = {false, false, 0, 0};
    bool allow_button = false;
    Board_Init();
    Board_Display(0u, false);
    (void)Config_Load(&config);
    Sensors_Init();
    Board_Encoders(&diagnostic_zero);
    select_menu(Board_Millis());
    Board_Print("V2.3 CAR PA12 PWMFIX 115200 8N1 | HELP for serial diagnostics\r\n");
    for (;;) {
        uint32_t now;
        bool held = false, release;
        Board_FeedWatchdog();
        Sensors_Poll();
        now = Board_Millis();
        if (!Board_KeyDown() && !button.stable) allow_button = true;
        release = button_released(&button, now, &held);
        if ((mode == PREPARING || mode == MOTION_TEST || mode == RUNNING) &&
            Board_KeyDown()) {
            stop_from_button(now);
            allow_button = false;
        }
        switch (mode) {
        case SELECTING:
            Board_Display(menu, false);
            poll_console();
            if (stream && (uint32_t)(now - last_report) >= 300u) {
                last_report = now;
                print_status();
            }
            if (release && allow_button) {
                if (held && menu == 1u) {
                    stream = !stream;
                    print_status();
                } else if (held) {
                    stage_at = Board_Millis();
                    mode = PREPARING;
                } else menu = menu == MODES ? 1u : (uint8_t)(menu + 1u);
            }
            break;
        case PREPARING:
            Board_Display(((now - stage_at) / 250u) & 1u ? menu : 255u, true);
            if ((uint32_t)(now - stage_at) >= PREP_MS) begin_motion(now);
            break;
        case MOTION_TEST:
            Board_Display(menu, true);
            test_step(now);
            break;
        case SETTLING:
            Board_Display(menu, true);
            if ((uint32_t)(now - stage_at) < 95u) Board_Brake();
            else Board_Coast();
            if ((uint32_t)(now - stage_at) >= SETTLE_MS) report_test(now);
            break;
        case RUNNING:
            Board_Display(menu, race.phase != RACE_FOLLOW);
            race_step(now);
            break;
        case RESULT:
            Board_Display(result_digit, false);
            if ((uint32_t)(now - stage_at) < 95u) Board_Brake();
            else Board_Coast();
            if (release && allow_button) select_menu(now);
            break;
        }
        if (mode != SELECTING) poll_console();
        /* Boot with the key held and a cancelled run both require another press. */
    }
}
