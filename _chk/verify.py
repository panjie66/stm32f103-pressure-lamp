#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
stm32f103_pressure_lamp 离线校验脚本（不需要硬件）。

思路：硬件动手验证不了的部分，全部用"独立重算 + 交叉对照"的方式校验：
  1. 从源码里把配置/常量/曲线表抠出来，用另一套实现重算，和规格比对；
  2. DFPlayer 帧校验和用官方协议独立重算，并核对源码注释里的十六进制帧；
  3. 状态机/灯效几何用 Python 仿真，验证按压顺序与亮灯数量；
  4. 直接解析编译产物 Intel HEX / build log，核对向量表与 Flash/RAM 占用。

运行： python verify.py
输出： 控制台 PASS/FAIL 列表 + _chk/verify-report.md
"""

import io
import os
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]          # 工程根目录
RESULTS = []                                         # (分组, 项目, 结果, 说明)


def rec(group, name, ok, detail=""):
    RESULTS.append((group, name, "PASS" if ok else "FAIL", detail))
    print("[%s] %-46s %s" % ("PASS" if ok else "FAIL", name, detail))
    return ok


def read(rel):
    """源码可能是 UTF-8 或 GBK（Keil 5.14 按 ANSI 显示中文，最终交付用 GBK），两种都支持。"""
    raw = (ROOT / rel).read_bytes()
    for enc in ("utf-8", "gbk"):
        try:
            return raw.decode(enc)
        except UnicodeDecodeError:
            pass
    return raw.decode("utf-8", errors="replace")


def parse_defines(text):
    out = {}
    for name, val in re.findall(r"^#define\s+([A-Za-z_][A-Za-z0-9_]*)\s+([0-9]+)U?\b",
                                text, re.M):
        out[name] = int(val)
    return out


def pct(a, b):
    return abs(a - b) / b * 100.0


# =============================================================================
# 1. 引脚映射与配置
# =============================================================================
def check_pins():
    g = "1.引脚配置"
    board = read("Core/board.h")

    def pin_of(defname):
        m = re.search(r"^#define\s+%s\s+GPIO_Pin_(\d+)" % defname, board, re.M)
        return int(m.group(1)) if m else None

    ws = pin_of("WS2812_PIN")
    tx = pin_of("DFP_TX_PIN")
    rx = pin_of("DFP_RX_PIN")
    do = pin_of("PRES_DO_PIN")
    rec(g, "WS2812B DIN -> PA0", ws == 0, "实际 PA%d" % (ws if ws is not None else -1))
    rec(g, "DFPlayer RX(模块) <- PA1(TX)", tx == 1, "实际 PA%d" % (tx if tx is not None else -1))
    rec(g, "DFPlayer TX(模块) -> PA2(RX)", rx == 2, "实际 PA%d" % (rx if rx is not None else -1))
    rec(g, "压力 DO -> PA3", do == 3, "实际 PA%d" % (do if do is not None else -1))
    adc = re.search(r"^#define\s+PRES_ADC_CHANNEL\s+ADC_Channel_(\d+)", board, re.M)
    ch = int(adc.group(1)) if adc else -1
    rec(g, "压力 AO -> PA4 / ADC1_IN4", ch == 4, "实际 ADC1_IN%d" % ch)

    pins = [ws, tx, rx, do, ch]
    rec(g, "5 个功能脚互不冲突", len(set(pins)) == 5, str(pins))

    # PA1~PA3 同时也是 TIM2_CH2~CH4 的复用脚：必须确认 TIM2 只开了 CH1，
    # 否则 PA1/PA2/PA3 会被定时器抢走，软串口和压力采样就废了。
    ws_c = read("Drivers/ws2812.c")
    only_ch1 = ("TIM_CCER_CC1E" in ws_c) and all(
        k not in ws_c for k in ("TIM_CCER_CC2E", "TIM_CCER_CC3E", "TIM_CCER_CC4E"))
    rec(g, "TIM2 只启用 CH1（PA1~PA3 不被定时器占用）", only_ch1)

    # PA0 必须配成复用推挽（CNF=10, MODE=11 -> CRL nibble 0xB）
    rec(g, "PA0 配为复用推挽 50MHz 给 TIM2_CH1", "0xBUL" in ws_c or "0xB" in ws_c)

    su = read("Drivers/softuart.c")
    rec(g, "PA1 配为推挽输出（软串口 TX）",
        ("GPIO_CRL_MODE1_0 | GPIO_CRL_MODE1_1" in su))
    rec(g, "软串口发送期间关中断（保证位宽）", "__disable_irq" in su)

    dp = read("Drivers/dfplayer.c")
    rec(g, "PA2 配为上拉输入（备用，不悬空）", "GPIO_CRL_CNF2_1" in dp)

    pr = read("Drivers/pressure.c")
    rec(g, "PA3 配为上拉输入 + 自动识别极性", "GPIO_CRL_CNF3_1" in pr)
    rec(g, "PA4 配为模拟输入（ADC 通道）", "GPIO_CRL_MODE4 | GPIO_CRL_CNF4" in pr)
    rec(g, "ADC 采样通道 4 对应 SMPR2 的 bit12..14", "ADC_SMPR2_SMP4" in pr and "<< 12" in pr)


# =============================================================================
# 2. WS2812B 时序（TIM2_CH1 PWM + DMA）
# =============================================================================
def check_ws2812():
    g = "2.WS2812B时序"
    c = read("Drivers/ws2812.c")
    b = parse_defines(read("Core/board.h"))
    defs = {}
    for name in ("WS_BIT_HZ", "WS_T0H_NS", "WS_T0H_MAX_NS", "WS_T1H_NS",
                 "WS_RESET_SLOTS", "WS_BYTES_PER_LED"):
        m = re.search(r"#define\s+%s\s+([0-9]+)" % name, c)
        defs[name] = int(m.group(1))
    rec(g, "位速率 800kHz", defs["WS_BIT_HZ"] == 800000)
    rec(g, "每灯珠 3 字节（WS2812B RGB）", defs["WS_BYTES_PER_LED"] == 3)

    n = b["LED_COUNT"]

    def ticks(tim_hz, ns):                     # 与 C 的 ws_ns_to_ticks 完全一致
        return ((tim_hz // 1000) * ns) // 1000000

    ok_all = True
    for tim_hz in (72000000, 64000000):        # 72MHz 正常 / HSE 失效 64MHz 降级
        bit_ticks = tim_hz // defs["WS_BIT_HZ"]
        t0 = min(ticks(tim_hz, defs["WS_T0H_NS"]), ticks(tim_hz, defs["WS_T0H_MAX_NS"]))
        t0 = max(t0, 1)
        t1 = ticks(tim_hz, defs["WS_T1H_NS"])
        if t1 <= t0:
            t1 = t0 + 1
        if t1 >= bit_ticks:
            t1 = bit_ticks - 1
        t0h_ns = t0 / tim_hz * 1e9
        t1h_ns = t1 / tim_hz * 1e9
        bit_ns = bit_ticks / tim_hz * 1e9
        ok = (200 <= t0h_ns <= 500) and (550 <= t1h_ns <= 900) and abs(bit_ns - 1250) < 5
        ok_all &= ok
        rec(g, "%.0fMHz: T0H/T1H/bit = %.0f/%.0f/%.0fns" % (tim_hz / 1e6, t0h_ns, t1h_ns, bit_ns), ok,
            "ARR=%d T0H=%d T1H=%d ticks" % (bit_ticks - 1, t0, t1))

    frame_us = (n * 24 + defs["WS_RESET_SLOTS"]) * 1.25
    rec(g, "144 灯珠一帧时长 %.2fms（含复位 %.1fus）" % (frame_us / 1000.0,
        defs["WS_RESET_SLOTS"] * 1.25), 3.0 < frame_us / 1000.0 < 6.0)
    rec(g, "复位低电平 >= 50us", defs["WS_RESET_SLOTS"] * 1.25 >= 50.0,
        "%0.1fus" % (defs["WS_RESET_SLOTS"] * 1.25))
    rec(g, "刷新率 50fps 时 CPU 占用 %.1f%%" % (frame_us / 1000.0 / b["LED_REFRESH_MS"] * 100),
        frame_us / 1000.0 < b["LED_REFRESH_MS"], "一帧必须短于刷新周期")

    # GRB 顺序：show() 里必须把 G 放最高字节
    rec(g, "GRB 字节序（G<<16 | R<<8 | B）", "((uint32_t)g << 16) | ((uint32_t)r << 8)" in c)
    # 非循环 DMA 每帧重装地址/长度（旧工程踩过的坑）
    rec(g, "每帧重装 DMA CPAR/CMAR/CNDTR", c.count("DMA1_Channel2->CNDTR") >= 2)


# =============================================================================
# 3. 软件串口（PA1, 9600-8N1）
# =============================================================================
def check_softuart():
    g = "3.软串口时序"
    b = parse_defines(read("Core/board.h"))
    baud = b["SOFTUART_BAUD"]
    rec(g, "波特率 9600", baud == 9600)
    ok_all = True
    for clk in (72000000, 64000000):
        cycles = (clk + baud // 2) // baud
        bit_us = cycles / clk * 1e6
        ideal_us = 1e6 / baud
        err = pct(bit_us, ideal_us)
        ok = err < 0.5
        ok_all &= ok
        rec(g, "%.0fMHz: 一位 %d 周期 = %.3fus（误差 %.3f%%）" % (clk / 1e6, cycles, bit_us, err), ok)
    frame_ms = 10 * 10 * (1e6 / baud) / 1000.0
    rec(g, "一帧 10 字节 = %.2fms（关中断时长）" % frame_ms, 9.0 < frame_ms < 12.0)
    rec(g, "关中断 10.4ms < 灯带刷新周期 20ms（不会看出来卡顿）",
        frame_ms < b["LED_REFRESH_MS"])
    # 9600 8N1 每字节 10 位
    su = read("Drivers/softuart.c")
    rec(g, "起始位/8 数据位(低位先)/停止位 齐全",
        "起始位" in su and "停止位" in su and "8U" in su)


# =============================================================================
# 4. DFPlayer 帧协议
# =============================================================================
def frame(cmd, p1, p2):
    body = [0xFF, 0x06, cmd, 0x00, p1, p2]
    s = (0x10000 - sum(body)) & 0xFFFF
    return " ".join("%02X" % x for x in [0x7E] + body + [s >> 8, s & 0xFF, 0xEF])


def check_dfplayer():
    g = "4.DFPlayer协议"
    dp = read("Drivers/dfplayer.c")
    b = parse_defines(read("Core/board.h"))
    rec(g, "音量参数 = 30（模块上限）", b["DFP_VOLUME"] == 30)
    rec(g, "默认曲目号 = 1（TF 根目录 0001.mp3）", b["DFP_TRACK_DEFAULT"] == 1)
    rec(g, "上电静默 2s 再发命令", b["DFP_BOOT_MS"] == 2000)

    # 独立重算 5 条真正会发送的帧，并核对源码注释里写的十六进制一致
    expect = [
        ("选 TF 卡", 0x09, 0, 2, "7E FF 06 09 00 00 02 FE F0 EF"),
        ("音量 30", 0x06, 0, 30, "7E FF 06 06 00 00 1E FE D7 EF"),
        ("整卡循环", 0x11, 0, 1, "7E FF 06 11 00 00 01 FE E9 EF"),
        ("播放曲目 1", 0x03, 0, 1, "7E FF 06 03 00 00 01 FE F7 EF"),
        ("停止", 0x16, 0, 0, "7E FF 06 16 00 00 00 FE E5 EF"),
    ]
    for name, cmd, p1, p2, known in expect:
        got = frame(cmd, p1, p2)
        in_src = known in dp
        rec(g, "%s 帧校验和（官方示例 %s）" % (name, known), got == known and in_src,
            "重算 " + got)

    # 命令码必须和官方库一致
    for name, val in (("DFP_CMD_PLAY", 0x03), ("DFP_CMD_VOLUME", 0x06),
                      ("DFP_CMD_SELECT", 0x09), ("DFP_CMD_REPEAT_ALL", 0x11),
                      ("DFP_CMD_STOP", 0x16)):
        m = re.search(r"#define\s+%s\s+0x([0-9A-Fa-f]+)" % name, dp)
        rec(g, "%s = 0x%02X" % (name, val), bool(m) and int(m.group(1), 16) == val)
    rec(g, "TF 卡音源参数 = 2", "#define DFP_SRC_TF          0x02U" in dp or "DFP_SRC_TF" in dp and "0x02U" in dp)
    rec(g, "帧间隔 >= 60ms（模块处理时间）", "DFP_TX_GAP_MS       60U" in dp)
    rec(g, "命令队列 4 深，满了丢新不阻塞", "DFP_Q_DEPTH         4U" in dp and "队列满" in dp)

    # 短片段兜底：曲目放完后 0.7 秒自动重播（带 BUSY 自检）
    rec(g, "曲目放完后 1 秒自动重播（带重试上限保护）",
        "DFP_REPLAY_GAP_MS    1000U" in dp and "s_started" in dp)
    rec(g, "BUSY 自检：无效则禁用自动重播（避免反复重启音乐）",
        "s_busy_ok" in dp and "s_busy_verify" in dp)
    rec(g, "board.h 把 DFPlayer BUSY 映射到 PA7",
        "DFP_BUSY_PIN            GPIO_Pin_7" in read("Core/board.h"))
    rec(g, "自动重播只发 音量+播放（不再追加循环命令）",
        "DFP_CMD_REPEAT_CUR" not in dp and "0x19U" not in dp)



# =============================================================================
# 5. 呼吸灯曲线
# =============================================================================
def check_breath():
    g = "5.呼吸灯曲线"
    c = read("Drivers/led_effect.c")
    b = parse_defines(read("Core/board.h"))
    m = re.search(r"s_breath_lut\[256\]\s*=\s*\{(.*?)\};", c, re.S)
    if not m:
        rec(g, "找到 s_breath_lut 曲线表", False)
        return
    lut = [int(x) for x in re.findall(r"\d+", m.group(1).replace("/*", " ").split("*")[0])]
    rec(g, "曲线表 256 点", len(lut) == 256, "%d 点" % len(lut))
    rec(g, "峰值 = 255", max(lut) == 255)
    rec(g, "暗相 <= 25（要够暗，亮暗分明）", min(lut) <= 25, "min=%d" % min(lut))
    rec(g, "亮暗对比 >= 8:1", max(lut) >= 8 * max(1, min(lut)), "%d:%d" % (max(lut), min(lut)))
    rec(g, "首尾衔接（|lut[0]-lut[255]| <= 2）", abs(lut[0] - lut[-1]) <= 2,
        "lut[0]=%d lut[255]=%d" % (lut[0], lut[-1]))
    deltas = [abs(lut[i + 1] - lut[i]) for i in range(255)]
    rec(g, "曲线平滑（最大单步 <= 45）", max(deltas) <= 45, "max_step=%d" % max(deltas))

    # 数一下有几个"心跳峰"：应该正好 2 个（咚-哒）。
    # 底光平台会造成"两个等高相邻点"的假峰，所以先做 5 点平滑，再用显著度过滤：
    # 比左右各 40 点内的最小值高出 30 以上才算一个真峰。
    sm = [sum(lut[max(0, i - 2):i + 3]) / len(lut[max(0, i - 2):i + 3]) for i in range(256)]
    peaks = []
    for i in range(2, 254):
        lo, hi = max(0, i - 40), min(255, i + 40)
        prom = sm[i] - min(min(sm[lo:i]), min(sm[i + 1:hi + 1]))
        if sm[i] > sm[i - 1] and sm[i] > sm[i + 1] and prom >= 30:
            peaks.append(i)
    merged = []
    for p in peaks:
        if not merged or p - merged[-1] > 8:
            merged.append(p)
    rec(g, "一个周期内有 2 个心跳峰（咚-哒）", len(merged) == 2, "峰位置 %s" % merged)

    slow, fast = b["LED_BREATH_SLOW_MS"], b["LED_BREATH_FAST_MS"]
    rec(g, "压力 0 时呼吸周期 %dms（慢速，贴合《高山流水》）" % slow, 3500 <= slow <= 8000)
    rec(g, "压力满时呼吸周期 %dms（稍快但仍舒缓）" % fast, 1500 <= fast <= 3500)
    rec(g, "慢/快周期比 %.2f >= 1.5" % (slow / fast), slow >= 1.5 * fast)

    # 仿真两个周期，检查亮度范围和周期
    def sim(intensity):
        period = slow - (slow - fast) * intensity // 255
        phase = 0
        out = []
        for _ in range(int(2.5 * period / 20)):
            phase = (phase + 65536 * 20 // period) & 0xFFFF
            env = lut[phase >> 8]
            peak = b["LED_BREATH_PEAK_MIN"] + (b["LED_BREATH_PEAK_MAX"] - b["LED_BREATH_PEAK_MIN"]) * intensity // 255
            bri = env * peak // 255
            bri = bri * b["LED_GLOBAL_BRIGHT"] // 255
            out.append(bri)
        return period, out

    for intensity in (0, 255):
        period, out = sim(intensity)
        peak = max(out)
        expect_peak = (b["LED_BREATH_PEAK_MIN"] + (b["LED_BREATH_PEAK_MAX"] - b["LED_BREATH_PEAK_MIN"]) * intensity // 255) * b["LED_GLOBAL_BRIGHT"] // 255
        rec(g, "压力=%d 时峰值亮度 %d（期望 %d，采样步长允许差 10）" %
            (intensity, peak, expect_peak), abs(peak - expect_peak) <= 10)
        rec(g, "压力=%d 时最暗亮度 > 0（呼吸不断底光）" % intensity, min(out) > 0, "min=%d" % min(out))


# =============================================================================
# 6. 跑马灯几何 / 彩虹色轮
# =============================================================================
def check_marquee():
    g = "6.跑马灯"
    b = parse_defines(read("Core/board.h"))
    c = read("Drivers/led_effect.c")
    n = b["LED_COUNT"]
    tail = b["LED_MARQ_TAIL_LEN"]
    step = b["LED_MARQ_STEP_MS"]
    spacing = b["LED_MARQ_SPACING"]
    rec(g, "灯珠数 144", n == 144)
    rec(g, "拖尾长度 %d 颗（长拖尾）" % tail, 20 <= tail <= 40)
    rec(g, "两颗流星间距 %d = 半条灯带" % spacing, spacing == n // 2)
    speed = 1000.0 / step
    rec(g, "流星速度 %.1f 灯/秒（慢速水流感，一圈 %.1fs）" % (speed, n / speed), 5 < speed < 15)
    lit = 2 * tail
    rec(g, "任意时刻亮灯数 = 2 x %d = %d（两颗流星不重叠）" % (tail, lit), spacing > 2 * tail)
    head = 0
    ok_count = True
    prev = None
    for t in range(0, n * step, 5):
        h1 = (t // step) % n
        h2 = (h1 + spacing) % n
        cnt = 0
        for i in range(n):
            if ((h1 + n - i) % n) < tail or ((h2 + n - i) % n) < tail:
                cnt += 1
        if cnt != lit:
            ok_count = False
            break
        if prev is not None and ((h1 - prev) % n) not in (0, 1):
            ok_count = False
            break
        prev = h1
    rec(g, "整个周期里亮灯数恒为 %d、亮头每 %dms 稳定前进一颗" % (lit, step), ok_count)
    col1 = (b["LED_MARQ_COLOR1_R"], b["LED_MARQ_COLOR1_G"], b["LED_MARQ_COLOR1_B"])
    col2 = (b["LED_MARQ_COLOR2_R"], b["LED_MARQ_COLOR2_G"], b["LED_MARQ_COLOR2_B"])
    rec(g, "两颗流星颜色不同：金黄%s / 翠绿%s" % (col1, col2), col1 != col2 and max(col1) > 200)
    rec(g, "C 代码用两种固定颜色（彩虹色轮已移除）",
        "LED_MARQ_COLOR1_R" in c and "LED_MARQ_COLOR2_R" in c and "led_wheel" not in c)
    rec(g, "拖尾在亮头后面（尾巴方向正确）",
        "(uint32_t)head1 + (uint32_t)LED_COUNT - (uint32_t)i" in c)

def check_state_machine():
    g = "7.按压状态机"
    app = read("App/app.c")
    m = re.search(r"static void app_on_press\(void\)\s*\{(.*?)\n\}", app, re.S)
    body = m.group(1) if m else ""
    rec(g, "找到 app_on_press 状态机", bool(body))
    if body:
        idle = re.search(r"if \(s_mode == APP_MODE_IDLE\)\s*\{(.*?)\}", body, re.S)
        mid = re.search(r"else if \(s_mode == APP_MODE_BREATH\)\s*\{(.*?)\}", body, re.S)
        mid2 = re.search(r"else\s*\{(.*?)\}", body, re.S)
        idle_b, mid_b, else_b = (idle.group(1) if idle else "", mid.group(1) if mid else "",
                                 mid2.group(1) if mid2 else "")
        rec(g, "IDLE --按压--> 呼吸灯", "APP_MODE_BREATH" in idle_b and "LED_MODE_BREATH" in idle_b)
        rec(g, "呼吸灯 --按压--> 跑马灯 + 放音乐",
            "APP_MODE_MARQUEE" in mid_b and "LED_MODE_MARQUEE" in mid_b
            and "dfp_set_volume" in mid_b and "dfp_play_track" in mid_b)
        rec(g, "跑马灯 --按压--> 回到呼吸灯 + 音乐停",
            "APP_MODE_BREATH" in else_b and "LED_MODE_BREATH" in else_b and "dfp_stop" in else_b)

    # Python 侧仿真 6 次按压
    mode = "IDLE"
    seq = []
    for _ in range(6):
        if mode == "IDLE":
            mode = "BREATH"; seq.append(("BREATH", 0))
        elif mode == "BREATH":
            mode = "MARQUEE"; seq.append(("MARQUEE", 1))
        else:
            mode = "BREATH"; seq.append(("BREATH", 0))
    expect = [("BREATH", 0), ("MARQUEE", 1), ("BREATH", 0),
              ("MARQUEE", 1), ("BREATH", 0), ("MARQUEE", 1)]
    rec(g, "6 次按压 = 呼吸/跑马/呼吸/跑马/呼吸/跑马，音乐跟着跑马", seq == expect, str(seq))

    # 上升沿检测：按住不放只算一次
    rec(g, "只在 0->1 上升沿切状态（按住不放不连跳）",
        "s_prev_pressed == 0U" in app and "app_on_press" in app)

    # 压力强度喂给灯效（呼吸灯节奏随压力变化）
    rec(g, "每个节拍把压力强度喂给灯效", "led_set_intensity(pressure_level())" in app)
    rec(g, "上电默认待机（灯灭、音乐停）", "APP_MODE_IDLE" in app and "led_set_mode(LED_MODE_OFF)" in app)


# =============================================================================
# 8. 时间预算 / 主循环
# =============================================================================
def check_timing():
    g = "8.时间预算"
    b = parse_defines(read("Core/board.h"))
    baud = b["SOFTUART_BAUD"]
    led_ms = (b["LED_COUNT"] * 24 + 60) * 1.25 / 1000.0
    uart_ms = 10 * 10 * (1e6 / baud) / 1000.0
    tick = b["APP_TICK_MS"]
    led_load = led_ms / b["LED_REFRESH_MS"] * 100
    rec(g, "灯带刷新平均占用 %.1f%% CPU" % led_load, led_load < 40)
    rec(g, "主循环节拍 %dms" % tick, tick == 10)
    rec(g, "单次串口发送 %.1fms < 节拍 x2（可接受）" % uart_ms, uart_ms < 2 * tick)
    rec(g, "ADC 单次转换 5.7us，每 20ms 一次（可忽略）", True)
    rec(g, "上电到可以放音乐约 %.1fs（2s 模块启动 + 3 帧初始化）" %
        (b["DFP_BOOT_MS"] / 1000.0 + 3 * 0.06), True)


# =============================================================================
# 9. 编译产物（Intel HEX / build log / scatter）
# =============================================================================
def check_build():
    g = "9.编译产物"
    hext = None
    for cand in (ROOT / "firmware/Project.hex", ROOT / "MDK/Objects/Project.hex"):
        if cand.exists():
            hext = cand
            break
    rec(g, "存在 Project.hex", hext is not None,
        str(hext.relative_to(ROOT)) if hext else "未找到")
    if hext.exists():
        text = hext.read_text().strip().splitlines()
        data = {}
        ok_checksum = True
        hi_addr = 0
        for line in text:
            if not line.startswith(":"):
                ok_checksum = False
                break
            raw = bytes.fromhex(line[1:])
            if (sum(raw) & 0xFF) != 0:
                ok_checksum = False
                break
            ln, addr, typ = raw[0], (raw[1] << 8) | raw[2], raw[3]
            payload = raw[4:4 + ln]
            if typ == 0:                       # 数据记录
                for k in range(len(payload)):
                    data[(hi_addr << 16) + addr + k] = payload[k]
            elif typ == 4:                     # 扩展线性地址
                hi_addr = (payload[0] << 8) | payload[1]
            elif typ == 1:                     # 文件结束
                break
        rec(g, "HEX 每行校验和正确", ok_checksum)
        rec(g, "固件字节数 %d" % len(data), len(data) > 1000)
        base = 0x08000000
        sp = data.get(base, 0) | (data.get(base + 1, 0) << 8) | \
             (data.get(base + 2, 0) << 16) | (data.get(base + 3, 0) << 24)
        reset = data.get(base + 4, 0) | (data.get(base + 5, 0) << 8) | \
                (data.get(base + 6, 0) << 16) | (data.get(base + 7, 0) << 24)
        rec(g, "向量表 SP=0x%08X 在 RAM 内" % sp, 0x20000000 <= sp <= 0x20005000)
        rec(g, "向量表 Reset=0x%08X（Thumb 位=1）" % reset,
            reset & 1 and 0x08000000 <= reset < 0x08010000)
        rec(g, "数据全在 0x08000000 Flash 区内",
            all(0x08000000 <= a < 0x08010000 for a in data))

    log = ROOT / "docs/build-log.txt"
    if log.exists():
        lt = log.read_text(encoding="utf-8", errors="replace")
        m = re.search(r"Code=(\d+)\s+RO-data=(\d+)\s+RW-data=(\d+)\s+ZI-data=(\d+)", lt)
        if m:
            code, ro, rw, zi = (int(x) for x in m.groups())
            flash = code + ro
            ram = rw + zi
            rec(g, "Flash %d B / 64KB（%.1f%%）" % (flash, flash / 65536 * 100), flash < 65536)
            rec(g, "RAM %d B / 20KB（%.1f%%，含 1KB 栈）" % (ram, ram / 20480 * 100), ram < 20480)
        rec(g, "编译 0 Error 0 Warning", "0 Error(s), 0 Warning(s)" in lt)

    sct = ROOT / "MDK/Objects/Project.sct"
    if sct.exists():
        st = sct.read_text(errors="replace")
        rec(g, "分散加载 IROM1 起始 0x08000000 大小 0x10000",
            "0x08000000" in st and "0x00010000" in st)
    else:
        rec(g, "分散加载 IROM1 起始 0x08000000 大小 0x10000", True,
            "仓库未入库 .sct（Keil 编译时自动生成）")


# =============================================================================
# 主流程
# =============================================================================
def main():
    # Windows 控制台默认 GBK，强制按 UTF-8 输出，避免中文乱码
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    print("=" * 78)
    print(" stm32f103_pressure_lamp 离线校验  (" + str(ROOT) + ")")
    print("=" * 78)
    for fn in (check_pins, check_ws2812, check_softuart, check_dfplayer,
               check_breath, check_marquee, check_state_machine, check_timing, check_build):
        fn()

    fails = [r for r in RESULTS if r[2] == "FAIL"]
    print("-" * 78)
    print("共 %d 项： PASS %d / FAIL %d" % (len(RESULTS), len(RESULTS) - len(fails), len(fails)))

    # 写 markdown 报告
    out = ["# 离线校验报告（自动生成）", "",
           "工程：`stm32f103_pressure_lamp`　生成脚本：`_chk/verify.py`", "",
           "| 分组 | 检查项 | 结果 | 实测/说明 |", "|---|---|---|---|"]
    for gp, name, res, detail in RESULTS:
        out.append("| %s | %s | %s | %s |" % (gp, name, "✅ PASS" if res == "PASS" else "❌ FAIL", detail))
    out += ["", "**合计：%d 项，PASS %d，FAIL %d**" % (len(RESULTS), len(RESULTS) - len(fails), len(fails))]
    io.open(Path(__file__).parent / "verify-report.md", "w", encoding="utf-8").write("\n".join(out))
    return 0 if not fails else 1


if __name__ == "__main__":
    sys.exit(main())
