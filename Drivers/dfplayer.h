#ifndef DFPLAYER_H
#define DFPLAYER_H

#include "stm32f10x.h"

/* DFPlayer mini（YX5200）命令层：10 字节帧走软串口 PA1，9600-8N1。
 * 上电 2s 内命令只排队不发送；2s 后自动完成"选 TF 卡 + 音量 30 (+整卡循环)"。
 * 本工程不解析模块回包（PA2 只做上拉输入），音乐是否出声靠耳朵判断。 */
void     dfp_init(void);
void     dfp_poll(void);                        /* 主循环 10ms 调一次 */
void     dfp_play_track(uint16_t track);        /* 0x03 指定曲目播放 */
void     dfp_stop(void);                        /* 0x16 停止 */
void     dfp_set_volume(uint8_t vol);           /* 0x06 音量 0..30 */
uint8_t  dfp_is_ready(void);                    /* 1 = 模块初始化完成，可以听命令了 */
uint8_t  dfp_is_playing(void);                  /* 本工程记录的逻辑播放状态 */

#endif
