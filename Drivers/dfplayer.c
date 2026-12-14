/* ============================================================================
 * DFPlayer mini 命令层（简化稳定版）。
 *
 * 帧格式：7E FF 06 CMD 00 P1 P2 CHK_H CHK_L EF
 * 校验和 = 0x10000 - (FF+06+CMD+00+P1+P2)
 *
 * 典型帧（本工程会发送的，可直接用串口助手对照）：
 *   选 TF 卡    : 7E FF 06 09 00 00 02 FE F0 EF
 *   音量 30     : 7E FF 06 06 00 00 1E FE D7 EF
 *   整卡循环    : 7E FF 06 11 00 00 01 FE E9 EF
 *   播放曲目 1  : 7E FF 06 03 00 00 01 FE F7 EF
 *   停止        : 7E FF 06 16 00 00 00 FE E5 EF
 *
 * 时序设计：
 *   - 模块上电约 1.5~2s 才能收命令，上电初期命令只进 4 深队列；
 *   - 初始化完成瞬间依次补发"选卡 / 音量 30 / 整卡循环 / 停止（待机静音）"；
 *   - 帧与帧之间至少隔 60ms；
 *   - 本工程不读模块回包，发送后不同步等应答，不会卡死主循环。
 *
 * 历史说明：曾经加过"BUSY 看门狗自动重播 + 单曲循环命令"，
 * 在部分模块上会把音乐反复重启（表现为"只播一小段"），已回退为这个简单可靠的版本。
 * PA7 上的 BUSY 线现在不用了，留着不接也不影响。
 * ==========================================================================*/

#include "board.h"
#include "delay.h"
#include "dfplayer.h"
#include "softuart.h"

#define DFP_FRAME_LEN       10U
#define DFP_Q_DEPTH         4U
#define DFP_TX_GAP_MS       60U     /* 两帧之间的最小间隔 */
#define DFP_TRACK_MAX       3000U   /* 根目录曲目号上限 */

/* BUSY(PA7) 自动重播参数 */
#define DFP_BUSY_CAL_MS       3500U /* 上电多久后校准 BUSY 的"空闲电平" */
#define DFP_REPLAY_GAP_MS    1000U  /* 曲目放完后多久重新拉起（太短模块来不及响应会抖） */
#define DFP_REPLAY_GAP_MAX_MS 3000U /* 连续重试多次仍不行就放慢到 3 秒，避免狂发命令 */

/* 命令码 */
#define DFP_CMD_PLAY        0x03U
#define DFP_CMD_VOLUME      0x06U
#define DFP_CMD_SELECT      0x09U
#define DFP_CMD_REPEAT_ALL  0x11U
#define DFP_CMD_STOP        0x16U

#define DFP_SRC_TF          0x02U   /* 音源：TF 卡 */

static uint8_t  s_q[DFP_Q_DEPTH][3];   /* [命令][参数高][参数低] */
static uint8_t  s_q_head;
static uint8_t  s_q_cnt;
static uint8_t  s_tx_seen;             /* 1 = 至少发过一帧 */
static uint32_t s_tx_tick;
static uint32_t s_boot_tick;
static uint8_t  s_boot_done;
static uint8_t  s_vol;
static uint8_t  s_playing;
static uint16_t s_pending_track;       /* 模块还没就绪时的待播曲目 */
static uint16_t s_track;               /* 当前点播的曲目号（重播用） */
static uint8_t  s_busy_idle;           /* BUSY 在"没播放"时的电平（自动校准） */
static uint8_t  s_busy_cal;            /* 1 = BUSY 空闲电平已校准 */
static uint8_t  s_busy_ok;             /* 1 = 实测确认 BUSY 能反映播放状态 */
static uint8_t  s_busy_verify;         /* 1 = 正在验证 BUSY 是否有效 */
static uint32_t s_busy_verify_tick;    /* 验证开始时刻 */
static uint32_t s_play_tick;           /* 最近一次确认"在播放"的时刻 */
static uint8_t  s_retry;               /* 连续重试次数（用于退避/放弃） */
static uint8_t  s_started;             /* 1 = 本轮点播确实播出来过 */

/* 发一帧（阻塞约 10.4ms） */
static void dfp_send(uint8_t cmd, uint8_t p1, uint8_t p2)
{
    uint8_t  f[DFP_FRAME_LEN];
    uint16_t sum;

    sum = (uint16_t)(0x10000UL - (0xFFUL + 0x06UL + (uint32_t)cmd +
                                  (uint32_t)p1 + (uint32_t)p2));

    f[0] = 0x7EU;
    f[1] = 0xFFU;
    f[2] = 0x06U;
    f[3] = cmd;
    f[4] = 0x00U;                      /* 00 = 不需要模块回执 */
    f[5] = p1;
    f[6] = p2;
    f[7] = (uint8_t)(sum >> 8);
    f[8] = (uint8_t)(sum & 0xFFU);
    f[9] = 0xEFU;

    softuart_write(f, DFP_FRAME_LEN);
    s_tx_tick = delay_tick();
    s_tx_seen = 1U;
}

