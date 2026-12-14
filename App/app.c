/* ============================================================================
 * 应用状态机。
 *
 * 需求：
 *   1. 薄膜压力传感器受到压力 -> 灯带呼吸灯，要有节奏；
 *   2. 第二次受到压力 -> 变成跑马灯，同时 DFPlayer 播放音乐，音量 30；
 *   3. （和用户确认过）第三次受压回到呼吸灯、音乐停，两态来回切。
 *
 * 状态表：
 *   IDLE    : 上电待机，灯全灭，音乐停。
 *   BREATH  : 呼吸灯（节奏/亮度跟随压力强度），音乐停。
 *   MARQUEE : 彩虹跑马灯，DFPlayer 播 0001.mp3，音量 30，整卡循环。
 *
 * 受压判决在 pressure.c 里已经做了 5 取 3 消抖，这里只取"上升沿"：
 * 按住不放只算一次（松手再按才算下一次）。
 * ==========================================================================*/

#include "board.h"
#include "clock.h"
#include "delay.h"
#include "app.h"
#include "led_effect.h"
#include "pressure.h"
#include "dfplayer.h"

#define APP_MODE_IDLE      0U
#define APP_MODE_BREATH    1U
#define APP_MODE_MARQUEE   2U

static uint8_t  s_mode;
static uint8_t  s_prev_pressed;
static uint32_t s_next_tick;

/* 一次"新按压"：按当前状态切到下一个状态 */
static void app_on_press(void)
{
    if (s_mode == APP_MODE_IDLE) {
        /* 第 1 次受压：呼吸灯（先确保音乐是停的，待机不放歌） */
        s_mode = APP_MODE_BREATH;
        led_set_mode(LED_MODE_BREATH);
        dfp_stop();
    } else if (s_mode == APP_MODE_BREATH) {
        /* 第 2 次受压：跑马灯 + 音乐（音量 30） */
        s_mode = APP_MODE_MARQUEE;
        led_set_mode(LED_MODE_MARQUEE);
        dfp_set_volume(DFP_VOLUME);                    /* 保险：再设一次音量 30 */
        dfp_play_track(DFP_TRACK_DEFAULT);             /* 播放 TF 根目录 0001.mp3 */
    } else {
        /* 第 3 次受压：回到呼吸灯，音乐停 */
        s_mode = APP_MODE_BREATH;
        led_set_mode(LED_MODE_BREATH);
        dfp_stop();
    }
}

/* 10ms 节拍任务 */
static void app_tick(void)
{
    uint8_t pressed;

    pressure_tick();

    /* 压力强度喂给灯效：呼吸灯用它改节奏/亮度 */
    led_set_intensity(pressure_level());

    /* 只认 0 -> 1 的上升沿 */
    pressed = pressure_is_pressed();
    if ((pressed != 0U) && (s_prev_pressed == 0U)) {
        app_on_press();
    }
    s_prev_pressed = pressed;

    led_tick();          /* 内部 20ms 刷一帧灯带 */
    dfp_poll();          /* 推进 DFPlayer 命令队列（发命令时会阻塞约 10ms） */
}

void app_init(void)
{
    clock_init();        /* 72MHz；HSE 起振失败自动退 64MHz */
    delay_init();        /* SysTick 1ms 时基 */
    dfp_init();          /* 软串口 + 记录上电时刻（2s 后自动初始化模块） */
    led_init();          /* WS2812 TIM2_CH1 + DMA */
    pressure_init();     /* ADC 校准 + DO 空闲电平识别（约 100ms） */

    s_mode = APP_MODE_IDLE;
    s_prev_pressed = 0U;
    s_next_tick = delay_tick();

    led_set_mode(LED_MODE_OFF);   /* 上电待机：灯全灭 */
}

void app_task(void)
{
    uint32_t now;

    now = delay_tick();
    if ((uint32_t)(now - s_next_tick) >= (uint32_t)APP_TICK_MS) {
        s_next_tick += (uint32_t)APP_TICK_MS;
        /* 如果被串口/灯带阻塞太久，就重新对齐，不补跑一堆节拍 */
        if ((uint32_t)(now - s_next_tick) > 200UL) {
            s_next_tick = now;
        }
        app_tick();
    }
}
