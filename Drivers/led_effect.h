#ifndef LED_EFFECT_H
#define LED_EFFECT_H

#include "stm32f10x.h"

/* 两种灯效：
 *   LED_MODE_BREATH  : 呼吸灯，带"咚-哒"双跳节奏；压力越大，呼吸越快越亮。
 *   LED_MODE_MARQUEE : 彩虹跑马灯，灯头带拖尾循环跑动。
 * 切换模式、设置压力强度、每 10ms 调用 led_tick() 即可。 */
#define LED_MODE_OFF      0U
#define LED_MODE_BREATH   1U
#define LED_MODE_MARQUEE  2U

void    led_init(void);
void    led_set_mode(uint8_t mode);        /* 0..2，越界忽略 */
uint8_t led_get_mode(void);
void    led_set_intensity(uint8_t level);  /* 0..255 压力强度，内部会再平滑一次 */
void    led_tick(void);                    /* 主循环 10ms 调一次；内部每 20ms 刷一帧 */

#endif
