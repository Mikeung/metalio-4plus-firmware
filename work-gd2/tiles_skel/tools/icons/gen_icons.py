#!/usr/bin/env python3
"""Sinh main/icons_gen.c + main/icons_gen.h từ SVG Phosphor (MIT) trong
tools/icons/phosphor/ (02/12: mem chê icon tự vẽ bằng nét xấu).

Ảnh lưu là độ phủ 4 bit (0 = trong suốt, 15 = đặc), đóng gói như font
epdiy: x chẵn = nibble thấp, x lẻ = nibble cao. ui.c tự trộn màu nền.

Chạy lại khi đổi icon/cỡ (cần cairosvg + Pillow, chỉ dùng trên máy dev):
  python3 tools/icons/gen_icons.py
Tên file SVG: phB_* = Phosphor Bold (nguồn assets/bold/*-bold.svg),
phF_* = Phosphor Fill (assets/fill/*-fill.svg), @phosphor-icons/core 2.1.1.
"""
import io
import os

import cairosvg
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = os.path.join(HERE, "..", "..", "main")

# (tên C, file svg, cỡ px)
ICONS = [
    ("ICON_DOCK_HOME", "phB_house.svg", 48),
    ("ICON_DOCK_HOME_ON", "phF_house.svg", 48),
    ("ICON_DOCK_TRANSFER", "phB_arrows.svg", 48),
    ("ICON_DOCK_TRANSFER_ON", "phF_arrows.svg", 48),
    ("ICON_DOCK_DEVICE", "phB_tablet.svg", 48),
    ("ICON_DOCK_DEVICE_ON", "phF_tablet.svg", 48),
    ("ICON_DOCK_SETTINGS", "phB_sliders.svg", 48),
    ("ICON_DOCK_SETTINGS_ON", "phF_sliders.svg", 48),
    ("ICON_BOOK_BIG", "phB_book.svg", 72),
]


def render(svg, size):
    png = cairosvg.svg2png(bytestring=open(svg, "rb").read(),
                           output_width=size, output_height=size)
    a = Image.open(io.BytesIO(png)).convert("RGBA").getchannel("A")
    return [[a.getpixel((x, y)) >> 4 for x in range(size)]
            for y in range(size)]


def main():
    c = ['// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.',
         '// Icon Phosphor (MIT, (c) 2023 Phosphor Icons) — '
         'tools/icons/phosphor/LICENSE.',
         '#include "icons_gen.h"', '']
    h = ['// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.',
         '#pragma once', '#include <stdint.h>', '',
         'typedef struct {', '    uint16_t w, h;',
         '    const uint8_t *data;  // 4 bit/điểm, x chẵn = nibble thấp',
         '} ui_icon_t;', '']
    for name, f, size in ICONS:
        px = render(os.path.join(HERE, "phosphor", f), size)
        bw = (size + 1) // 2
        raw = []
        for row in px:
            for x in range(0, size, 2):
                lo = row[x]
                hi = row[x + 1] if x + 1 < size else 0
                raw.append(lo | (hi << 4))
        arr = name.lower() + "_data"
        c.append(f"static const uint8_t {arr}[{bw * size}] = {{")
        for i in range(0, len(raw), 16):
            c.append("    " + ", ".join(f"0x{b:02x}" for b in raw[i:i + 16])
                     + ",")
        c.append("};")
        c.append(f"const ui_icon_t {name} = {{{size}, {size}, {arr}}};")
        c.append("")
        h.append(f"extern const ui_icon_t {name};")
    open(os.path.join(MAIN, "icons_gen.c"), "w").write("\n".join(c) + "\n")
    open(os.path.join(MAIN, "icons_gen.h"), "w").write("\n".join(h) + "\n")
    print(f"{len(ICONS)} icon -> main/icons_gen.[ch]")


if __name__ == "__main__":
    main()
