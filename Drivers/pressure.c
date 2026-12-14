/* ============================================================================
 * 薄膜压力传感器驱动（寄存器级，不依赖 ST 标准外设库）。
 *
 * 接线：
 *   DO -> PA3：模块自带比较器输出的数字量，受压时翻转。
 *               用户不一定会调那个电位器，极性(高有效/低有效)也不确定，
 *               所以上电先采样 20 次判断"空闲电平"，之后 pressed = 电平 != 空闲。
 *   AO -> PA4：模拟输出，ADC1_IN4。压力越大电压越高，读来做灯效节奏/亮度。
 *
 * 消抖：DO 每 10ms 采一次，最近 5 次里 >=3 次成立才算"受压"（约 50ms）。
 * AO：每 20ms 采一次，一阶低通 level = (level*7 + new)/8，松手后缓慢回零，
 *     这样呼吸灯的速度/亮度过渡自然，不会一跳一跳。
 * ==========================================================================*/

#include "stm32f10x.h"
#include "board.h"
#include "delay.h"
#include "pressure.h"

#define PRES_ADC_SMP55          5U      /* SMP[2:0]=101 -> 55.5 个 ADC 周期 */
#define PRES_ADC_DR_MASK        0x0FFFU

#define PRES_IDLE_SAMPLES       20U     /* 上电识别 DO 空闲电平的采样次数 */
#define PRES_IDLE_GAP_MS        5U
#define PRES_IDLE_MAJORITY      (PRES_IDLE_SAMPLES / 2U)

#define PRES_DEBOUNCE_LEN       5U
#define PRES_DEBOUNCE_MAJORITY  3U

#define PRES_AO_EVERY_TICKS     2U      /* 2 x 10ms = 每 20ms 采一次 AO */
#define PRES_AO_ACTIVE          10U     /* 8 位强度高于此值也算"有压力" */

static uint8_t  s_idle_level;           /* 无压力时 DO 的电平 0/1 */
static uint8_t  s_hist;                 /* 最近 5 次原始判决，bit0 最新 */
static uint8_t  s_pressed;
static uint8_t  s_tick_cnt;
static uint16_t s_raw;
static uint8_t  s_level;

static uint8_t pres_do_read(void)
{
    return ((PRES_DO_GPIO->IDR & PRES_DO_PIN) != 0U) ? 1U : 0U;
}

static void pres_pin_init(void)
{
    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN;

    /* PA3：上拉输入（CNF=10，MODE=00），真实空闲电平稍后自动识别 */
    PRES_DO_GPIO->CRL &= ~(GPIO_CRL_MODE3 | GPIO_CRL_CNF3);
    PRES_DO_GPIO->CRL |= GPIO_CRL_CNF3_1;
    PRES_DO_GPIO->BSRR = PRES_DO_PIN;           /* ODR=1 -> 上拉 */

    /* PA4：模拟输入（CNF=00，MODE=00） */
    PRES_DO_GPIO->CRL &= ~(GPIO_CRL_MODE4 | GPIO_CRL_CNF4);
}

static void pres_adc_init(void)
{
    /* ADCCLK = PCLK2 / 6（72MHz -> 12MHz，64MHz -> 10.67MHz，都 <= 14MHz 上限） */
    RCC->CFGR = (RCC->CFGR & ~RCC_CFGR_ADCPRE) | RCC_CFGR_ADCPRE_DIV6;
    RCC->APB2ENR |= RCC_APB2ENR_ADC1EN;

    PRES_ADC->CR1 = 0U;                          /* 独立模式，12 位 */
    /* EXTSEL=111(SWSTART) + EXTTRIG：每次软件启动单次转换 */
    PRES_ADC->CR2 = ADC_CR2_ADON | ADC_CR2_EXTSEL | ADC_CR2_EXTTRIG;

    /* 通道 4 的采样时间寄存器在 SMPR2 的 bit12..14，写 101 = 55.5 周期 */
    PRES_ADC->SMPR2 = (PRES_ADC->SMPR2 & ~ADC_SMPR2_SMP4) |
                      ((uint32_t)PRES_ADC_SMP55 << 12);
    PRES_ADC->SQR1 = 0U;                         /* L=0 -> 规则组只有 1 个转换 */
    PRES_ADC->SQR3 = (uint32_t)PRES_ADC_CHANNEL;

    delay_ms(1);                                 /* tSTAB：ADC 上电稳定 */

    PRES_ADC->CR2 |= ADC_CR2_RSTCAL;             /* 复位校准，硬件自动清标志 */
    while ((PRES_ADC->CR2 & ADC_CR2_RSTCAL) != 0U) {
    }
    PRES_ADC->CR2 |= ADC_CR2_CAL;                /* 启动校准，硬件自动清标志 */
    while ((PRES_ADC->CR2 & ADC_CR2_CAL) != 0U) {
    }
}

