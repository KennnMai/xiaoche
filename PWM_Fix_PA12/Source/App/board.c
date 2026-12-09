#include "board.h"
#include "stm32f10x.h"

#define BIT(n) (1u << (n))
#define PWM_PERIOD 7200u
#define TOF_SCL BIT(12) /* PA12 */
#define TOF_SDA BIT(5)
#define GRAY_SCL BIT(10)
#define GRAY_SDA BIT(11)
#define LEFT_LPN BIT(11) /* PA11 */
#define RIGHT_LPN BIT(1) /* PB1 */
#define ENC_L (BIT(12) | BIT(13))
#define ENC_R (BIT(3) | BIT(4))
#define ECHO BIT(14)
#define TRIG BIT(15)

static volatile uint32_t ms_now, last_pwm_ms;
static volatile uint32_t enc_count[2];
static volatile uint16_t enc_errors[2];
static uint8_t enc_old[2];
static volatile uint8_t echo_stage;
static volatile uint16_t echo_rise, echo_width;
static volatile uint8_t rx_head, rx_tail;
static volatile char rx_queue[256];

static uint32_t lock_irq(void)
{
    uint32_t saved = __get_PRIMASK();
    __disable_irq();
    return saved;
}

static void unlock_irq(uint32_t saved)
{
    if (saved == 0u) __enable_irq();
}

static void pin_mode(GPIO_TypeDef *port, uint8_t pin, uint32_t mode)
{
    volatile uint32_t *cfg = pin < 8u ? &port->CRL : &port->CRH;
    uint32_t shift = (pin & 7u) * 4u;
    *cfg = (*cfg & ~(15u << shift)) | (mode << shift);
}

static uint16_t us_stamp(void)
{
    return (uint16_t)TIM2->CNT;
}

static void delay_us(uint16_t us)
{
    uint16_t start = us_stamp();
    while ((uint16_t)(us_stamp() - start) < us) {}
}

static void pwm_values(uint16_t a, uint16_t b, uint16_t c, uint16_t d)
{
    /* Stage all four preloads together. Let the running timer latch them at
       its next overflow; UG here would restart CNT on every drive update. */
    TIM4->CR1 |= TIM_CR1_UDIS;
    TIM4->CCR1 = a;
    TIM4->CCR2 = b;
    TIM4->CCR3 = c;
    TIM4->CCR4 = d;
    TIM4->CR1 &= ~TIM_CR1_UDIS;
    last_pwm_ms = ms_now;
}

void SysTick_Handler(void)
{
    ++ms_now;
    if ((uint32_t)(ms_now - last_pwm_ms) >= 120u) pwm_values(0, 0, 0, 0);
}

uint32_t Board_Millis(void)
{
    return ms_now;
}

void Board_Delay(uint32_t ms)
{
    uint32_t start = ms_now;
    while ((uint32_t)(ms_now - start) < ms) {}
}

void Board_Drive(int16_t left, int16_t right)
{
    uint16_t a = (uint16_t)((uint32_t)(left < 0 ? -left : left) * PWM_PERIOD / 1000u);
    uint16_t b = (uint16_t)((uint32_t)(right < 0 ? -right : right) * PWM_PERIOD / 1000u);
    uint32_t irq = lock_irq();
    pwm_values(left > 0 ? a : 0u, left < 0 ? a : 0u,
               right > 0 ? b : 0u, right < 0 ? b : 0u);
    unlock_irq(irq);
}

void Board_Coast(void)
{
    Board_Drive(0, 0);
}

void Board_Brake(void)
{
    uint32_t irq = lock_irq();
    pwm_values(PWM_PERIOD, PWM_PERIOD, PWM_PERIOD, PWM_PERIOD);
    unlock_irq(irq);
}

bool Board_KeyDown(void)
{
    return (GPIOA->IDR & BIT(15)) == 0;
}

void Board_Display(uint8_t digit, bool dot)
{
    static const uint8_t code[10] = {0xC0,0xF9,0xA4,0xB0,0x99,0x92,0x82,0xF8,0x80,0x90};
    uint32_t bits = digit < 10u ? code[digit] : 0xFFu;
    if (dot) bits &= 0x7Fu;
    GPIOA->BSRR = bits | ((bits ^ 0xFFu) << 16);
}

