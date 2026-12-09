#include "control.h"
#include <string.h>

enum {
    /* Design values for the new V2.3. Measurements and tuning are documented separately. */
    BRAKE_MS = 95,
    TIMER_LIMIT_MS = 300000,
    OBS_PROJECTION_MM = 181,
    CAR_LENGTH_MM = 180,
    DETOUR_TURN_DEG = 60,
    OFFSET_DIAGONAL_MM = 380,
    OFFSET_FORWARD_MM = 190,
    SEEK_LIMIT_MM = 570,
    FRONT_EMERGENCY_MM = 110,
    SIDE_EMERGENCY_MM = 75
};

typedef struct {
    int16_t error;
    uint8_t black;
    bool seen, centered;
} LineReading;

static int32_t bound(int32_t n, int32_t low, int32_t high)
{
    if (n < low) return low;
    if (n > high) return high;
    return n;
}

static int32_t magnitude(int32_t n)
{
    return n < 0 ? -n : n;
}

static bool fresh(const RangeFrame *sample, uint32_t now, uint32_t age)
{
    return sample->seq != 0u && (uint32_t)(now - sample->stamp_ms) <= age;
}

static bool near(const RangeFrame *sample, uint32_t now, uint16_t limit)
{
    return fresh(sample, now, 160u) && sample->valid && sample->mm <= limit;
}

bool Race_SensorsReady(const RaceInput *in)
{
    const SensorFrame *s = in->sensors;
    return s->gray_seq != 0u && !s->gray_error &&
           (uint32_t)(in->now - s->gray_ms) <= 65u &&
           fresh(&s->left, in->now, 220u) && fresh(&s->right, in->now, 220u) &&
           fresh(&s->front, in->now, 160u);
}

static LineReading line_reading(const CarConfig *cfg, const SensorFrame *s)
{
    unsigned i;
    int32_t weight = 0, weighted = 0;
    LineReading line = {0, 0, false, false};
    for (i = 0; i < 8u; ++i) {
        uint8_t value = s->gray[cfg->value[CFG_GRAYREV] ? 7u - i : i];
        int16_t strength = value < 175u ? (int16_t)(175u - value) : 0;
        if (value <= 95u) ++line.black;
        weighted += (int32_t)strength * ((int32_t)i * 12 - 42);
        weight += strength;
    }
    line.seen = weight >= 85 && line.black > 0u;
    if (line.seen) line.error = (int16_t)(weighted / weight);
    line.centered = line.seen && line.black < 7u && magnitude(line.error) <= 16;
    return line;
}

static RaceDemand stop(bool brake)
{
    RaceDemand result = {0, 0, brake};
    return result;
}

static void begin_phase(RaceControl *r, RacePhase phase, const RaceInput *in, bool brake)
{
    r->phase = phase;
    r->phase_at = in->now;
    r->brake_until = in->now + (brake ? BRAKE_MS : 0u);
    r->left_base = in->left_mm;
    r->right_base = in->right_mm;
    r->stable_line = r->wide_line = r->lost_frames = 0;
}

static RaceDemand transition(RaceControl *r, RacePhase phase, const RaceInput *in)
{
    begin_phase(r, phase, in, true);
    return stop(true);
}

void Race_Start(RaceControl *r, const RaceInput *in)
{
    memset(r, 0, sizeof(*r));
    r->started = in->now;
    r->prev_left = in->left_mm;
    r->prev_right = in->right_mm;
    r->last_line_side = 1;
    begin_phase(r, RACE_FOLLOW, in, false);
}

void Race_SetFault(RaceControl *r, RaceFault fault, uint32_t now)
{
    if (r->phase != RACE_FAULT) {
        r->phase = RACE_FAULT;
        r->fault = fault;
        r->brake_until = now + BRAKE_MS;
    }
}

static RaceDemand fail(RaceControl *r, RaceFault fault, uint32_t now)
{
    Race_SetFault(r, fault, now);
    return stop(true);
}

static int8_t choose_side(const RaceInput *in, const CarConfig *cfg)
{
    const RangeFrame *left = &in->sensors->left;
    const RangeFrame *right = &in->sensors->right;
    bool blocked_left = near(left, in->now, 290u);
    bool blocked_right = near(right, in->now, 290u);
    if (blocked_left && blocked_right) return 0;
    if (blocked_left) return -1;
    if (blocked_right) return 1;
    if (left->valid && right->valid && fresh(left, in->now, 160u) &&
        fresh(right, in->now, 160u) &&
        magnitude((int32_t)left->mm - right->mm) >= 90)
        return left->mm > right->mm ? 1 : -1;
    return (int8_t)cfg->value[CFG_SIDE];
}

static bool obstacle_translation(const RaceInput *in)
{
    return near(&in->sensors->front, in->now, FRONT_EMERGENCY_MM) ||
           near(&in->sensors->left, in->now, SIDE_EMERGENCY_MM) ||
           near(&in->sensors->right, in->now, SIDE_EMERGENCY_MM);
}

