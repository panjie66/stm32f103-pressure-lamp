#include "clock.h"

/* 72MHz from HSE; HSI/2 * 16 = 64MHz when HSE is dead. */
#define CLOCK_SYSCLK_HZ        72000000UL
#define CLOCK_HSI_DIV2_MUL     16UL
#define CLOCK_PLLMUL_MIN       2UL
#define CLOCK_PLLMUL_MAX       16UL
#define CLOCK_HSE_WAIT_TRIES   0x00080000UL
#define CLOCK_PLL_WAIT_TRIES   0x00020000UL

#define CLOCK_CFGR_HPRE_POS    4U
#define CLOCK_CFGR_PPRE1_POS   8U
#define CLOCK_CFGR_PLLMUL_POS  18U

static uint32_t clock_wait_set(volatile uint32_t *reg, uint32_t mask, uint32_t tries)
{
    while (tries != 0UL) {
        if ((*reg & mask) != 0UL) {
            return 1UL;
        }
        tries--;
    }
    return 0UL;
}

static uint32_t clock_wait_clear(volatile uint32_t *reg, uint32_t mask, uint32_t tries)
{
    while (tries != 0UL) {
        if ((*reg & mask) == 0UL) {
            return 1UL;
        }
        tries--;
    }
    return 0UL;
}

static uint32_t clock_wait_sws(uint32_t sws, uint32_t tries)
{
    while (tries != 0UL) {
        if ((RCC->CFGR & RCC_CFGR_SWS) == sws) {
            return 1UL;
        }
        tries--;
    }
    return 0UL;
}

static uint32_t clock_hpre_div(uint32_t hpre)
{
    static const uint16_t div[16] = {
        1U, 2U, 4U, 8U, 16U, 64U, 128U, 256U,
        2U, 4U, 8U, 16U, 64U, 128U, 256U, 512U
    };

    if (hpre > 15UL) {
        return 1UL;
    }
    return (uint32_t)div[hpre];
}

static uint32_t clock_ppre_div(uint32_t ppre)
{
    static const uint8_t div[8] = { 1U, 1U, 1U, 1U, 2U, 4U, 8U, 16U };

    if (ppre > 7UL) {
        return 1UL;
    }
    return (uint32_t)div[ppre];
}

static uint32_t clock_sysclk_from_cfgr(void)
{
    uint32_t sws;
    uint32_t mul;
    uint32_t src;

    sws = RCC->CFGR & RCC_CFGR_SWS;
    if (sws == RCC_CFGR_SWS_HSE) {
        return (uint32_t)HSE_VALUE;
    }
    if (sws != RCC_CFGR_SWS_PLL) {
        return (uint32_t)HSI_VALUE;
    }

    mul = (RCC->CFGR & RCC_CFGR_PLLMULL) >> CLOCK_CFGR_PLLMUL_POS;
    if (mul == 0x0FUL) {
        mul = CLOCK_PLLMUL_MAX;                 /* PLLMUL 1111 also means x16 */
    } else {
        mul = mul + CLOCK_PLLMUL_MIN;
    }

    if ((RCC->CFGR & RCC_CFGR_PLLSRC) != 0UL) {
        src = (uint32_t)HSE_VALUE;
        if ((RCC->CFGR & RCC_CFGR_PLLXTPRE) != 0UL) {
            src = src / 2UL;
        }
    } else {
        src = (uint32_t)HSI_VALUE / 2UL;
    }

    return src * mul;
}

static uint32_t clock_hse_pll_mul(void)
{
    uint32_t mul;

    mul = CLOCK_SYSCLK_HZ / (uint32_t)HSE_VALUE;
    if ((CLOCK_SYSCLK_HZ % (uint32_t)HSE_VALUE) != 0UL) {
        return 0UL;
    }
    if ((mul < CLOCK_PLLMUL_MIN) || (mul > CLOCK_PLLMUL_MAX)) {
        return 0UL;
    }
    return mul;
}