static void update_encoder(unsigned wheel, uint8_t current)
{
    static const int8_t qdec[16] = {0,1,-1,0,-1,0,0,1,1,0,0,-1,0,-1,1,0};
    uint8_t previous = enc_old[wheel];
    enc_old[wheel] = current;
    if ((previous ^ current) == 3u) ++enc_errors[wheel];
    enc_count[wheel] += (uint32_t)(int32_t)qdec[(previous << 2) | current];
}

void EXTI3_IRQHandler(void)
{
    EXTI->PR = BIT(3);
    update_encoder(1, (uint8_t)((GPIOB->IDR >> 3) & 3u));
}

void EXTI4_IRQHandler(void)
{
    EXTI->PR = BIT(4);
    update_encoder(1, (uint8_t)((GPIOB->IDR >> 3) & 3u));
}

void EXTI15_10_IRQHandler(void)
{
    uint32_t pending = EXTI->PR & (ENC_L | ECHO);
    uint32_t pins = GPIOB->IDR;
    uint16_t stamp = us_stamp();
    EXTI->PR = pending;
    if (pending & ENC_L) update_encoder(0, (uint8_t)((pins >> 12) & 3u));
    if (pending & ECHO) {
        if (echo_stage == 1u && (pins & ECHO)) {
            echo_rise = stamp;
            echo_stage = 2;
        } else if (echo_stage == 2u && !(pins & ECHO)) {
            echo_width = (uint16_t)(stamp - echo_rise);
            echo_stage = 3;
        }
    }
}

void Board_Encoders(BoardEncoder *result)
{
    uint32_t irq = lock_irq();
    result->left = enc_count[0];
    result->right = enc_count[1];
    result->left_errors = enc_errors[0];
    result->right_errors = enc_errors[1];
    unlock_irq(irq);
}

void Board_EchoTrigger(void)
{
    uint32_t irq = lock_irq();
    EXTI->PR = ECHO;
    echo_stage = (GPIOB->IDR & ECHO) ? 0u : 1u;
    unlock_irq(irq);
    GPIOB->BSRR = TRIG;
    delay_us(12u);
    GPIOB->BRR = TRIG;
}

bool Board_EchoFetch(uint16_t *pulse_us)
{
    uint32_t irq = lock_irq();
    bool ready = echo_stage == 3u;
    if (ready) {
        *pulse_us = echo_width;
        echo_stage = 0;
    }
    unlock_irq(irq);
    return ready;
}

void USART1_IRQHandler(void)
{
    uint32_t status = USART1->SR;
    if (status & (USART_SR_RXNE | USART_SR_ORE | USART_SR_FE | USART_SR_NE)) {
        char value = (char)USART1->DR;
        uint8_t next = (uint8_t)(rx_head + 1u);
        if ((status & USART_SR_RXNE) && !(status & (USART_SR_FE | USART_SR_NE)) &&
            next != rx_tail) {
            rx_queue[rx_head] = value;
            rx_head = next;
        }
    }
}

bool Board_ReadChar(char *value)
{
    if (rx_tail == rx_head) return false;
    *value = rx_queue[rx_tail];
    ++rx_tail;
    return true;
}

void Board_Print(const char *text)
{
    while (*text) {
        while (!(USART1->SR & USART_SR_TXE)) {}
        USART1->DR = (uint8_t)*text++;
    }
}

static bool line_high(GPIO_TypeDef *port, uint32_t pin, uint16_t limit)
{
    uint16_t start = us_stamp();
    while (!(port->IDR & pin)) {
        if ((uint16_t)(us_stamp() - start) >= limit) return false;
    }
    return true;
}

