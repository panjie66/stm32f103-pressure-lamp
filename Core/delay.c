#include "delay.h"

static volatile uint32_t s_tick_ms;
static uint8_t           s_started;

/* 1ms SysTick vector: overrides the [WEAK] default in startup_stm32f10x_md.s. */
void SysTick_Handler(void)
{
    s_tick_ms++;
}

void delay_init(void)
{
    uint32_t clk;
    uint32_t reload;

    s_started = 1U;                 /* set first: delay_ms() re-enters safely */
    s_tick_ms = 0UL;

    clk = SystemCoreClock;
    if (clk < 1000000UL) {          /* clock_init() not run yet: assume 72MHz */
        clk = 72000000UL;
    }
    reload = clk / 1000UL;
    if (reload > 0x00FFFFFFUL) {
        reload = 0x00FFFFFFUL;
    }
    if (reload == 0UL) {
        reload = 1UL;
    }
    (void)SysTick_Config(reload);
}

void delay_ms(uint32_t ms)
{
    uint32_t start;

    if (s_started == 0U) {
        delay_init();
    }
    if (ms == 0UL) {
        return;
    }

    start = s_tick_ms;
    /* Unsigned difference: still correct when the 32-bit tick wraps. */
    while ((uint32_t)(s_tick_ms - start) < ms) {
    }
}

uint32_t delay_tick(void)
{
    return s_tick_ms;
}
