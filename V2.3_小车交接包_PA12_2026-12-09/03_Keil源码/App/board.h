#ifndef CAR_BOARD_H
#define CAR_BOARD_H

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    uint32_t left;
    uint32_t right;
    uint16_t left_errors;
    uint16_t right_errors;
} BoardEncoder;

void Board_Init(void);
uint32_t Board_Millis(void);
void Board_Delay(uint32_t ms);
bool Board_KeyDown(void);
void Board_Display(uint8_t digit, bool dot);
void Board_Drive(int16_t left, int16_t right);
void Board_Coast(void);
void Board_Brake(void);
void Board_Encoders(BoardEncoder *result);
void Board_EchoTrigger(void);
bool Board_EchoFetch(uint16_t *pulse_us);
bool Board_GrayTransfer(uint8_t addr, const uint8_t *tx, uint8_t tx_n,
                        uint8_t *rx, uint8_t rx_n);
bool Board_TofTransfer(uint8_t addr, const uint8_t *tx, uint16_t tx_n,
                       uint8_t *rx, uint16_t rx_n);
void Board_LeftTofEnable(bool enable);
void Board_RightTofEnable(bool enable);
void Board_Print(const char *text);
bool Board_ReadChar(char *value);
void Board_FeedWatchdog(void);

#endif
