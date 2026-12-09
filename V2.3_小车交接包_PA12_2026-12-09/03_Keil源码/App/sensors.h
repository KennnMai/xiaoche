#ifndef CAR_SENSORS_H
#define CAR_SENSORS_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t stamp_ms;
    uint32_t seq;
    uint16_t mm;
    uint8_t status;
    bool valid;
} RangeFrame;

typedef struct {
    uint8_t gray[8];
    uint8_t gray_address, gray_error;
    uint32_t gray_seq, gray_ms;
    RangeFrame left, right, front;
} SensorFrame;

void Sensors_Init(void);
void Sensors_Poll(void);
const SensorFrame *Sensors_Get(void);

#endif
