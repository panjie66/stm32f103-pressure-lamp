/* ============================================================================
 * 灯效层：呼吸灯 + 彩虹跑马灯，作用于 WS2812B 灯带（ws2812.c 负责出波形）。
 *
 * 呼吸灯（第 1、3、5... 次受压）
 *   一条 256 点的"心跳包络"曲线 s_breath_lut：
 *   每个周期先来一下强拍，隔一小段再来一下 62% 的弱拍，然后缓慢回落，
 *   像"咚—哒……咚—哒……"，所以叫"有节奏的呼吸灯"。
 *   周期随压力在 2200ms(无压力) ~ 900ms(压到最大) 之间变化；
 *   峰值亮度随压力在 90 ~ 255 之间变化。
 *
 * 跑马灯（第 2、4、6... 次受压，同时放音乐）
 *   两颗流星：一颗金黄、一颗翠绿，相距半条灯带，慢慢绕圈跑；
 *   每颗流星带 30 颗平方衰减拖尾（尾巴在亮头后面），
 *   每 100ms 才前进一颗灯珠，慢速水流感，贴合《高山流水》。
 * ==========================================================================*/

#include "board.h"
#include "delay.h"
#include "led_effect.h"
#include "ws2812.h"

/* 呼吸包络曲线：256 点，0..255，已做 gamma 提对比。
 * 由 Python 离线生成：接近熄灭的微光底 + 两段 sin^2 呼吸脉冲
 * （强拍 + 72% 弱拍），gamma=1.4 让暗相更暗、亮相更亮，做到"亮暗分明"；
 * 首尾相接不跳变。想换节奏就重算这张表，不用改逻辑。 */
static const uint8_t s_breath_lut[256] = {
     10,  10,  10,  10,  10,  10,  11,  17,  24,  33,  43,  54,  67,  81,  95, 111,
    127, 143, 158, 174, 189, 203, 215, 227, 236, 244, 250, 254, 255, 254, 251, 246,
    239, 230, 219, 207, 193, 179, 163, 148, 132, 116, 100,  85,  71,  58,  46,  36,
     27,  19,  13,  12,  12,  12,  12,  12,  13,  13,  13,  13,  13,  13,  13,  13,
     13,  13,  13,  13,  13,  13,  14,  14,  14,  14,  14,  14,  14,  14,  14,  14,
     14,  14,  14,  15,  20,  27,  36,  46,  57,  69,  81,  94, 106, 117, 128, 138,
    146, 153, 157, 160, 161, 160, 156, 151, 144, 135, 125, 114, 102,  90,  77,  65,
     54,  43,  33,  25,  17,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,
     16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,
     16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  16,  15,  15,  15,
     15,  15,  15,  15,  15,  15,  15,  15,  15,  15,  15,  15,  15,  15,  14,  14,
     14,  14,  14,  14,  14,  14,  14,  14,  14,  14,  14,  13,  13,  13,  13,  13,
     13,  13,  13,  13,  13,  13,  13,  13,  13,  12,  12,  12,  12,  12,  12,  12,
     12,  12,  12,  12,  12,  12,  12,  11,  11,  11,  11,  11,  11,  11,  11,  11,
     11,  11,  11,  11,  11,  11,  11,  11,  11,  11,  11,  11,  10,  10,  10,  10,
     10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,  10,
};

#define MARQ_STEP       LED_MARQ_STEP_MS
#define MARQ_TAIL       LED_MARQ_TAIL_LEN
#define MARQ_SPACING    LED_MARQ_SPACING

static uint8_t  s_mode;
static uint8_t  s_intensity;        /* 平滑后的压力强度 0..255 */
static uint8_t  s_intensity_t;      /* 目标值 */
static uint16_t s_phase;            /* 呼吸相位 0..65535 */
static uint32_t s_marq_ms;          /* 跑马灯累计时间 */

/* 呼吸灯一帧 */
static void led_frame_breath(uint32_t elapsed)
{
    uint32_t period;
    uint32_t inc;
    uint32_t env;
    uint32_t peak;
    uint32_t bri;
    uint8_t  r;
    uint8_t  g;
    uint8_t  b;

    if (elapsed > 100UL) {                     /* 长时间阻塞后别一次跳太远 */
        elapsed = 100UL;
    }

    /* 压力越大 -> 周期越短（呼吸越急） */
    period = (uint32_t)LED_BREATH_SLOW_MS -
             (((uint32_t)LED_BREATH_SLOW_MS - (uint32_t)LED_BREATH_FAST_MS) *
              (uint32_t)s_intensity) / 255UL;
    if (period < (uint32_t)LED_BREATH_FAST_MS) {
        period = (uint32_t)LED_BREATH_FAST_MS;
    }

    inc = (65536UL * elapsed) / period;
    s_phase = (uint16_t)((uint32_t)s_phase + inc);

    env = (uint32_t)s_breath_lut[(uint8_t)(s_phase >> 8)];

    /* 压力越大 -> 呼吸峰值越亮 */
    peak = (uint32_t)LED_BREATH_PEAK_MIN +
           (((uint32_t)LED_BREATH_PEAK_MAX - (uint32_t)LED_BREATH_PEAK_MIN) *
            (uint32_t)s_intensity) / 255UL;

    bri = (env * peak) / 255UL;
    bri = (bri * (uint32_t)LED_GLOBAL_BRIGHT) / 255UL;

    r = (uint8_t)(((uint32_t)LED_BREATH_R * bri) / 255UL);
    g = (uint8_t)(((uint32_t)LED_BREATH_G * bri) / 255UL);
    b = (uint8_t)(((uint32_t)LED_BREATH_B * bri) / 255UL);

    ws2812_set_all(r, g, b);
    ws2812_show();
}

