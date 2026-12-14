#ifndef CLOCK_H
#define CLOCK_H
#include "stm32f10x.h"
void     clock_init(void);        /* 校验 72MHz；HSE 失效则退 HSI/2*16=64MHz 重配 PLL */
uint32_t clock_apb1_hz(void);     /* PCLK1，用于 USART2 波特率 */
uint32_t clock_tim2_hz(void);     /* TIM2 输入时钟 = PCLK1 或 2*PCLK1 */
#endif
