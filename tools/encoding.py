#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""源码编码转换工具（Keil 5.14 用 ANSI/GBK 显示中文注释，GitHub 用 UTF-8）。

用法（在仓库根目录执行）：
  python tools/encoding.py gbk    # 转成 GBK（给老版 Keil 显示中文用）
  python tools/encoding.py utf8   # 转回 UTF-8（提交到 GitHub 前用）
"""
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SUBS = ("Core", "Drivers", "App")
EXTS = (".c", ".h", ".s")

def convert(mode: str) -> None:
    for sub in SUBS:
        for p in (ROOT / sub).glob("*"):
            if p.suffix.lower() not in EXTS:
                continue
            raw = p.read_bytes()
            if mode == "gbk":
                try:
                    text = raw.decode("utf-8")
                except UnicodeDecodeError:
                    continue                 # 已经是 GBK
                p.write_bytes(text.encode("gbk"))
            else:                            # utf8
                try:
                    text = raw.decode("gbk")
                except UnicodeDecodeError:
                    text = raw.decode("utf-8", errors="replace")
                p.write_bytes(text.encode("utf-8"))
            print("  %-40s -> %s" % (p.relative_to(ROOT), mode))

if __name__ == "__main__":
    mode = sys.argv[1].lower() if len(sys.argv) > 1 else "gbk"
    if mode not in ("gbk", "utf8"):
        print("用法: python tools/encoding.py [gbk|utf8]")
        sys.exit(1)
    print("转换源码编码为", mode)
    convert(mode)
    print("完成")