void clock_init(void)
{
    uint32_t hse_ok;
    uint32_t pll_mul;
    uint32_t cfgr;

    /* HSI is the recovery clock: on after reset, forced on for re-entry. */
    RCC->CR |= RCC_CR_HSION;
    (void)clock_wait_set(&RCC->CR, RCC_CR_HSIRDY, CLOCK_PLL_WAIT_TRIES);

    /* Fall back to HSI before touching the PLL (clock_init may run twice). */
    if ((RCC->CFGR & RCC_CFGR_SWS) != RCC_CFGR_SWS_HSI) {
        RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_HSI;
        (void)clock_wait_sws(RCC_CFGR_SWS_HSI, CLOCK_PLL_WAIT_TRIES);
    }

    /* PLL must be idle before its source/multiplier may change. */
    RCC->CR &= ~RCC_CR_PLLON;
    (void)clock_wait_clear(&RCC->CR, RCC_CR_PLLRDY, CLOCK_PLL_WAIT_TRIES);

    /* Probe HSE; a dead crystal leaves HSERDY clear and we drop to HSI/2 x16. */
    hse_ok = 0UL;
    pll_mul = 0UL;
    RCC->CR |= RCC_CR_HSEON;
    if (clock_wait_set(&RCC->CR, RCC_CR_HSERDY, CLOCK_HSE_WAIT_TRIES) != 0UL) {
        pll_mul = clock_hse_pll_mul();
        if (pll_mul != 0UL) {
            hse_ok = 1UL;
        }
    }
    if (hse_ok == 0UL) {
        RCC->CR &= ~RCC_CR_HSEON;               /* never keep a dead oscillator on */
    }

    /* AHB /1, APB2 /1, APB1 /2 => PCLK1 36MHz @72MHz, 32MHz @64MHz. */
    cfgr = RCC->CFGR & ~(RCC_CFGR_SW | RCC_CFGR_HPRE | RCC_CFGR_PPRE1 |
                         RCC_CFGR_PPRE2 | RCC_CFGR_PLLSRC | RCC_CFGR_PLLXTPRE |
                         RCC_CFGR_PLLMULL);
    cfgr |= RCC_CFGR_HPRE_DIV1 | RCC_CFGR_PPRE2_DIV1 | RCC_CFGR_PPRE1_DIV2;
    if (hse_ok != 0UL) {
        cfgr |= RCC_CFGR_PLLSRC |
                ((pll_mul - CLOCK_PLLMUL_MIN) << CLOCK_CFGR_PLLMUL_POS);
    } else {
        cfgr |= ((CLOCK_HSI_DIV2_MUL - CLOCK_PLLMUL_MIN) << CLOCK_CFGR_PLLMUL_POS);
    }
    RCC->CFGR = cfgr;

    /* 2 wait states + prefetch must be in place before crossing 48MHz. */
    FLASH->ACR = (FLASH->ACR & ~(uint32_t)FLASH_ACR_LATENCY) |
                 (uint32_t)FLASH_ACR_LATENCY_2 | (uint32_t)FLASH_ACR_PRFTBE;

    /* Start the PLL and move SYSCLK onto it. */
    RCC->CR |= RCC_CR_PLLON;
    if (clock_wait_set(&RCC->CR, RCC_CR_PLLRDY, CLOCK_PLL_WAIT_TRIES) != 0UL) {
        RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_SW) | RCC_CFGR_SW_PLL;
        (void)clock_wait_sws(RCC_CFGR_SWS_PLL, CLOCK_PLL_WAIT_TRIES);
    }

    /* Publish what was actually reached: delay.c sizes SysTick from it. */
    SystemCoreClock = clock_sysclk_from_cfgr();
}

uint32_t clock_apb1_hz(void)
{
    uint32_t hpre;
    uint32_t ppre1;
    uint32_t hclk;

    hpre = (RCC->CFGR & RCC_CFGR_HPRE) >> CLOCK_CFGR_HPRE_POS;
    ppre1 = (RCC->CFGR & RCC_CFGR_PPRE1) >> CLOCK_CFGR_PPRE1_POS;
    hclk = clock_sysclk_from_cfgr() / clock_hpre_div(hpre);

    return hclk / clock_ppre_div(ppre1);
}

uint32_t clock_tim2_hz(void)
{
    /* TIM2 sits on APB1: the timer clock is doubled whenever APB1 is divided. */
    uint32_t ppre1;
    uint32_t pclk1;

    ppre1 = (RCC->CFGR & RCC_CFGR_PPRE1) >> CLOCK_CFGR_PPRE1_POS;
    pclk1 = clock_apb1_hz();
    if (ppre1 < 4UL) {
        return pclk1;
    }
    return pclk1 * 2UL;
}
