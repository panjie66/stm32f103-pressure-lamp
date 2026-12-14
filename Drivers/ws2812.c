/* WS2812B driver: TIM2_CH1 PWM on PA0, DMA1 channel 2 (TIM2_UP) feeding CCR1.
 * RM0008 Table 78: TIM2_UP is routed to DMA1 channel 2 (channel 5 carries
 * TIM1_UP / TIM2_CH1 / TIM4_CH3).
 * Register level only - no ST peripheral library calls.
 * Bit timing is derived from clock_tim2_hz() so a 64MHz (HSE failed) system
 * still produces correct 800kHz waveforms.                                   */
#include "board.h"
#include "clock.h"
#include "ws2812.h"

#define WS_BIT_HZ          800000UL          /* 1.25us per bit                     */
/* Bit timing targets. T0H 0.4us is clamped to the 380ns ceiling of the
 * WS2812 / WS2812B common window so 72MHz and 64MHz both stay in spec.     */
#define WS_T0H_NS          400UL
#define WS_T0H_MAX_NS      380UL
#define WS_T1H_NS          800UL
#define WS_BYTES_PER_LED   3U
#define WS_RESET_SLOTS     60U               /* 60 * 1.25us = 75us low (>= 50us reset)   */
#define WS_BUF_LEN         (LED_COUNT * 24U + WS_RESET_SLOTS)
#define WS_PIX_LEN         (LED_COUNT * WS_BYTES_PER_LED)

/* Clock enable bits, used directly to keep this file free of library names. */
#define WS_CLK_IOPA        ((uint32_t)0x00000004)   /* APB2ENR bit2  - GPIOA */
#define WS_CLK_TIM2        ((uint32_t)0x00000001)   /* APB1ENR bit0  - TIM2  */
#define WS_CLK_DMA1        ((uint32_t)0x00000001)   /* AHBENR  bit0  - DMA1  */

/* DMA channel 2 control: 16-bit/16-bit, memory increment, memory -> peripheral,
 * medium priority. PSIZE_0/MSIZE_0 are the 16-bit encodings (the _1 bits would
 * select 32-bit transfers). TCIE is left off because show() polls the TC flag. */
#define WS_DMA_CCR_CFG     ((uint16_t)(DMA_CCR2_DIR | DMA_CCR2_MINC | \
                                       DMA_CCR2_PSIZE_0 | DMA_CCR2_MSIZE_0 | \
                                       DMA_CCR2_PL_0))

#define WS_WAIT_GUARD      2000000UL        /* bounded wait: ~4.4ms of real work  */

static uint16_t ws_dma_buf[WS_BUF_LEN];
static uint8_t  ws_pix[WS_PIX_LEN];
static uint16_t ws_t0h;                     /* CCR ticks for a '0' bit (0.4us)    */
static uint16_t ws_t1h;                     /* CCR ticks for a '1' bit (0.8us)    */

static uint32_t ws_ns_to_ticks(uint32_t tim_hz, uint32_t ns)
{
    return ((tim_hz / 1000UL) * ns) / 1000000UL;
}

void ws2812_init(void)
{
    uint32_t tim_hz;
    uint32_t bit_ticks;
    uint32_t t0_max;
    uint32_t t0;
    uint32_t t1;
    uint32_t pin;
    uint32_t shift;
    uint32_t i;

    tim_hz = clock_tim2_hz();
    if (tim_hz == 0UL) {
        tim_hz = 72000000UL;                /* clock module not configured yet    */
    }

    bit_ticks = tim_hz / WS_BIT_HZ;                       /* 90 @72MHz, 80 @64MHz */
    if (bit_ticks < 4UL) {
        bit_ticks = 4UL;                    /* keep the timing maths meaningful    */
    }
    t0_max = ws_ns_to_ticks(tim_hz, WS_T0H_MAX_NS);
    t0 = ws_ns_to_ticks(tim_hz, WS_T0H_NS);
    if (t0 > t0_max) {
        t0 = t0_max;                        /* 0.4us on 72MHz would pass 380ns     */
    }
    if (t0 < 1UL) {
        t0 = 1UL;
    }
    t1 = ws_ns_to_ticks(tim_hz, WS_T1H_NS);
    if (t1 <= t0) {
        t1 = t0 + 1UL;
    }
    if (t1 >= bit_ticks) {
        t1 = bit_ticks - 1UL;
    }
    if (t0 >= t1) {
        t0 = t1 - 1UL;
    }
    ws_t0h = (uint16_t)t0;
    ws_t1h = (uint16_t)t1;

    RCC->APB2ENR |= WS_CLK_IOPA;
    RCC->APB1ENR |= WS_CLK_TIM2;
    RCC->AHBENR  |= WS_CLK_DMA1;

    /* PA0 (or WS2812_PIN) -> alternate function push-pull, 50MHz: CRL nibble 0b1011 */
    pin = (uint32_t)WS2812_PIN;
    shift = 0UL;
    while ((pin > 1UL) && (shift < 7UL)) {
        pin >>= 1;
        shift++;
    }
    WS2812_GPIO->CRL &= ~(0xFUL << (shift * 4UL));
    WS2812_GPIO->CRL |=  (0xBUL << (shift * 4UL));

    /* TIM2: prescaler 0, one bit per ARR+1 ticks, PWM mode 1 on channel 1     */
    TIM2->CR1   = 0U;
    TIM2->PSC   = 0U;
    TIM2->ARR   = (uint16_t)(bit_ticks - 1UL);
    TIM2->CCR1  = 0U;
    TIM2->CCMR1 = (uint16_t)(TIM_CCMR1_OC1M_2 | TIM_CCMR1_OC1M_1 | TIM_CCMR1_OC1PE);
    TIM2->CCER  = TIM_CCER_CC1E;
    TIM2->EGR   = TIM_EGR_UG;               /* latch PSC/ARR/CCR1                  */
    TIM2->SR    = 0U;
    TIM2->DIER  = TIM_DIER_UDE;             /* update event -> DMA request         */

    /* DMA1 channel 2 is hard wired to the TIM2_UP request                     */
    DMA1_Channel2->CCR   = 0U;
    DMA1_Channel2->CPAR  = (uint32_t)(&(TIM2->CCR1));
    DMA1_Channel2->CMAR  = (uint32_t)(&ws_dma_buf[0]);
    DMA1_Channel2->CNDTR = (uint32_t)WS_BUF_LEN;
    DMA1_Channel2->CCR   = WS_DMA_CCR_CFG;
    DMA1->IFCR = DMA_IFCR_CTCIF2;

    for (i = 0UL; i < (uint32_t)WS_BUF_LEN; i++) {
        ws_dma_buf[i] = 0U;
    }
    for (i = 0UL; i < (uint32_t)WS_PIX_LEN; i++) {
        ws_pix[i] = 0U;
    }
}