/* 队列推进：每次最多发一帧，且两帧间隔 >= 60ms。不阻塞。 */
static void dfp_flush(void)
{
    uint8_t cmd;
    uint8_t p1;
    uint8_t p2;

    if ((s_boot_done == 0U) || (s_q_cnt == 0U)) {
        return;
    }
    if ((s_tx_seen != 0U) && ((uint32_t)(delay_tick() - s_tx_tick) < DFP_TX_GAP_MS)) {
        return;
    }
    cmd = s_q[s_q_head][0];
    p1  = s_q[s_q_head][1];
    p2  = s_q[s_q_head][2];
    s_q_head = (uint8_t)((s_q_head + 1U) % DFP_Q_DEPTH);
    s_q_cnt--;
    dfp_send(cmd, p1, p2);
}

static void dfp_enqueue(uint8_t cmd, uint8_t p1, uint8_t p2)
{
    uint8_t slot;

    if (s_q_cnt >= DFP_Q_DEPTH) {       /* 队列满就丢新命令，绝不阻塞 */
        return;
    }
    slot = (uint8_t)((s_q_head + s_q_cnt) % DFP_Q_DEPTH);
    s_q[slot][0] = cmd;
    s_q[slot][1] = p1;
    s_q[slot][2] = p2;
    s_q_cnt++;
    dfp_flush();
}

#if DFP_BUSY_ENABLE
static uint8_t dfp_busy_level(void)
{
    return ((DFP_BUSY_GPIO->IDR & DFP_BUSY_PIN) != 0UL) ? 1U : 0U;
}
#endif

void dfp_init(void)
{
    uint8_t i;

    s_q_head        = 0U;
    s_q_cnt         = 0U;
    s_tx_seen       = 0U;
    s_tx_tick       = 0U;
    s_boot_tick     = delay_tick();
    s_boot_done     = 0U;
    s_vol           = DFP_VOLUME;
    s_playing       = 0U;
    s_pending_track = 0U;
    s_track         = DFP_TRACK_DEFAULT;
    s_busy_idle     = 0U;
    s_busy_cal      = 0U;
    s_busy_ok       = 0U;
    s_busy_verify   = 0U;
    s_busy_verify_tick = 0U;
    s_play_tick     = 0U;
    s_retry         = 0U;
    s_started       = 0U;
    for (i = 0U; i < DFP_Q_DEPTH; i++) {
        s_q[i][0] = 0U;
        s_q[i][1] = 0U;
        s_q[i][2] = 0U;
    }

    softuart_init();                    /* PA1 推挽输出 + DWT 计时 */

    /* PA2（模块 TX 方向）只是备用脚，配成上拉输入，防止悬空噪声 */
    DFP_RX_GPIO->CRL &= ~(GPIO_CRL_MODE2 | GPIO_CRL_CNF2);
    DFP_RX_GPIO->CRL |= GPIO_CRL_CNF2_1;
    DFP_RX_GPIO->BSRR = DFP_RX_PIN;     /* ODR=1 -> 上拉 */

#if DFP_BUSY_ENABLE
    /* PA7：BUSY 输入，上拉（模块推挽输出，上拉只是兜底） */
    DFP_BUSY_GPIO->CRL &= ~(GPIO_CRL_MODE7 | GPIO_CRL_CNF7);
    DFP_BUSY_GPIO->CRL |= GPIO_CRL_CNF7_1;
    DFP_BUSY_GPIO->BSRR = DFP_BUSY_PIN;
#endif

    /* 上电这里不发命令。模块自己会开机，硬塞命令会被忽略；
     * dfp_poll() 等满 DFP_BOOT_MS 后再依次发"选卡/音量/循环/停止"。 */
}