static void recover_bus(GPIO_TypeDef *clock_port, uint32_t scl, uint32_t sda)
{
    uint8_t clocks;
    GPIOB->BSRR = sda;
    clock_port->BSRR = scl;
    if (!line_high(clock_port, scl, 100u) || (GPIOB->IDR & sda)) return;
    for (clocks = 0; clocks < 9u && !(GPIOB->IDR & sda); ++clocks) {
        clock_port->BRR = scl;
        delay_us(5);
        clock_port->BSRR = scl;
        if (!line_high(clock_port, scl, 100u)) return;
        delay_us(5);
    }
    clock_port->BRR = scl;
    GPIOB->BRR = sda;
    delay_us(5);
    clock_port->BSRR = scl;
    if (line_high(clock_port, scl, 100u)) delay_us(5);
    GPIOB->BSRR = sda;
}

static bool tof_clock(void)
{
    delay_us(5u);
    GPIOA->BSRR = TOF_SCL;
    if (!line_high(GPIOA, TOF_SCL, 110u)) return false;
    delay_us(5u);
    return true;
}

static bool tof_start(void)
{
    GPIOB->BSRR = TOF_SDA;
    if (!tof_clock() || !(GPIOB->IDR & TOF_SDA)) return false;
    GPIOB->BRR = TOF_SDA;
    delay_us(5u);
    GPIOA->BRR = TOF_SCL;
    return true;
}

static void tof_stop(void)
{
    GPIOA->BRR = TOF_SCL;
    GPIOB->BRR = TOF_SDA;
    (void)tof_clock();
    GPIOB->BSRR = TOF_SDA;
    delay_us(5u);
}

static bool tof_write(uint8_t value)
{
    uint8_t mask;
    bool ack;
    for (mask = 0x80u; mask; mask >>= 1) {
        if (value & mask) GPIOB->BSRR = TOF_SDA;
        else GPIOB->BRR = TOF_SDA;
        if (!tof_clock()) return false;
        GPIOA->BRR = TOF_SCL;
    }
    GPIOB->BSRR = TOF_SDA;
    if (!tof_clock()) return false;
    ack = !(GPIOB->IDR & TOF_SDA);
    GPIOA->BRR = TOF_SCL;
    return ack;
}

static bool tof_read(uint8_t *result, bool ack)
{
    uint8_t i, value = 0;
    GPIOB->BSRR = TOF_SDA;
    for (i = 0; i < 8u; ++i) {
        if (!tof_clock()) return false;
        value = (uint8_t)((value << 1) | ((GPIOB->IDR & TOF_SDA) ? 1u : 0u));
        GPIOA->BRR = TOF_SCL;
    }
    if (ack) GPIOB->BRR = TOF_SDA;
    if (!tof_clock()) return false;
    GPIOA->BRR = TOF_SCL;
    GPIOB->BSRR = TOF_SDA;
    *result = value;
    return true;
}

bool Board_TofTransfer(uint8_t addr, const uint8_t *tx, uint16_t tx_n,
                       uint8_t *rx, uint16_t rx_n)
{
    bool ok = true;
    unsigned i;
    if (tx_n) {
        ok = tof_start() && tof_write((uint8_t)(addr << 1));
        for (i = 0; ok && i < tx_n; ++i) ok = tof_write(tx[i]);
    }
    if (ok && rx_n) {
        ok = tof_start() && tof_write((uint8_t)((addr << 1) | 1u));
        for (i = 0; ok && i < rx_n; ++i) ok = tof_read(&rx[i], i + 1u < rx_n);
    }
    tof_stop();
    if (!ok) recover_bus(GPIOA, TOF_SCL, TOF_SDA);
    return ok;
}

void Board_LeftTofEnable(bool enable)
{
    if (enable) GPIOA->BSRR = LEFT_LPN;
    else GPIOA->BRR = LEFT_LPN;
}

void Board_RightTofEnable(bool enable)
{
    if (enable) GPIOB->BSRR = RIGHT_LPN;
    else GPIOB->BRR = RIGHT_LPN;
}

static void gray_bus_init(void)
{
    RCC->APB1RSTR |= RCC_APB1RSTR_I2C2RST;
    RCC->APB1RSTR &= ~RCC_APB1RSTR_I2C2RST;
    pin_mode(GPIOB, 10, 0x6);
    pin_mode(GPIOB, 11, 0x6);
    recover_bus(GPIOB, GRAY_SCL, GRAY_SDA);
    pin_mode(GPIOB, 10, 0xE);
    pin_mode(GPIOB, 11, 0xE);
    I2C2->CR2 = 36u;
    I2C2->CCR = 180u;
    I2C2->TRISE = 37u;
    I2C2->OAR1 = BIT(14);
    I2C2->CR1 = I2C_CR1_PE | I2C_CR1_ACK;
}

