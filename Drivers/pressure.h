#ifndef PRESSURE_H
#define PRESSURE_H

#include "stm32f10x.h"

/* 薄膜压力传感器（FSR + LM393 比较器模块）：
 *   DO = PA3，数字量：受压时输出翻转
 *   AO = PA4，模拟量：ADC1_IN4，压力越大电压越高
 * DO 极性由模块电位器/型号决定（有的受压为低、有的为高），
 * 所以 pressure_init() 会上电采样自动识别"无压力时的电平"，两边都能用。 */
void     pressure_init(void);
void     pressure_tick(void);          /* 主循环 10ms 调一次 */
uint8_t  pressure_is_pressed(void);    /* 1 = 受压（已做 5 取 3 消抖） */
uint8_t  pressure_level(void);         /* 0..255 平滑后的压力强度 */
uint16_t pressure_raw(void);           /* 最近一次 ADC 原始值 0..4095 */

#endif