/* 跑马灯一帧：金黄 + 翠绿两颗流星，带平方衰减拖尾，慢速绕圈 */
static void led_frame_marquee(uint32_t elapsed)
{
    uint32_t head1;
    uint32_t head2;
    uint16_t i;

    if (elapsed > 100UL) {
        elapsed = 100UL;
    }
    s_marq_ms += elapsed;

    head1 = (s_marq_ms / (uint32_t)MARQ_STEP) % (uint32_t)LED_COUNT;
    head2 = (head1 + (uint32_t)MARQ_SPACING) % (uint32_t)LED_COUNT;

    for (i = 0U; i < (uint16_t)LED_COUNT; i++) {
        uint32_t d1;
        uint32_t d2;
        uint32_t f1;
        uint32_t f2;
        uint32_t bri;
        uint32_t r;
        uint32_t g;
        uint32_t b;

        /* d = 该灯珠落后亮头多少颗，0 = 亮头，越大越暗（尾巴拖在后面） */
        d1 = ((uint32_t)head1 + (uint32_t)LED_COUNT - (uint32_t)i) % (uint32_t)LED_COUNT;
        d2 = ((uint32_t)head2 + (uint32_t)LED_COUNT - (uint32_t)i) % (uint32_t)LED_COUNT;

        f1 = 0UL;
        f2 = 0UL;
        if (d1 < (uint32_t)MARQ_TAIL) {
            uint32_t t = (uint32_t)MARQ_TAIL - d1;
            f1 = (t * t * 255UL) / ((uint32_t)MARQ_TAIL * (uint32_t)MARQ_TAIL);
        }
        if (d2 < (uint32_t)MARQ_TAIL) {
            uint32_t t = (uint32_t)MARQ_TAIL - d2;
            f2 = (t * t * 255UL) / ((uint32_t)MARQ_TAIL * (uint32_t)MARQ_TAIL);
        }

        if ((f1 == 0UL) && (f2 == 0UL)) {
            ws2812_set_pixel(i, 0U, 0U, 0U);
            continue;
        }
        if (f1 >= f2) {
            bri = (f1 * (uint32_t)LED_GLOBAL_BRIGHT) / 255UL;
            r = (uint32_t)LED_MARQ_COLOR1_R;
            g = (uint32_t)LED_MARQ_COLOR1_G;
            b = (uint32_t)LED_MARQ_COLOR1_B;
        } else {
            bri = (f2 * (uint32_t)LED_GLOBAL_BRIGHT) / 255UL;
            r = (uint32_t)LED_MARQ_COLOR2_R;
            g = (uint32_t)LED_MARQ_COLOR2_G;
            b = (uint32_t)LED_MARQ_COLOR2_B;
        }
        ws2812_set_pixel(i,
                         (uint8_t)((r * bri) / 255UL),
                         (uint8_t)((g * bri) / 255UL),
                         (uint8_t)((b * bri) / 255UL));
    }
    ws2812_show();
}

void led_init(void)
{
    s_mode        = LED_MODE_OFF;
    s_intensity   = 0U;
    s_intensity_t = 0U;
    s_phase       = 0U;
    s_marq_ms     = 0U;

    ws2812_init();
    ws2812_clear();
    ws2812_show();
}

void led_set_mode(uint8_t mode)
{
    if (mode > LED_MODE_MARQUEE) {
        return;
    }
    s_mode = mode;
    s_phase = 0U;
    s_marq_ms = 0U;

    if (mode == LED_MODE_OFF) {                /* 关灯：立刻清一次屏 */
        ws2812_clear();
        ws2812_show();
    }
}

uint8_t led_get_mode(void)
{
    return s_mode;
}

void led_set_intensity(uint8_t level)
{
    s_intensity_t = level;
}

void led_tick(void)
{
    static uint32_t last_ms;
    uint32_t now;
    uint32_t elapsed;
    int16_t  diff;

    /* 压力强度再平滑一次：每次向目标靠近 1/4，避免 LED 亮度随 ADC 噪声抖 */
    diff = (int16_t)((int16_t)s_intensity_t - (int16_t)s_intensity);
    s_intensity = (uint8_t)((int16_t)s_intensity + diff / 4);

    if (s_mode == LED_MODE_OFF) {
        last_ms = delay_tick();
        return;
    }

    now = delay_tick();
    if ((uint32_t)(now - last_ms) < (uint32_t)LED_REFRESH_MS) {
        return;
    }
    elapsed = (uint32_t)(now - last_ms);
    last_ms = now;

    if (s_mode == LED_MODE_BREATH) {
        led_frame_breath(elapsed);
    } else {
        led_frame_marquee(elapsed);
    }
}
