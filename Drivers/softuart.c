/* ============================================================================
 * 软件串口 TX（PA1，9600-8N1），只用于给 DFPlayer mini 发命令。
 *
 * 为什么不用硬件 USART2？
 *   STM32F103C8 上 USART2_TX 固定在 PA2、USART2_RX 固定在 PA3（重映射在 PD5/PD6，
 *   LQFP48 封装没有这些脚）。本工程接线是 PA1/PA2，PA1 没有任何 USART 复用功能，
 *   所以只能用 GPIO 逐位发送。好在 DFPlayer 只需要"收命令"，不需要读回包。
 *
 * 实现要点：
 *   1. 位宽 = SystemCoreClock / 9600 个 CPU 周期，运行时算，72MHz -> 7500 周期，
 *      HSE 起振失败退到 64MHz 也能自动适配（旧工程时钟模块有这个降级路径）。
 *   2. 用 Cortex-M3 的 DWT 周期计数器计时，精度远好于 for 循环空转。
 *   3. 一帧 10 字节 = 10.4ms，发送期间关中断，保证每个位宽不被 SysTick 拉长。
 *      本工程中断里没有实时任务，丢几个 SysTick 不影响功能（灯效/按键都是轮询）。
 * ==========================================================================*/

#include "board.h"
#include "softuart.h"

#define SU_DEMCR_TRCENA          (1UL << 24)   /* CoreDebug->DEMCR.TRCENA */
#define SU_DWT_CTRL_CYCCNTENA    (1UL << 0)    /* DWT->CTRL.CYCCNTENA     */

static uint32_t s_bit_cycles;                  /* 一个位的 CPU 周期数 */

/* 空转等待指定 CPU 周期数。带上限：万一 DWT 计数器没跑起来也不会死等。 */
static void su_delay_cycles(uint32_t cycles)
{
    uint32_t start;
    uint32_t guard;

    start = DWT->CYCCNT;
    guard = cycles + 20000UL;                  /* 正常情况永远用不到这个上限 */
    while ((uint32_t)(DWT->CYCCNT - start) < cycles) {
        if (guard == 0UL) {
            break;
        }
        guard--;
    }
}

/* 发送一个字节：起始位(低) + 8 位数据(低位先) + 停止位(高)，共 10 个位宽。
 * 调用前必须已经关中断。 */
static void su_put_byte(uint8_t b)
{
    uint8_t i;

    DFP_TX_GPIO->BRR = DFP_TX_PIN;             /* 起始位：拉低 */
    su_delay_cycles(s_bit_cycles);

    for (i = 0U; i < 8U; i++) {
        if ((b & 0x01U) != 0U) {
            DFP_TX_GPIO->BSRR = DFP_TX_PIN;    /* 数据位 1：拉高 */
        } else {
            DFP_TX_GPIO->BRR = DFP_TX_PIN;     /* 数据位 0：拉低 */
        }
        su_delay_cycles(s_bit_cycles);
        b = (uint8_t)(b >> 1);
    }

    DFP_TX_GPIO->BSRR = DFP_TX_PIN;            /* 停止位：拉高 */
    su_delay_cycles(s_bit_cycles);
}

void softuart_init(void)
{
    uint32_t clk;

    clk = SystemCoreClock;
    if (clk < 1000000UL) {                     /* 时钟模块还没初始化时按 72MHz 算 */
        clk = 72000000UL;
    }
    s_bit_cycles = (clk + (SOFTUART_BAUD / 2U)) / SOFTUART_BAUD;
    if (s_bit_cycles < 16U) {
        s_bit_cycles = 16U;
    }

    RCC->APB2ENR |= RCC_APB2ENR_IOPAEN;

    /* PA1：推挽输出 50MHz（CRL 对应 nibble = 0b0011） */
    DFP_TX_GPIO->CRL &= ~(GPIO_CRL_MODE1 | GPIO_CRL_CNF1);
    DFP_TX_GPIO->CRL |= (GPIO_CRL_MODE1_0 | GPIO_CRL_MODE1_1);
    DFP_TX_GPIO->BSRR = DFP_TX_PIN;            /* 空闲电平：高 */

    /* 打开 DWT 周期计数器（不需要接调试器，只要 TRCENA=1 就能跑） */
    CoreDebug->DEMCR |= SU_DEMCR_TRCENA;
    DWT->CYCCNT = 0U;
    DWT->CTRL |= SU_DWT_CTRL_CYCCNTENA;
}

void softuart_write(const uint8_t *data, uint16_t len)
{
    uint16_t i;

    if ((data == 0) || (len == 0U)) {
        return;
    }

    __disable_irq();                           /* 10.4ms 内不许打断，位宽才准 */
    for (i = 0U; i < len; i++) {
        su_put_byte(data[i]);
    }
    __enable_irq();
}
