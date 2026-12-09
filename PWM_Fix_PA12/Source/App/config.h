#ifndef CAR_CONFIG_H
#define CAR_CONFIG_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CFG_LCPR, CFG_RCPR, CFG_LCIRC, CFG_RCIRC,
    CFG_LMOTOR, CFG_RMOTOR, CFG_LENC, CFG_RENC, CFG_GRAYREV,
    CFG_LTURN, CFG_RTURN, CFG_TESTPWM, CFG_TESTMS,
    CFG_SPEED, CFG_MINPWM, CFG_FRONT, CFG_SIDE, CFG_GRAY_AHEAD,
    CFG_FINMIN, CFG_FINMAX, CFG_FINEXTRA, CFG_COUNT
} ConfigKey;

typedef struct {
    int32_t value[CFG_COUNT];
} CarConfig;

typedef struct {
    const char *name;
    int32_t minimum, maximum, initial;
} ConfigField;

extern const ConfigField config_fields[CFG_COUNT];
bool Config_Load(CarConfig *config);
bool Config_Save(const CarConfig *config);
bool Config_Set(CarConfig *config, const char *key, int32_t value);
bool Config_RaceReady(const CarConfig *config);

#endif
