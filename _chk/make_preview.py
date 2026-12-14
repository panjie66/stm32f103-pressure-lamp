#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
生成灯效预览（不需要硬件、不需要联网）：
  docs/preview.png  —— 呼吸灯曲线 + 两种灯效的灯带快照
  docs/preview.gif  —— 一个呼吸周期 + 一圈跑马灯的动画

渲染用的是和固件完全相同的公式与曲线表（从 Core/board.h、Drivers/led_effect.c 里读），
所以图里看到的就是烧进去以后灯带的样子（颜色已按 WS2812B 的实际亮度缩放着色）。

运行： python make_preview.py
"""

import io
import math
import re
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
DOCS = ROOT / "docs"
DOCS.mkdir(exist_ok=True)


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
    for name, val in re.findall(r"^#define\s+([A-Za-z_][A-Za-z0-9_]*)\s+([0-9]+)U?\b", text, re.M):
        out[name] = int(val)
    return out


B = parse_defines(read("Core/board.h"))
C = read("Drivers/led_effect.c")
m = re.search(r"s_breath_lut\[256\]\s*=\s*\{(.*?)\};", C, re.S)
LUT = [int(x) for x in re.findall(r"\d+", m.group(1))]

N = B["LED_COUNT"]
TAIL = B["LED_MARQ_TAIL_LEN"]
SPACING = B["LED_MARQ_SPACING"]
COL1 = (B["LED_MARQ_COLOR1_R"], B["LED_MARQ_COLOR1_G"], B["LED_MARQ_COLOR1_B"])
COL2 = (B["LED_MARQ_COLOR2_R"], B["LED_MARQ_COLOR2_G"], B["LED_MARQ_COLOR2_B"])
STEP = B["LED_MARQ_STEP_MS"]
GLOBAL = B["LED_GLOBAL_BRIGHT"]
BR = (B["LED_BREATH_R"], B["LED_BREATH_G"], B["LED_BREATH_B"])
PEAK_MIN, PEAK_MAX = B["LED_BREATH_PEAK_MIN"], B["LED_BREATH_PEAK_MAX"]
SLOW, FAST = B["LED_BREATH_SLOW_MS"], B["LED_BREATH_FAST_MS"]

BG = (16, 18, 24)
FG = (235, 235, 240)
DIM = (130, 135, 150)
ACCENT = (255, 176, 64)


def load_font(size, bold=False):
    cands = [r"C:\Windows\Fonts\msyhbd.ttc" if bold else r"C:\Windows\Fonts\msyh.ttc",
             r"C:\Windows\Fonts\msyh.ttc",
             r"C:\Windows\Fonts\simhei.ttf",
             r"C:\Windows\Fonts\Deng.ttf"]
    for c in cands:
        try:
            return ImageFont.truetype(c, size)
        except Exception:
            continue
    return ImageFont.load_default()


FONT_T = load_font(22, True)
FONT_S = load_font(14)
FONT_XS = load_font(12)


# ---------------------------------------------------------------- 固件同款算法
def breath_pixel(phase, intensity):
    """phase: 0..65535, 返回 (r,g,b)"""
    env = LUT[(phase >> 8) & 0xFF]
    peak = PEAK_MIN + (PEAK_MAX - PEAK_MIN) * intensity // 255
    bri = env * peak // 255
    bri = bri * GLOBAL // 255
    return (BR[0] * bri // 255, BR[1] * bri // 255, BR[2] * bri // 255)


def wheel(pos):
    pos &= 0xFF
    if pos < 85:
        return (255 - pos * 3, pos * 3, 0)
    if pos < 170:
        q = pos - 85
        return (0, 255 - q * 3, q * 3)
    q = pos - 170
    return (q * 3, 0, 255 - q * 3)


def marquee_frame(ms):
    """返回 144 个像素的 RGB 列表（金黄 + 翠绿两颗流星，平方衰减长拖尾）"""
    head1 = (ms // STEP) % N
    head2 = (head1 + SPACING) % N
    out = []
    for i in range(N):
        d1 = (head1 + N - i) % N
        d2 = (head2 + N - i) % N
        f1 = ((TAIL - d1) * (TAIL - d1) * 255 // (TAIL * TAIL)) if d1 < TAIL else 0
        f2 = ((TAIL - d2) * (TAIL - d2) * 255 // (TAIL * TAIL)) if d2 < TAIL else 0
        if f1 == 0 and f2 == 0:
            out.append((0, 0, 0))
            continue
        if f1 >= f2:
            bri = f1 * GLOBAL // 255
            col = COL1
        else:
            bri = f2 * GLOBAL // 255
            col = COL2
        out.append((col[0] * bri // 255, col[1] * bri // 255, col[2] * bri // 255))
    return out


# ---------------------------------------------------------------- 画灯带
LED_W, LED_H = 5, 22


def draw_strip(draw, pixels, x0, y0, label=None, label_font=None):
    for i, (r, g, b) in enumerate(pixels):
        x = x0 + i * LED_W
        draw.rectangle([x, y0, x + LED_W - 1, y0 + LED_H - 1], fill=(r, g, b))
    # 灯带外框
    draw.rectangle([x0 - 1, y0 - 1, x0 + len(pixels) * LED_W, y0 + LED_H],
                   outline=(70, 74, 88))
    if label:
        draw.text((x0, y0 + LED_H + 6), label, font=label_font or FONT_XS, fill=DIM)


# ---------------------------------------------------------------- 静态预览图
def make_png():
    W, H = 1 + N * LED_W + 1, 0
    left = 24
    canvas_w = left + N * LED_W + 24
    canvas_h = 846
    img = Image.new("RGB", (canvas_w, canvas_h), BG)
    d = ImageDraw.Draw(img)

    d.text((left, 18), "STM32F103C8T6 压力感应灯带 · 灯效预览", font=FONT_T, fill=FG)
    d.text((left, 50), "WS2812B 144 颗 | PA0 出波形 | 压力 DO=PA3 / AO=PA4 | DFPlayer 音量 30",
           font=FONT_S, fill=DIM)

    # ---- 呼吸灯曲线 ----
    d.text((left, 88), "① 呼吸灯（第 1/3/5… 次受压）：慢速双跳呼吸波，贴合《高山流水》的舒缓节奏",
           font=FONT_S, fill=ACCENT)
    plot_x, plot_y, plot_w, plot_h = left, 116, N * LED_W, 190
    d.rectangle([plot_x, plot_y, plot_x + plot_w, plot_y + plot_h], outline=(60, 64, 78))

    def curve_bri(phase, intensity):
        env = LUT[(phase >> 8) & 0xFF]
        peak = PEAK_MIN + (PEAK_MAX - PEAK_MIN) * intensity // 255
        return env * peak // 255

    for intensity, color, name in ((0, (255, 196, 96), "压力 0（周期 %.1fs）" % (SLOW / 1000.0)),
                                   (255, (255, 92, 60), "压力满（周期 %.1fs）" % (FAST / 1000.0))):
        pts = []
        total = 2 * (SLOW if intensity == 0 else FAST)          # 画两个周期
        for t in range(0, total, 4):
            period = SLOW - (SLOW - FAST) * intensity // 255
            phase = int(65536 * t / period) & 0xFFFF
            v = curve_bri(phase, intensity)
            x = plot_x + int((t / total) * plot_w)
            y = plot_y + plot_h - 8 - int(v / 255 * (plot_h - 20))
            pts.append((x, y))
        d.line(pts, fill=color, width=2)
    # 网格与刻度
    for k in range(5):
        y = plot_y + 8 + k * (plot_h - 16) // 4
        d.line([plot_x, y, plot_x + plot_w, y], fill=(40, 43, 54))
        d.text((plot_x - 20, y - 7), str(100 - k * 25) + "%", font=FONT_XS, fill=DIM)
    d.text((plot_x, plot_y + plot_h + 6), "一个周期内: 强拍 → 弱拍 → 缓慢回落（谷值约 4%，亮暗分明）",
           font=FONT_XS, fill=DIM)

    # ---- 呼吸灯灯带快照 ----
    y = 356
    d.text((left, y), "呼吸灯灯带快照（按周期相位取样）", font=FONT_S, fill=ACCENT)
    y += 26
    for k in range(4):
        phase = int(65536 * k / 4)
        pix = breath_pixel(phase, 0)
        draw_strip(d, [pix] * N, left, y, "相位 %d/4" % k, FONT_XS)
        y += LED_H + 26

    # ---- 跑马灯灯带快照 ----
    y += 14
    d.text((left, y), "② 跑马灯（第 2/4/6… 次受压 + 放音乐）：金黄 + 翠绿双流星，长拖尾，慢速",
           font=FONT_S, fill=ACCENT)
    y += 26
    for k in range(4):
        ms = k * 8 * STEP
        draw_strip(d, marquee_frame(ms), left, y, "t = %dms（亮灯 %d 颗，带拖尾）" % (ms, 2 * TAIL), FONT_XS)
        y += LED_H + 26

    img.save(DOCS / "preview.png", optimize=True)
    print("写入", DOCS / "preview.png", img.size)


# ---------------------------------------------------------------- 动画 GIF
def make_gif():
    left, top = 20, 54
    W = left + N * LED_W + 20
    H = 190
    fps = 10
    frames = []
    # 呼吸灯：一个周期（默认压力=0）
    period = SLOW
    n_breath = int(period / 1000.0 * fps)
    for k in range(n_breath):
        t = k * period / n_breath
        phase = int(65536 * t / period) & 0xFFFF
        img = Image.new("RGB", (W, H), BG)
        d = ImageDraw.Draw(img)
        d.text((left, 10), "呼吸灯：慢速双跳呼吸波（4.8s / 周期）", font=FONT_S, fill=ACCENT)
        draw_strip(d, [breath_pixel(phase, 0)] * N, left, top)
        d.text((left, top + LED_H + 14), "t = %.2fs  /  周期 %.1fs" % (t / 1000.0, period / 1000.0),
               font=FONT_XS, fill=DIM)
        frames.append(img)
    # 跑马灯：一整圈
    n_lap = 80  # 只录半圈，GIF 别太大
    for k in range(n_lap):
        ms = k * STEP
        img = Image.new("RGB", (W, H), BG)
        d = ImageDraw.Draw(img)
        d.text((left, 10), "跑马灯 + 音乐：金黄/翠绿双流星慢速流动（约 10 灯/秒）", font=FONT_S, fill=ACCENT)
        draw_strip(d, marquee_frame(ms), left, top)
        d.text((left, top + LED_H + 14), "t = %.2fs  /  图案 %.1f 灯/秒" % (ms / 1000.0, 1000.0 / STEP),
               font=FONT_XS, fill=DIM)
        frames.append(img)

    frames[0].save(DOCS / "preview.gif", save_all=True, append_images=frames[1:],
                   duration=int(1000 / fps), loop=0, optimize=True)
    print("写入", DOCS / "preview.gif", frames[0].size, "共", len(frames), "帧")


if __name__ == "__main__":
    make_png()
    make_gif()