static bool finish_armed(const RaceControl *r, const CarConfig *cfg)
{
    uint32_t route = r->route_twice_mm / 2u;
    return r->normal_frames >= 10u && cfg->value[CFG_FINMIN] > 0 &&
           route >= (uint32_t)cfg->value[CFG_FINMIN] &&
           route <= (uint32_t)cfg->value[CFG_FINMAX];
}

static RaceDemand follow(RaceControl *r, const CarConfig *cfg, const RaceInput *in,
                         LineReading line, bool new_gray)
{
    const SensorFrame *s = in->sensors;
    RaceDemand demand;
    int32_t speed = cfg->value[CFG_SPEED];
    int32_t correction, derivative = 0;
    if (obstacle_translation(in)) return fail(r, FAULT_BLOCKED, in->now);
    if (r->near_cycles >= 2u && near(&s->front, in->now, (uint16_t)cfg->value[CFG_FRONT])) {
        /*
         * The dogleg needs room before the obstacle. A later trigger, e.g. a
         * cutout reflecting late, results in a controlled stop.
         */
        if (s->front.mm < 350u) return fail(r, FAULT_BLOCKED, in->now);
        r->side = choose_side(in, cfg);
        if (!r->side) return fail(r, FAULT_BLOCKED, in->now);
        r->pass_mm = bound((int32_t)s->front.mm + OBS_PROJECTION_MM +
                           CAR_LENGTH_MM + 40 - OFFSET_FORWARD_MM, 160, 800);
        return transition(r, RACE_TURN_OUT, in);
    }
    if (new_gray) {
        if (line.black >= 7u && finish_armed(r, cfg)) ++r->wide_line;
        else r->wide_line = 0;
        if (line.seen && line.black < 7u && r->normal_frames < 20u) ++r->normal_frames;
        if (!line.seen) {
            ++r->lost_frames;
        } else {
            r->lost_frames = 0;
            if (line.black < 7u) {
                derivative = line.error - r->line_error;
                r->line_error = line.error;
                if (magnitude(line.error) > 4) r->last_line_side = line.error < 0 ? 1 : -1;
            }
        }
    }
    if (r->wide_line >= 3u)
        return transition(r, cfg->value[CFG_FINEXTRA] ? RACE_FINISH_RUN : RACE_DONE, in);
    if (r->lost_frames >= 4u) {
        r->side = r->last_line_side;
        r->search_pass = 0;
        return transition(r, RACE_SEARCH, in);
    }
    if (!line.seen || line.black >= 7u) speed = bound(speed, 80, 120);
    else speed = bound(speed - magnitude(r->line_error) * 2, 90, speed);
    if (near(&s->left, in->now, 190u) || near(&s->right, in->now, 190u) || r->near_cycles)
        speed = bound(speed, 80, 135);
    correction = bound((int32_t)r->line_error * 5 + derivative * 3,
                       -(speed - 45), speed - 45);
    demand.left_mm_s = (int16_t)(speed + correction);
    demand.right_mm_s = (int16_t)(speed - correction);
    demand.brake = false;
    return demand;
}

static RaceDemand straight(const RaceControl *r, const RaceInput *in, int32_t speed)
{
    int32_t left = in->left_mm - r->left_base;
    int32_t right = in->right_mm - r->right_base;
    int32_t correction = bound((left - right) * 3, -45, 45);
    RaceDemand result;
    result.left_mm_s = (int16_t)(speed - correction);
    result.right_mm_s = (int16_t)(speed + correction);
    result.brake = false;
    return result;
}

static RaceDemand spin(const RaceControl *r, const CarConfig *cfg, const RaceInput *in,
                       int8_t direction, int32_t angle)
{
    RaceDemand result;
    int32_t differential = direction * ((in->right_mm - r->right_base) -
                                         (in->left_mm - r->left_base));
    int32_t target = cfg->value[direction > 0 ? CFG_LTURN : CFG_RTURN] * angle / 90;
    int32_t speed;
    if (differential >= target) return stop(false);
    speed = bound((target - differential) * 2, 65, 110);
    result.left_mm_s = (int16_t)(-direction * speed);
    result.right_mm_s = (int16_t)(direction * speed);
    result.brake = false;
    return result;
}

static RaceDemand turn(RaceControl *r, const CarConfig *cfg, const RaceInput *in,
                       int8_t side, RacePhase next)
{
    RaceDemand demand = spin(r, cfg, in, side, DETOUR_TURN_DEG);
    if (!demand.left_mm_s && !demand.right_mm_s) return transition(r, next, in);
    return demand;
}

static bool translation(RacePhase phase)
{
    return phase == RACE_FOLLOW || phase == RACE_OFFSET || phase == RACE_PASS ||
           phase == RACE_SEEK || phase == RACE_CROSS_IN || phase == RACE_FINISH_RUN;
}