void dfp_poll(void)
{
    uint32_t now;

    now = delay_tick();

    if (s_boot_done == 0U) {
        if ((uint32_t)(now - s_boot_tick) >= DFP_BOOT_MS) {
            s_boot_done = 1U;
            dfp_enqueue(DFP_CMD_SELECT, 0x00U, DFP_SRC_TF);   /* 选 TF 卡 */
            dfp_enqueue(DFP_CMD_VOLUME, 0x00U, s_vol);        /* 音量 30 */
#if DFP_LOOP_ALL
            dfp_enqueue(DFP_CMD_REPEAT_ALL, 0x00U, 0x01U);    /* 整卡循环 */
#endif
            /* 待机默认不放音乐：模块上电常会自动播第一首，这里统一停掉 */
            dfp_enqueue(DFP_CMD_STOP, 0x00U, 0x00U);
        }
    }

    dfp_flush();

#if DFP_BUSY_ENABLE
    /* 初始化命令发完（此时模块已被要求停止）后，采样判断 BUSY 的"空闲电平" */
    if ((s_busy_cal == 0U) && (s_boot_done != 0U) && (s_q_cnt == 0U) &&
        ((uint32_t)(now - s_boot_tick) >= DFP_BUSY_CAL_MS) &&
        ((s_tx_seen == 0U) || ((uint32_t)(now - s_tx_tick) >= DFP_TX_GAP_MS))) {
        uint8_t i;
        uint8_t highs = 0U;
        for (i = 0U; i < 20U; i++) {
            if (dfp_busy_level() != 0U) {
                highs++;
            }
            delay_ms(2);
        }
        s_busy_idle = (highs > 10U) ? 1U : 0U;
        s_busy_cal  = 1U;
    }

    /* 自检：每次点播后 3 秒内 BUSY 电平有变化，才认为 BUSY 有效、启用自动重播 */
    if ((s_busy_cal != 0U) && (s_busy_verify != 0U)) {
        if (dfp_busy_level() != s_busy_idle) {
            s_busy_ok = 1U;
            s_busy_verify = 0U;
            s_play_tick = now;
            s_retry = 0U;
        } else if ((uint32_t)(now - s_busy_verify_tick) >= 3000UL) {
            s_busy_ok = 0U;              /* BUSY 无效：不启用自动重播 */
            s_busy_verify = 0U;
        }
    }

    /* 自动重播：只在"确实播出来过、又自然结束"之后才重播；
     * 如果命令发出去一直没播（模块没准备好/异常），最多重试 2 次就放弃，
     * 避免反复重启导致音乐/指示灯"一闪一闪"。 */
    if ((s_busy_ok != 0U) && (s_playing != 0U)) {
        if (dfp_busy_level() != s_busy_idle) {
            s_started = 1U;                        /* 播出来了 */
            s_play_tick = now;
            s_retry = 0U;
        } else if (s_started != 0U) {
            /* 已经播过 -> 自然结束：等 DFP_REPLAY_GAP_MS 后重播 */
            if ((uint32_t)(now - s_play_tick) >= (uint32_t)DFP_REPLAY_GAP_MS) {
                dfp_enqueue(DFP_CMD_VOLUME, 0x00U, s_vol);
                dfp_enqueue(DFP_CMD_PLAY, (uint8_t)(s_track >> 8),
                            (uint8_t)(s_track & 0xFFU));
                s_started = 0U;                    /* 等它重新开始 */
                s_play_tick = now;
            }
        } else {
            /* 发了播放但一直没开始：重试最多 2 次，然后安静等待下次按键 */
            uint32_t wait = (s_retry < 2U) ? 2000UL : 8000UL;
            if ((uint32_t)(now - s_play_tick) >= wait) {
                if (s_retry < 2U) {
                    dfp_enqueue(DFP_CMD_VOLUME, 0x00U, s_vol);
                    dfp_enqueue(DFP_CMD_PLAY, (uint8_t)(s_track >> 8),
                                (uint8_t)(s_track & 0xFFU));
                    s_play_tick = now;
                    s_retry++;
                }
            }
        }
    }
#endif

    /* 上电 2s 内用户就按了传感器：等初始化命令发完再补播 */
    if ((s_boot_done != 0U) && (s_q_cnt == 0U) && (s_pending_track != 0U) &&
        ((s_tx_seen == 0U) || ((uint32_t)(delay_tick() - s_tx_tick) >= DFP_TX_GAP_MS))) {
        uint16_t t;
        t = s_pending_track;
        s_pending_track = 0U;
        dfp_play_track(t);
    }
}

void dfp_play_track(uint16_t track)
{
    if ((track == 0U) || (track > DFP_TRACK_MAX)) {
        return;
    }
    if (s_boot_done == 0U) {            /* 还没就绪：记下来，之后自动补播 */
        s_pending_track = track;
        s_playing = 1U;
        return;
    }
    s_track = track;
    dfp_enqueue(DFP_CMD_VOLUME, 0x00U, s_vol);
    dfp_enqueue(DFP_CMD_PLAY, (uint8_t)(track >> 8), (uint8_t)(track & 0xFFU));
    s_playing = 1U;
    s_play_tick = delay_tick();
    s_retry = 0U;
    s_started = 0U;
    s_busy_verify = 1U;                  /* 每轮点播都先验证 BUSY 是否可信 */
    s_busy_verify_tick = delay_tick();
}

void dfp_stop(void)
{
    s_pending_track = 0U;
    s_playing = 0U;
    if (s_boot_done == 0U) {            /* 还没初始化，没什么可停的 */
        return;
    }
    dfp_enqueue(DFP_CMD_STOP, 0x00U, 0x00U);
}

void dfp_set_volume(uint8_t vol)
{
    if (vol > 30U) {
        vol = 30U;
    }
    s_vol = vol;
    if (s_boot_done == 0U) {            /* 初始化时会自动带当前音量 */
        return;
    }
    dfp_enqueue(DFP_CMD_VOLUME, 0x00U, s_vol);
}

uint8_t dfp_is_ready(void)
{
    return s_boot_done;
}

uint8_t dfp_is_playing(void)
{
    return s_playing;
}
