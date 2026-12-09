/* Host register model: production motor functions are inserted verbatim.
 * The model implements preload latching and UG counter reset, not MCU timing.
 * It does not replace an oscilloscope or an on-board motor test.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PWM_PERIOD 7200u
#define TIM_CR1_CEN 1u
#define TIM_CR1_UDIS 2u
#define TIM_CR1_ARPE 128u
#define TIM_EGR_UG 1u
typedef struct {
    volatile uint32_t CR1, CCR1, CCR2, CCR3, CCR4, EGR, CNT;
} TimerModel;
static TimerModel timer;
#define TIM4 (&timer)
static volatile uint32_t ms_now, last_pwm_ms;
static uint32_t irq_mask, active[4];
static uint32_t lock_irq(void) { uint32_t old = irq_mask; irq_mask = 1u; return old; }
static void unlock_irq(uint32_t saved) { if (saved == 0u) irq_mask = 0u; }

/* PRODUCTION_FUNCTIONS */

static void latch(void)
{
    active[0] = timer.CCR1;
    active[1] = timer.CCR2;
    active[2] = timer.CCR3;
    active[3] = timer.CCR4;
}

static void service_ug(void)
{
    if (timer.EGR & TIM_EGR_UG) {
        timer.CNT = 0u;
        if (!(timer.CR1 & TIM_CR1_UDIS)) latch();
        timer.EGR = 0u;
    }
}

static void step(void)
{
    if (++timer.CNT == PWM_PERIOD) {
        timer.CNT = 0u;
        if (!(timer.CR1 & TIM_CR1_UDIS)) latch();
    }
}

static void period(void)
{
    unsigned n;
    for (n = 0; n < PWM_PERIOD; ++n) step();
}

static void reset_model(void)
{
    memset(&timer, 0, sizeof(timer));
    memset(active, 0, sizeof(active));
    timer.CR1 = TIM_CR1_CEN | TIM_CR1_ARPE;
    ms_now = last_pwm_ms = irq_mask = 0u;
}

#define CHECK(condition,message) do { if (!(condition)) { puts("FAIL " message); return 1; } } while (0)

int main(void)
{
    unsigned i, j;
    static const unsigned cadence[] = {1u, 17u, 71u, 2033u};
    reset_model();
    timer.CNT = 1234u;
    Board_Drive(0, -350);
    service_ug();
    CHECK(timer.CNT == 1234u, "PWM counter reset by duty update");
    CHECK(irq_mask == 0u, "interrupt mask not restored");
    CHECK(active[3] == 0u, "preload became active before overflow");
    period();
    CHECK(active[0] == 0u && active[1] == 0u && active[2] == 0u && active[3] == 2520u,
          "mode-3 default B reverse output incorrect");
    puts("PASS drive update preserves timer phase; B reverse latches at overflow");

    for (j = 0; j < sizeof(cadence)/sizeof(cadence[0]); ++j) {
        unsigned high = 0u;
        for (i = 0; i < 10u * PWM_PERIOD; ++i) {
            if (i % cadence[j] == 0u) { Board_Drive(0, -350); service_ug(); }
            high += timer.CNT < active[3];
            CHECK(active[0] == 0u && active[1] == 0u && active[2] == 0u,
                  "inactive motor channel unexpectedly driven");
            step();
        }
        CHECK(high == 25200u, "PWM duty depends on drive-update cadence");
    }
    puts("PASS 35-percent PWM across four fast/slow update cadences");

    Board_Drive(500, 700); service_ug(); period();
    CHECK(active[0] == 3600u && active[1] == 0u && active[2] == 5040u && active[3] == 0u,
          "A/B positive outputs incorrect");
    Board_Drive(-250, -750); service_ug(); period();
    CHECK(active[0] == 0u && active[1] == 1800u && active[2] == 0u && active[3] == 5400u,
          "A/B negative outputs incorrect");
    puts("PASS both motor channels and both directions");

    timer.CNT = 7199u;
    Board_Brake(); service_ug();
    CHECK(timer.CNT == 7199u, "brake reset timer phase");
    step();
    CHECK(active[0] == 7200u && active[1] == 7200u && active[2] == 7200u && active[3] == 7200u,
          "brake not active by next PWM boundary");
    Board_Coast(); service_ug(); period();
    CHECK(!(active[0] | active[1] | active[2] | active[3]), "coast leaves a motor driven");
    puts("PASS brake and coast take effect within one 100-us PWM period");

    for (j = 0; j < 2u; ++j) {
        reset_model();
        ms_now = j ? UINT32_MAX - 16u : 0u;
        Board_Drive(350, -350); service_ug(); period();
        for (i = 0; i < 119u; ++i) { SysTick_Handler(); service_ug(); }
        CHECK(timer.CCR1 == 2520u && timer.CCR4 == 2520u, "watchdog stopped output too early");
        SysTick_Handler(); service_ug(); period();
        CHECK(!(active[0] | active[1] | active[2] | active[3]), "stale output not stopped at 120 ms");
    }
    irq_mask = 1u;
    Board_Drive(500, 0);
    CHECK(irq_mask == 1u, "drive enabled interrupts in a masked caller");
    puts("PASS 120-ms stale-command stop, clock rollover, and interrupt mask preservation");
    return 0;
}
