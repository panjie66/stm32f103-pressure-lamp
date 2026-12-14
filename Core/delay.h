#ifndef DELAY_H
#define DELAY_H
#include "stm32f10x.h"
void     delay_init(void);        /* SysTick 1ms 中断，tick 自增 */
void     delay_ms(uint32_t ms);
uint32_t delay_tick(void);        /* 上电至今的毫秒数 */
#endif
