#include "config.h"
#include "board.h"
#include "stm32f10x.h"
#include <string.h>

const ConfigField config_fields[CFG_COUNT] = {
    {"LCPR", 0, 20000, 0}, {"RCPR", 0, 20000, 0},
    {"LCIRC", 90, 240, 151}, {"RCIRC", 90, 240, 151},
    {"LMOTOR", -1, 1, 1}, {"RMOTOR", -1, 1, -1},
    {"LENC", -1, 1, 1}, {"RENC", -1, 1, 1},
    {"GRAYREV", 0, 1, 0},
    {"LTURN", 0, 420, 0}, {"RTURN", 0, 420, 0},
    {"TESTPWM", 12, 75, 35}, {"TESTMS", 150, 2500, 500},
    {"SPEED", 100, 430, 180}, {"MINPWM", 5, 55, 20},
    {"FRONT", 370, 500, 415}, {"SIDE", -1, 1, 1}, {"GAHEAD", 15, 100, 60},
    {"FINMIN", 0, 60000, 0}, {"FINMAX", 0, 60000, 0},
    {"FINEXTRA", 0, 150, 0}
};

#define FLASH_SIZE_ADDRESS 0x1FFFF7E0u
#define PAGE_A 0x0800F800u
#define PAGE_B 0x0800FC00u
#define RECORD_MAGIC 0x56323303u
#define FLASH_ERRORS (FLASH_SR_PGERR | FLASH_SR_WRPRTERR)

typedef struct {
    uint32_t magic, sequence;
    CarConfig config;
    uint32_t checksum;
} ConfigRecord;

static bool field_valid(unsigned key, int32_t value)
{
    if (value < config_fields[key].minimum || value > config_fields[key].maximum)
        return false;
    if (key >= CFG_LMOTOR && key <= CFG_RENC) return value != 0;
    return true;
}

static bool valid_config(const CarConfig *config)
{
    unsigned i;
    for (i = 0; i < CFG_COUNT; ++i) {
        if (!field_valid(i, config->value[i])) return false;
    }
    return true;
}

static uint32_t checksum(const ConfigRecord *record)
{
    const uint8_t *bytes = (const uint8_t *)record;
    unsigned i;
    uint32_t value = 2166136261u;
    for (i = 0; i < sizeof(*record) - sizeof(record->checksum); ++i)
        value = (value ^ bytes[i]) * 16777619u;
    return value;
}

static bool valid_record(const ConfigRecord *record)
{
    return record->magic == RECORD_MAGIC && record->checksum == checksum(record) &&
           valid_config(&record->config);
}

static const ConfigRecord *current_record(void)
{
    const ConfigRecord *a = (const ConfigRecord *)PAGE_A;
    const ConfigRecord *b = (const ConfigRecord *)PAGE_B;
    if (*(const volatile uint16_t *)FLASH_SIZE_ADDRESS < 64u) return NULL;
    if (!valid_record(a)) return valid_record(b) ? b : NULL;
    if (!valid_record(b)) return a;
    return (int32_t)(b->sequence - a->sequence) > 0 ? b : a;
}

bool Config_Load(CarConfig *config)
{
    const ConfigRecord *record = current_record();
    unsigned i;
    if (record) {
        *config = record->config;
        return true;
    }
    for (i = 0; i < CFG_COUNT; ++i) config->value[i] = config_fields[i].initial;
    return false;
}

static bool flash_idle(void)
{
    uint32_t start = Board_Millis();
    while (FLASH->SR & FLASH_SR_BSY) {
        if ((uint32_t)(Board_Millis() - start) >= 150u) return false;
    }
    return (FLASH->SR & FLASH_ERRORS) == 0u;
}

bool Config_Save(const CarConfig *config)
{
    const ConfigRecord *old = current_record();
    uint32_t address = old == (const ConfigRecord *)PAGE_A ? PAGE_B : PAGE_A;
    uint32_t now;
    unsigned i;
    bool ok;
    ConfigRecord record;
    volatile uint16_t *destination = (volatile uint16_t *)address;
    const uint8_t *bytes = (const uint8_t *)&record;
    if (*(const volatile uint16_t *)FLASH_SIZE_ADDRESS < 64u || !valid_config(config))
        return false;
    if (old && memcmp(&old->config, config, sizeof(*config)) == 0) return true;
    record.magic = RECORD_MAGIC;
    record.sequence = old ? old->sequence + 1u : 1u;
    record.config = *config;
    record.checksum = checksum(&record);
    Board_Coast();
    Board_FeedWatchdog();
    now = Board_Millis();
    while (FLASH->SR & FLASH_SR_BSY) {
        if ((uint32_t)(Board_Millis() - now) >= 150u) return false;
    }
    if (FLASH->CR & FLASH_CR_LOCK) {
        FLASH->KEYR = 0x45670123u;
        FLASH->KEYR = 0xCDEF89ABu;
    }
    if (FLASH->CR & FLASH_CR_LOCK) return false;
    FLASH->SR = FLASH_ERRORS | FLASH_SR_EOP;
    FLASH->CR |= FLASH_CR_PER;
    FLASH->AR = address;
    FLASH->CR |= FLASH_CR_STRT;
    ok = flash_idle();
    FLASH->CR &= ~FLASH_CR_PER;
    FLASH->CR |= FLASH_CR_PG;
    /* Commit magic last; a reset before commit leaves the old page valid. */
    for (i = 2u; ok && i < sizeof(record) / 2u + 2u; ++i) {
        unsigned index = i % (sizeof(record) / 2u);
        destination[index] = (uint16_t)(bytes[index * 2u] | ((uint16_t)bytes[index * 2u + 1u] << 8));
        ok = flash_idle();
    }
    FLASH->CR &= ~FLASH_CR_PG;
    FLASH->CR |= FLASH_CR_LOCK;
    return ok && valid_record((const ConfigRecord *)address);
}

bool Config_Set(CarConfig *config, const char *key, int32_t value)
{
    unsigned i;
    for (i = 0; i < CFG_COUNT; ++i) {
        if (strcmp(config_fields[i].name, key) == 0) {
            if (!field_valid(i, value)) return false;
            config->value[i] = value;
            return true;
        }
    }
    return false;
}

bool Config_RaceReady(const CarConfig *config)
{
    return valid_config(config) &&
           config->value[CFG_LCPR] >= 20 && config->value[CFG_RCPR] >= 20 &&
           config->value[CFG_LTURN] >= 100 && config->value[CFG_RTURN] >= 100 &&
           ((config->value[CFG_FINMIN] == 0 && config->value[CFG_FINMAX] == 0) ||
            (config->value[CFG_FINMIN] > 0 &&
             config->value[CFG_FINMAX] > config->value[CFG_FINMIN]));
}