void ws2812_set_pixel(uint16_t idx, uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t o;

    if ((uint32_t)idx >= (uint32_t)LED_COUNT) {
        return;
    }
    o = (uint32_t)idx * WS_BYTES_PER_LED;
    ws_pix[o]            = r;
    ws_pix[o + 1U]       = g;
    ws_pix[o + 2U]       = b;
}

void ws2812_set_all(uint8_t r, uint8_t g, uint8_t b)
{
    uint32_t i;
    uint32_t o;

    for (i = 0UL; i < (uint32_t)LED_COUNT; i++) {
        o = i * WS_BYTES_PER_LED;
        ws_pix[o]      = r;
        ws_pix[o + 1U] = g;
        ws_pix[o + 2U] = b;
    }
}

void ws2812_clear(void)
{
    ws2812_set_all(0U, 0U, 0U);
}

void ws2812_show(void)
{
    uint32_t i;
    uint32_t o;
    uint32_t v;
    uint32_t mask;
    uint32_t guard;
    uint8_t  r;
    uint8_t  g;
    uint8_t  b;

    /* Pack GRB (WS2812B wire order), MSB first, one CCR value per bit.        */
    o = 0UL;
    for (i = 0UL; i < (uint32_t)LED_COUNT; i++) {
        r = ws_pix[i * WS_BYTES_PER_LED];
        g = ws_pix[i * WS_BYTES_PER_LED + 1UL];
        b = ws_pix[i * WS_BYTES_PER_LED + 2UL];
        v = ((uint32_t)g << 16) | ((uint32_t)r << 8) | (uint32_t)b;
        for (mask = 0x00800000UL; mask != 0UL; mask >>= 1) {
            ws_dma_buf[o] = ((v & mask) != 0UL) ? ws_t1h : ws_t0h;
            o++;
        }
    }
    /* Trailing WS_RESET_SLOTS entries stay 0 - they end the frame with low.   */

    /* Non-circular mode: the channel advanced CMAR to the end of the buffer on
     * the previous frame, so every address/size register is reloaded here.  */
    DMA1->IFCR           = DMA_IFCR_CTCIF2;
    DMA1_Channel2->CPAR  = (uint32_t)(&(TIM2->CCR1));
    DMA1_Channel2->CMAR  = (uint32_t)(&ws_dma_buf[0]);
    DMA1_Channel2->CNDTR = (uint32_t)WS_BUF_LEN;
    DMA1_Channel2->CCR  |= DMA_CCR2_EN;

    /* A CCR1 write from DMA lands after the update event already latched the
     * preload register, so each value reaches the pin one bit period later than
     * its transfer. Consequence: the frame opens with two extra low bit periods
     * (harmless, the line is idle-low anyway) and the last buffer entry is the
     * one that never leaves the preload register - it is a reset zero, so 59 of
     * the 60 low slots still go out (73.75us > 62.5us) and all LED_COUNT*24 data bits
     * are emitted contiguously, in order, with no duplication.               */
    TIM2->CCR1 = 0U;
    TIM2->EGR  = TIM_EGR_UG;
    TIM2->SR   = 0U;
    TIM2->CNT  = 0U;
    TIM2->CR1 |= TIM_CR1_CEN;

    for (guard = 0UL; guard < WS_WAIT_GUARD; guard++) {
        if ((DMA1->ISR & DMA_ISR_TCIF2) != 0UL) {
            break;
        }
    }

    TIM2->CR1           &= (uint16_t)~TIM_CR1_CEN;
    DMA1_Channel2->CCR  &= (uint16_t)~DMA_CCR2_EN;
    DMA1->IFCR           = DMA_IFCR_CTCIF2;

    /* Park the line low: CCR1 = 0 in PWM1 keeps OC1REF inactive.              */
    TIM2->CCR1 = 0U;
    TIM2->EGR  = TIM_EGR_UG;
    TIM2->SR   = 0U;
}
