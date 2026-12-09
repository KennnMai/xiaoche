#ifndef CAR_CONTROL_H
#define CAR_CONTROL_H

#include "config.h"
#include "sensors.h"

typedef enum {
    RACE_FOLLOW, RACE_SEARCH, RACE_TURN_OUT, RACE_OFFSET,
    RACE_ALIGN, RACE_PASS, RACE_TURN_IN, RACE_SEEK, RACE_CROSS_IN,
    RACE_REJOIN_ALIGN, RACE_REJOIN, RACE_FINISH_RUN, RACE_DONE, RACE_FAULT
} RacePhase;

typedef enum {
    FAULT_NONE, FAULT_CONFIG, FAULT_SENSORS, FAULT_NO_LINE, FAULT_BLOCKED,
    FAULT_PHASE_TIMEOUT, FAULT_MOTOR, FAULT_RACE_TIMEOUT
} RaceFault;

typedef struct {
    uint32_t now;
    int32_t left_mm, right_mm;
    const SensorFrame *sensors;
} RaceInput;

typedef struct {
    int16_t left_mm_s, right_mm_s;
    bool brake;
} RaceDemand;

typedef struct {
    RacePhase phase;
    RaceFault fault;
    uint32_t started, phase_at, brake_until;
    uint32_t last_gray, last_echo, route_twice_mm;
    int32_t left_base, right_base, prev_left, prev_right;
    int32_t pass_mm;
    int16_t line_error;
    int8_t side, last_line_side;
    uint8_t near_cycles, stable_line, wide_line, normal_frames, lost_frames, search_pass;
} RaceControl;

bool Race_SensorsReady(const RaceInput *input);
void Race_Start(RaceControl *race, const RaceInput *input);
void Race_SetFault(RaceControl *race, RaceFault fault, uint32_t now);
RaceDemand Race_Step(RaceControl *race, const CarConfig *config, const RaceInput *input);
const char *Race_FaultName(RaceFault fault);

#endif