static uint16_t pres_adc_read(void)
{
    uint32_t guard;

    PRES_ADC->SQR3 = (uint32_t)PRES_ADC_CHANNEL;
    PRES_ADC->CR2 |= ADC_CR2_SWSTART;

    guard = 200000UL;                            /* 55.5 周期 @12MHz 约 4.75us */
    while (((PRES_ADC->SR & ADC_SR_EOC) == 0U) && (guard != 0UL)) {
        guard--;
    }
    if (guard == 0UL) {
        return s_raw;                            /* 超时：保留上次采样 */
    }
    return (uint16_t)(PRES_ADC->DR & PRES_ADC_DR_MASK);   /* 读 DR 清 EOC */
}

static void pres_do_update(void)
{
    uint8_t bits;
    uint8_t ones;
    uint8_t now_pressed;

    now_pressed = (pres_do_read() != s_idle_level) ? 1U : 0U;
    bits = (uint8_t)(((s_hist << 1) | now_pressed) & 0x1FU);
    s_hist = bits;

    ones = 0U;
    while (bits != 0U) {
        ones = (uint8_t)(ones + (bits & 1U));
        bits >>= 1;
    }
    s_pressed = (ones >= PRES_DEBOUNCE_MAJORITY) ? 1U : 0U;
}

static void pres_level_update(void)
{
    uint16_t raw;
    uint8_t  target;

    raw = pres_adc_read();
    s_raw = raw;
    target = (uint8_t)(raw >> 4);                /* 12 位 -> 8 位强度 */

    if ((s_pressed != 0U) || (target > PRES_AO_ACTIVE)) {
        s_level = (uint8_t)(((uint16_t)s_level * 7U + (uint16_t)target) / 8U);
    } else {
        s_level = (uint8_t)(((uint16_t)s_level * 7U) / 8U);   /* 松手后缓慢回零 */
        if (s_level < 2U) {
            s_level = 0U;
        }
    }
}

void pressure_init(void)
{
    uint8_t i;
    uint8_t highs;

    s_idle_level = 0U;
    s_hist       = 0U;
    s_pressed    = 0U;
    s_tick_cnt   = 0U;
    s_raw        = 0U;
    s_level      = 0U;

    pres_pin_init();
    pres_adc_init();

    /* DO 极性未知：上电 20 次采样，多数电平即"空闲电平" */
    highs = 0U;
    for (i = 0U; i < PRES_IDLE_SAMPLES; i++) {
        if (pres_do_read() != 0U) {
            highs++;
        }
        delay_ms(PRES_IDLE_GAP_MS);
    }
    s_idle_level = (highs > PRES_IDLE_MAJORITY) ? 1U : 0U;
}

void pressure_tick(void)
{
    pres_do_update();

    s_tick_cnt++;
    if (s_tick_cnt >= PRES_AO_EVERY_TICKS) {
        s_tick_cnt = 0U;
        pres_level_update();
    }
}

uint8_t pressure_is_pressed(void)
{
    return s_pressed;
}

uint8_t pressure_level(void)
{
    return s_level;
}

uint16_t pressure_raw(void)
{
    return s_raw;
}
