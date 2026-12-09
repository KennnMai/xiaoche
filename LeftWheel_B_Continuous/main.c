/* Physical LEFT motor is currently plugged into D157B channel B.
 * PB8 -> BIN1, PB9 -> BIN2. Channel A (PB6/PB7) stays low.
 * Open-loop 35% PWM after a 3-second countdown, no automatic time limit.
 * Baseboard PA15 red button latches STOP until reset/power cycle.
 * No encoder, range sensor, saved configuration, or RTOS is used.
 */
#include "stm32f10x.h"

#define BIT(n) (1u << (n))
#define PWM_PERIOD 7200u
#define DUTY_PERCENT 35u
#define MOTOR_DIRECTION (-1) /* -1: PB9 PWM, same as original default mode 3. */
#define START_DELAY_MS 3000u
#define OUTPUT_TIMEOUT_MS 120u

#if DUTY_PERCENT < 1 || DUTY_PERCENT > 75
#error "Use a duty cycle from 1 to 75 percent for this diagnostic."
#endif
#if MOTOR_DIRECTION != -1 && MOTOR_DIRECTION != 1
#error "MOTOR_DIRECTION must be -1 or +1."
#endif

static volatile uint32_t milliseconds;
static volatile uint32_t heartbeat;
static volatile uint8_t stop_latched;
static volatile uint8_t running;

static void pin_mode(GPIO_TypeDef *port, uint8_t pin, uint32_t mode)
{
    volatile uint32_t *reg = pin < 8u ? &port->CRL : &port->CRH;
    uint32_t shift = (pin & 7u) * 4u;
    *reg = (*reg & ~(15u << shift)) | (mode << shift);
}

static void stop_motor(void)
{
    TIM4->CCR3 = 0u;
    TIM4->CCR4 = 0u;
    running = 0u;
}

static uint8_t key_down(void)
{
    return (GPIOA->IDR & BIT(15)) == 0u;
}

static void display(uint8_t digit, uint8_t dot)
{
    static const uint8_t segments[10] = {
        0xC0u, 0xF9u, 0xA4u, 0xB0u, 0x99u,
        0x92u, 0x82u, 0xF8u, 0x80u, 0x90u
    };
    uint32_t bits = segments[digit];
    if (dot) bits &= ~BIT(7);
    GPIOA->BSRR = bits | ((bits ^ 0xFFu) << 16);
}

/* Any unexpected exception leaves both motor channels low and SWD available. */
void Default_Handler(void)
{
    __asm volatile ("cpsid i" ::: "memory");
    RCC->APB2ENR |= RCC_APB2ENR_IOPBEN;
    GPIOB->BRR = BIT(6) | BIT(7) | BIT(8) | BIT(9);
    pin_mode(GPIOB, 6u, 0x2u);
    pin_mode(GPIOB, 7u, 0x2u);
    pin_mode(GPIOB, 8u, 0x2u);
    pin_mode(GPIOB, 9u, 0x2u);
    for (;;) IWDG->KR = 0xAAAAu;
}

void SysTick_Handler(void)
{
    ++milliseconds;
    if (key_down()) stop_latched = 1u;
    if (running && (uint32_t)(milliseconds - heartbeat) >= OUTPUT_TIMEOUT_MS)
        stop_latched = 1u;
    if (stop_latched) stop_motor();
}

static void hardware_init(void)
{
    uint8_t pin;
    RCC->APB2ENR |= RCC_APB2ENR_AFIOEN | RCC_APB2ENR_IOPAEN |
                    RCC_APB2ENR_IOPBEN;
    RCC->APB1ENR |= RCC_APB1ENR_TIM4EN;
    GPIOB->BRR = BIT(6) | BIT(7) | BIT(8) | BIT(9);
    for (pin = 6u; pin <= 9u; ++pin) pin_mode(GPIOB, pin, 0x2u);
    /* Release PA15 from JTAG; keep PA13/PA14 SWD enabled. */
    AFIO->MAPR = 0x02000000u;
    GPIOA->BSRR = 0x80FFu;
    for (pin = 0u; pin < 8u; ++pin) pin_mode(GPIOA, pin, 0x2u);
    pin_mode(GPIOA, 15u, 0x8u); /* Input with pull-up, active low. */
    SystemCoreClockUpdate();
    if (SystemCoreClock != 72000000u) {
        display(9u, 1u);
        for (;;) IWDG->KR = 0xAAAAu;
    }
    /* Same 10 kHz PWM as the original firmware: TIM4 runs at 72 MHz. */
    TIM4->CR1 = 0u;
    TIM4->PSC = 0u;
    TIM4->ARR = PWM_PERIOD - 1u;
    TIM4->CCR1 = TIM4->CCR2 = TIM4->CCR3 = TIM4->CCR4 = 0u;
    TIM4->CCMR1 = 0u;
    TIM4->CCMR2 = 0x6868u; /* CH3/4 PWM mode 1, preloaded compare. */
    TIM4->CCER = 0x1100u;  /* Only CH3/4 enabled. */
    TIM4->EGR = TIM_EGR_UG;
    TIM4->CR1 = TIM_CR1_ARPE | TIM_CR1_CEN;
    pin_mode(GPIOB, 8u, 0xAu);
    pin_mode(GPIOB, 9u, 0xAu);
    /* PB6/PB7 deliberately remain GPIO outputs low. */
    if (SysTick_Config(SystemCoreClock / 1000u) != 0u) Default_Handler();
}

int main(void)
{
    hardware_init();
    for (;;) {
        uint32_t now = milliseconds;
        uint8_t request_run;
        IWDG->KR = 0xAAAAu; /* Also works if hardware watchdog was option-enabled. */
        if (key_down()) stop_latched = 1u;
        request_run = (uint8_t)(now >= START_DELAY_MS);

        /* A stop captured by SysTick cannot be overwritten by the main loop. */
        __asm volatile ("cpsid i" ::: "memory");
        heartbeat = now;
        if (stop_latched || !request_run) {
            stop_motor();
        } else {
#if MOTOR_DIRECTION < 0
            TIM4->CCR3 = 0u;
            TIM4->CCR4 = PWM_PERIOD * DUTY_PERCENT / 100u;
#else
            TIM4->CCR3 = PWM_PERIOD * DUTY_PERCENT / 100u;
            TIM4->CCR4 = 0u;
#endif
            running = 1u;
        }
        __asm volatile ("cpsie i" ::: "memory");

        if (stop_latched) display(8u, 0u);
        else if (now < START_DELAY_MS)
            display((uint8_t)((START_DELAY_MS - now + 999u) / 1000u),
                    (uint8_t)((now / 250u) & 1u));
        else display(3u, 0u);
        __asm volatile ("wfi");
    }
}