static bool gray_wait(uint32_t flag)
{
    uint16_t start = us_stamp();
    do {
        uint32_t status = I2C2->SR1;
        if (status & (I2C_SR1_AF | I2C_SR1_BERR | I2C_SR1_ARLO | I2C_SR1_OVR)) return false;
        if (status & flag) return true;
    } while ((uint16_t)(us_stamp() - start) < 1800u);
    return false;
}

static bool gray_start(uint8_t address)
{
    I2C2->CR1 |= I2C_CR1_START;
    if (!gray_wait(I2C_SR1_SB)) return false;
    I2C2->DR = address;
    return gray_wait(I2C_SR1_ADDR);
}

static void gray_clear_address(void)
{
    (void)I2C2->SR1;
    (void)I2C2->SR2;
}

bool Board_GrayTransfer(uint8_t addr, const uint8_t *tx, uint8_t tx_n,
                        uint8_t *rx, uint8_t rx_n)
{
    uint32_t irq;
    uint16_t start = us_stamp();
    uint8_t i;
    if (!tx_n || rx_n == 2u) return false;
    while (I2C2->SR2 & I2C_SR2_BUSY) {
        if ((uint16_t)(us_stamp() - start) >= 1800u) goto failed;
    }
    if (!gray_start((uint8_t)(addr << 1))) goto failed;
    gray_clear_address();
    for (i = 0; i < tx_n; ++i) {
        if (!gray_wait(I2C_SR1_TXE)) goto failed;
        I2C2->DR = tx[i];
    }
    if (!gray_wait(I2C_SR1_BTF)) goto failed;
    if (!rx_n) {
        I2C2->CR1 |= I2C_CR1_STOP;
        return true;
    }
    I2C2->CR1 |= I2C_CR1_ACK;
    if (!gray_start((uint8_t)((addr << 1) | 1u))) goto failed;
    if (rx_n == 1u) {
        irq = lock_irq();
        I2C2->CR1 &= ~I2C_CR1_ACK;
        gray_clear_address();
        I2C2->CR1 |= I2C_CR1_STOP;
        unlock_irq(irq);
        if (!gray_wait(I2C_SR1_RXNE)) goto failed;
        rx[0] = (uint8_t)I2C2->DR;
        return true;
    }
    gray_clear_address();
    while (rx_n > 3u) {
        if (!gray_wait(I2C_SR1_RXNE)) goto failed;
        *rx++ = (uint8_t)I2C2->DR;
        --rx_n;
    }
    if (!gray_wait(I2C_SR1_BTF)) goto failed;
    I2C2->CR1 &= ~I2C_CR1_ACK;
    *rx++ = (uint8_t)I2C2->DR;
    if (!gray_wait(I2C_SR1_BTF)) goto failed;
    irq = lock_irq();
    I2C2->CR1 |= I2C_CR1_STOP;
    *rx++ = (uint8_t)I2C2->DR;
    *rx = (uint8_t)I2C2->DR;
    unlock_irq(irq);
    return true;

failed:
    I2C2->CR1 |= I2C_CR1_STOP;
    gray_bus_init();
    return false;
}

void Board_FeedWatchdog(void)
{
    IWDG->KR = 0xAAAAu;
}

