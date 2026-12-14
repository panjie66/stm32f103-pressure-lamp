#ifndef BOARD_H
#define BOARD_H

#include "stm32f10x.h"

/* ============================================================================
 * 全工程唯一的硬件配置头文件。改接线、改灯珠数量、改音量、改效果参数，
 * 都只改这个文件，不用动驱动源码。
 *
 * 本工程是"寄存器级"写法：只用 stm32f10x.h 里的寄存器与位定义，不链接
 * ST 标准外设库（本机没装 SPL 的 .c 文件）。下面先把缺的几个 SPL 常量补齐。
 * ==========================================================================*/

/* ---- SPL 兼容常量（全工程只在这里定义一次） ---- */
#ifndef GPIO_Pin_0
#define GPIO_Pin_0   ((uint16_t)0x0001)
#define GPIO_Pin_1   ((uint16_t)0x0002)
#define GPIO_Pin_2   ((uint16_t)0x0004)
#define GPIO_Pin_3   ((uint16_t)0x0008)
#define GPIO_Pin_4   ((uint16_t)0x0010)
#define GPIO_Pin_5   ((uint16_t)0x0020)
#define GPIO_Pin_6   ((uint16_t)0x0040)
#define GPIO_Pin_7   ((uint16_t)0x0080)
#define GPIO_Pin_8   ((uint16_t)0x0100)
#define GPIO_Pin_9   ((uint16_t)0x0200)
#define GPIO_Pin_10  ((uint16_t)0x0400)
#define GPIO_Pin_11  ((uint16_t)0x0800)
#define GPIO_Pin_12  ((uint16_t)0x1000)
#define GPIO_Pin_13  ((uint16_t)0x2000)
#define GPIO_Pin_14  ((uint16_t)0x4000)
#define GPIO_Pin_15  ((uint16_t)0x8000)
#endif

#ifndef ADC_Channel_4
#define ADC_Channel_4 ((uint8_t)0x04)
#endif

/* ============================================================================
 * 1. WS2812B 灯带：DIN -> PA0
 *    PA0 复用为 TIM2_CH1，用硬件 PWM + DMA 打 800kHz 波形（不 bit-bang，
 *    不受中断影响，144 颗灯珠一帧约 4.4ms）。
 * ==========================================================================*/
#define LED_COUNT               144U   /* 灯珠数量：144 颗。换灯带只改这一行 */
#define LED_REFRESH_MS          20U    /* 刷新周期 20ms = 50fps */
#define LED_GLOBAL_BRIGHT       200U   /* 整体亮度 0..255。144 颗满白约 8.6A，
                                        * 先用 200 保险；电源足够大再改 255 */
#define WS2812_GPIO             GPIOA
#define WS2812_PIN              GPIO_Pin_0

/* ============================================================================
 * 2. DFPlayer mini：模块 RX <- PA1，模块 TX -> PA2
 *    注意这不是硬件串口：F103C8 的 USART2 固定是 PA2(TX)/PA3(RX)，PA1 没有
 *    USART 复用功能。DFPlayer 只需要"收命令"，所以 PA1 用软件串口发 9600-8N1，
 *    PA2 只做上拉输入（本工程不解析模块回包）。
 * ==========================================================================*/
#define DFP_TX_GPIO             GPIOA
#define DFP_TX_PIN              GPIO_Pin_1   /* STM32 发 -> DFPlayer 模块 RX */
#define DFP_RX_GPIO             GPIOA
#define DFP_RX_PIN              GPIO_Pin_2   /* DFPlayer 模块 TX -> STM32（备用）*/
#define SOFTUART_BAUD           9600U
#define DFP_VOLUME              30U     /* 需求：音量 30（DFPlayer 最大就是 30） */
#define DFP_TRACK_DEFAULT       1U      /* TF 卡根目录 0001.mp3 的曲目号是 1 */
#define DFP_BOOT_MS             2000U   /* 模块上电约 1.5~2s 后才能收命令 */
#define DFP_LOOP_ALL            1U      /* 1=整张 TF 卡循环播放，跑马灯时音乐不断 */
/* ---- DFPlayer BUSY（播放状态输出）：BUSY -> PA7 ----
 * 用来判断模块是否真的在播放：曲目放完后 0.7 秒内自动重新拉起（短片段也能连续听）。
 * 如果以后不接 BUSY 线，把 DFP_BUSY_ENABLE 改成 0，否则会误判。 */
#define DFP_BUSY_ENABLE         1U
#define DFP_BUSY_GPIO           GPIOA
#define DFP_BUSY_PIN            GPIO_Pin_7

/* ============================================================================
 * 3. 薄膜压力传感器：DO -> PA3（数字量），AO -> PA4（模拟量 / ADC1_IN4）
 * ==========================================================================*/
#define PRES_DO_GPIO            GPIOA
#define PRES_DO_PIN             GPIO_Pin_3
#define PRES_ADC                ADC1
#define PRES_ADC_CHANNEL        ADC_Channel_4

/* ============================================================================
 * 4. 灯效参数
 * ==========================================================================*/
/* ---- 呼吸灯（第 1、3、5... 次受压）：暖琥珀色 + 双跳"心跳"节奏 ---- */
#define LED_BREATH_R            255U
#define LED_BREATH_G            150U
#define LED_BREATH_B            40U
#define LED_BREATH_SLOW_MS      4800U   /* 没有压力时一次呼吸的周期（慢，贴合高山流水） */
#define LED_BREATH_FAST_MS      2800U   /* 压力最大时一次呼吸的周期（稍快，仍保持舒缓） */
#define LED_BREATH_PEAK_MIN     210U    /* 最轻时呼吸峰值亮度：调高才"亮得起来" */
#define LED_BREATH_PEAK_MAX     255U    /* 最重时呼吸峰值亮度 0..255 */

/* ---- 跑马灯（第 2、4、6... 次受压，同时放音乐）：黄绿双流星 + 长拖尾 ----
 * 两颗流星（一颗金黄、一颗翠绿）在灯带上循环跑，间距半条灯带；
 * 每颗流星 = 1 个亮头 + LED_MARQ_TAIL_LEN 颗平方衰减拖尾（尾巴拖在亮头后面）。
 * 速度很慢（100ms 才前进一颗），像水缓缓流过，贴合《高山流水》。
 * 想换颜色只改 LED_MARQ_COLOR1/COLOR2 就行。 */
#define LED_MARQ_TAIL_LEN       30U     /* 每颗流星的拖尾长度（灯珠数，平方衰减） */
#define LED_MARQ_STEP_MS        100U    /* 前进一颗灯珠的时间，越大越慢 */
#define LED_MARQ_SPACING        72U     /* 两颗流星间距（灯珠数，LED_COUNT 的一半） */
#define LED_MARQ_COLOR1_R       255U    /* 流星 1：金黄 */
#define LED_MARQ_COLOR1_G       190U
#define LED_MARQ_COLOR1_B       0U
#define LED_MARQ_COLOR2_R       40U     /* 流星 2：翠绿 */
#define LED_MARQ_COLOR2_G       220U
#define LED_MARQ_COLOR2_B       80U

/* ============================================================================
 * 5. 主循环
 * ==========================================================================*/
#define APP_TICK_MS             10U     /* 10ms 一次任务节拍 */

#endif
