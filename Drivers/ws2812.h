#ifndef WS2812_H
#define WS2812_H
#include "stm32f10x.h"
void ws2812_init(void);                                  /* TIM2_CH1 + DMA1_CH5，按 clock_tim2_hz() 计算 ARR */
void ws2812_set_pixel(uint16_t idx, uint8_t r, uint8_t g, uint8_t b);
void ws2812_set_all(uint8_t r, uint8_t g, uint8_t b);
void ws2812_clear(void);
void ws2812_show(void);                                  /* 阻塞等 DMA 完成，约 4.4ms@144 灯珠 */
#endif