void Board_Init(void)
{
    unsigned pin;
    const uint32_t exti = ENC_L | ENC_R | ECHO;
    RCC->APB2ENR |= RCC_APB2ENR_AFIOEN | RCC_APB2ENR_IOPAEN |
                    RCC_APB2ENR_IOPBEN | RCC_APB2ENR_USART1EN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM2EN | RCC_APB1ENR_TIM4EN | RCC_APB1ENR_I2C2EN;
    GPIOB->BRR = 0x3C0u | TRIG;
    for (pin = 6; pin <= 9; ++pin) pin_mode(GPIOB, (uint8_t)pin, 0x2u);
    AFIO->MAPR = 0x02000000u; /* Hold SWD, release PA15/PB3/PB4 from JTAG. */
    GPIOA->BSRR = 0x80FFu;
    for (pin = 0; pin < 8; ++pin) pin_mode(GPIOA, (uint8_t)pin, 0x2u);
    pin_mode(GPIOA, 15, 0x8u);
    pin_mode(GPIOB, 3, 0x4u);
    pin_mode(GPIOB, 4, 0x4u);
    pin_mode(GPIOB, 12, 0x4u);
    pin_mode(GPIOB, 13, 0x4u);
    pin_mode(GPIOB, 14, 0x4u);
    pin_mode(GPIOB, 15, 0x2u);
    /* Both LPn outputs drive 3.3 V when enabled. Start with both sensors off. */
    GPIOA->BRR = LEFT_LPN;
    GPIOB->BRR = RIGHT_LPN;
    pin_mode(GPIOA, 11, 0x2u);
    pin_mode(GPIOB, 1, 0x2u);
    GPIOA->BSRR = TOF_SCL;
    GPIOB->BSRR = TOF_SDA | GRAY_SCL | GRAY_SDA;
    pin_mode(GPIOA, 12, 0x6u);
    pin_mode(GPIOB, 5, 0x6u);
    pin_mode(GPIOA, 9, 0xBu);
    pin_mode(GPIOA, 10, 0x4u);
    SystemCoreClockUpdate();
    /* APB1 timers and UART settings require the project's 72 MHz HSE clock. */
    if (SystemCoreClock != 72000000u) {
        Board_Display(9, true);
        for (;;) {}
    }
    TIM2->PSC = 71u;
    TIM2->ARR = 65535u;
    TIM2->EGR = TIM_EGR_UG;
    TIM2->CR1 = TIM_CR1_CEN;
    TIM4->CR1 = TIM_CR1_ARPE;
    TIM4->PSC = 0u;
    TIM4->ARR = PWM_PERIOD - 1u;
    TIM4->CCMR1 = TIM4->CCMR2 = 0x6868u;
    TIM4->CCER = 0x1111u;
    pwm_values(0, 0, 0, 0);
    /* One update while stopped loads PSC/ARR/CCR and initializes the phase. */
    TIM4->EGR = TIM_EGR_UG;
    TIM4->SR = 0u;
    TIM4->CR1 |= TIM_CR1_CEN;
    for (pin = 6; pin <= 9; ++pin) pin_mode(GPIOB, (uint8_t)pin, 0xAu);
    AFIO->EXTICR[0] = 0x1000u;
    AFIO->EXTICR[1] = 0x0001u;
    AFIO->EXTICR[3] = 0x0111u;
    enc_old[0] = (uint8_t)((GPIOB->IDR >> 12) & 3u);
    enc_old[1] = (uint8_t)((GPIOB->IDR >> 3) & 3u);
    EXTI->PR = exti;
    EXTI->RTSR = exti;
    EXTI->FTSR = exti;
    EXTI->IMR = exti;
    NVIC_SetPriority(EXTI3_IRQn, 1);
    NVIC_SetPriority(EXTI4_IRQn, 1);
    NVIC_SetPriority(EXTI15_10_IRQn, 1);
    NVIC_EnableIRQ(EXTI3_IRQn);
    NVIC_EnableIRQ(EXTI4_IRQn);
    NVIC_EnableIRQ(EXTI15_10_IRQn);
    USART1->BRR = 625u;
    USART1->CR1 = USART_CR1_UE | USART_CR1_TE | USART_CR1_RE | USART_CR1_RXNEIE;
    NVIC_SetPriority(USART1_IRQn, 3);
    NVIC_EnableIRQ(USART1_IRQn);
    SysTick_Config(72000u);
    NVIC_SetPriority(SysTick_IRQn, 2);
    recover_bus(GPIOA, TOF_SCL, TOF_SDA);
    gray_bus_init();
    IWDG->KR = 0x5555u;
    IWDG->PR = 6u;
    IWDG->RLR = 2047u;
    Board_FeedWatchdog();
    IWDG->KR = 0xCCCCu;
}