RaceDemand Race_Step(RaceControl *r, const CarConfig *cfg, const RaceInput *in)
{
    const SensorFrame *s = in->sensors;
    LineReading line = line_reading(cfg, s);
    bool new_gray = s->gray_seq != r->last_gray;
    int32_t advance = (in->left_mm - r->left_base + in->right_mm - r->right_base) / 2;
    int32_t moved = in->left_mm - r->prev_left + in->right_mm - r->prev_right;
    int32_t age = (int32_t)(in->now - r->phase_at);
    RaceDemand demand;
    r->last_gray = s->gray_seq;
    r->prev_left = in->left_mm;
    r->prev_right = in->right_mm;
    if (translation(r->phase) && moved > 0) r->route_twice_mm += (uint32_t)moved;
    if (r->phase == RACE_DONE || r->phase == RACE_FAULT)
        return stop((int32_t)(in->now - r->brake_until) < 0);
    if ((uint32_t)(in->now - r->started) >= TIMER_LIMIT_MS)
        return fail(r, FAULT_RACE_TIMEOUT, in->now);
    if (!Race_SensorsReady(in)) return fail(r, FAULT_SENSORS, in->now);
    if (s->front.seq != r->last_echo) {
        r->last_echo = s->front.seq;
        if (near(&s->front, in->now, (uint16_t)cfg->value[CFG_FRONT])) {
            if (r->near_cycles < 2u) ++r->near_cycles;
        } else r->near_cycles = 0;
    }
    if ((int32_t)(in->now - r->brake_until) < 0) {
        r->left_base = in->left_mm;
        r->right_base = in->right_mm;
        return stop(true);
    }
    if (new_gray) {
        if (line.centered) {
            if (r->stable_line < 3u) ++r->stable_line;
        } else r->stable_line = 0;
    }
    if (translation(r->phase) && obstacle_translation(in))
        return fail(r, FAULT_BLOCKED, in->now);
    if (r->phase != RACE_FOLLOW && age >= 6500)
        return fail(r, r->phase == RACE_SEARCH || r->phase == RACE_SEEK ||
                       r->phase == RACE_REJOIN ? FAULT_NO_LINE : FAULT_PHASE_TIMEOUT, in->now);
    switch (r->phase) {
    case RACE_FOLLOW:
        return follow(r, cfg, in, line, new_gray);
    case RACE_SEARCH:
    case RACE_REJOIN:
        if (r->stable_line >= 3u) {
            r->line_error = line.error;
            r->near_cycles = 0;
            return transition(r, RACE_FOLLOW, in);
        }
        if (obstacle_translation(in)) return fail(r, FAULT_BLOCKED, in->now);
        demand = spin(r, cfg, in, r->side, r->search_pass ? 50 : 25);
        if (demand.left_mm_s || demand.right_mm_s) return demand;
        if (r->search_pass) return fail(r, FAULT_NO_LINE, in->now);
        r->search_pass = 1;
        r->side = (int8_t)-r->side;
        return transition(r, r->phase, in);
    case RACE_TURN_OUT:
        if (near(&s->front, in->now, 70u)) return fail(r, FAULT_BLOCKED, in->now);
        return turn(r, cfg, in, r->side, RACE_OFFSET);
    case RACE_OFFSET:
        if (advance >= OFFSET_DIAGONAL_MM) return transition(r, RACE_ALIGN, in);
        return straight(r, in, bound((OFFSET_DIAGONAL_MM - advance) * 3, 95, 155));
    case RACE_ALIGN:
        if (obstacle_translation(in)) return fail(r, FAULT_BLOCKED, in->now);
        return turn(r, cfg, in, (int8_t)-r->side, RACE_PASS);
    case RACE_PASS:
        if (advance >= r->pass_mm) return transition(r, RACE_TURN_IN, in);
        return straight(r, in, bound((r->pass_mm - advance) * 3, 95, 155));
    case RACE_TURN_IN:
        if (obstacle_translation(in)) return fail(r, FAULT_BLOCKED, in->now);
        return turn(r, cfg, in, (int8_t)-r->side, RACE_SEEK);
    case RACE_SEEK:
        if (new_gray) {
            if (advance >= 80 && line.centered) ++r->lost_frames;
            else r->lost_frames = 0;
        }
        if (r->lost_frames >= 3u) return transition(r, RACE_CROSS_IN, in);
        if (advance >= SEEK_LIMIT_MM) return fail(r, FAULT_NO_LINE, in->now);
        return straight(r, in, 105);
    case RACE_CROSS_IN:
        if (advance >= cfg->value[CFG_GRAY_AHEAD]) return transition(r, RACE_REJOIN_ALIGN, in);
        return straight(r, in, 90);
    case RACE_REJOIN_ALIGN:
        if (obstacle_translation(in)) return fail(r, FAULT_BLOCKED, in->now);
        r->search_pass = 0;
        return turn(r, cfg, in, r->side, RACE_REJOIN);
    case RACE_FINISH_RUN:
        if (advance >= cfg->value[CFG_FINEXTRA]) return transition(r, RACE_DONE, in);
        return straight(r, in, 95);
    default:
        return fail(r, FAULT_CONFIG, in->now);
    }
}

const char *Race_FaultName(RaceFault fault)
{
    static const char *const names[] = {"NONE", "CONFIG", "SENSOR", "NO_LINE",
        "BLOCKED", "PHASE_TIMEOUT", "MOTOR_OR_ENCODER", "RACE_TIMEOUT"};
    return fault <= FAULT_RACE_TIMEOUT ? names[fault] : "UNKNOWN";
}
