#ifndef SOFTUART_H
#define SOFTUART_H

#include "stm32f10x.h"

/* 软件串口（只发不收）：PA1，9600-8N1。
 * 专门用来对接 DFPlayer mini 的 RX（模块只需要收命令）。
 * 波特率由 SystemCoreClock 动态推导，72MHz / 64MHz 都能用。 */
void softuart_init(void);
void softuart_write(const uint8_t *data, uint16_t len);   /* 阻塞发送，一帧 10ms 左右 */

#endif
