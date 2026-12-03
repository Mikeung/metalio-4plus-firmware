#!/usr/bin/env python3
"""Sinh main/icons_gen.c + main/icons_gen.h từ SVG của các bộ icon giấy
phép mở trong tools/icons/<bộ>/ (mỗi thư mục giữ LICENSE gốc).

02/12: mem chê icon tự vẽ bằng nét xấu -> Phosphor.
03/12: Mike muốn mỗi kiểu giao diện đi kèm một bộ icon đặc trưng -> mỗi
bộ là một BỘ Ô (slot) cùng tên; ui.c chọn bộ theo kiểu đang dùng.

Ảnh lưu là độ phủ 4 bit (0 = trong suốt, 15 = đặc), đóng gói như font
epdiy: x chẵn = nibble thấp, x lẻ = nibble cao. ui.c tự trộn màu nền và
thu nhỏ (lọc hộp) về cỡ cần vẽ — nên chỉ dựng một cỡ gốc ICON_PX (bộ
điểm ảnh dựng cỡ riêng, xem packs.py px).

Ngoài ra giữ ICON_BOOK_BIG (72 px, ô bìa trống).

Chạy lại khi đổi icon (cần cairosvg + Pillow, chỉ dùng trên máy dev):
  python3 tools/icons/gen_icons.py
"""
import io
import os

import cairosvg
from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
MAIN = os.path.join(HERE, "..", "..", "main")
ICON_PX = 96

# Icon cố định cũ: (tên C, thư mục, file svg, cỡ px)
FIXED = [
    ("ICON_BOOK_BIG", "phosphor", "phB_book.svg", 72),
]

# Thứ tự ô — PHẢI khớp enum icon_slot_t trong ui.c.
SLOTS = ["home", "transfer", "device", "settings", "library", "wifi",
         "light", "bookmark", "toc", "book", "battery", "clock"]

# Bộ icon: tên -> (thư mục, ghi công, {ô: (svg thường, svg đặc|None)}).
# File svg nằm trong tools/icons/<thư mục>/. Thiếu ô nào thì ô đó trỏ
# về bộ "phosphor".
PACKS = {}
try:
    from packs import PACKS  # tools/icons/packs.py — danh sách bộ
except ImportError:
    pass


def render(path, size):
    png = cairosvg.svg2png(bytestring=open(path, "rb").read(),
                           output_width=size, output_height=size)
    a = Image.open(io.BytesIO(png)).convert("RGBA").getchannel("A")
    return [[a.getpixel((x, y)) >> 4 for x in range(size)]
            for y in range(size)]


def emit(c, name, px, size):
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


def main():
    import sys
    sys.path.insert(0, HERE)
    from packs import PACKS, PACK_PX
    c = ['// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.',
         '// Giấy phép từng bộ: tools/icons/<bộ>/LICENSE, '
         'THIRD_PARTY_NOTICES.',
         '#include "icons_gen.h"', '#include <stddef.h>', '']
    h = ['// SINH TỰ ĐỘNG bởi tools/icons/gen_icons.py — đừng sửa tay.',
         '#pragma once', '#include <stdint.h>', '',
         'typedef struct {', '    uint16_t w, h;',
         '    const uint8_t *data;  // 4 bit/điểm, x chẵn = nibble thấp',
         '} ui_icon_t;', '',
         f'#define ICON_SLOT_COUNT {len(SLOTS)}',
         f'#define ICON_PACK_COUNT {len(PACKS)}', '']
    n = 0
    for name, d, f, size in FIXED:
        emit(c, name, render(os.path.join(HERE, d, f), size), size)
        h.append(f"extern const ui_icon_t {name};")
        n += 1
    h.append("")
    # Bộ ô: ICONPACK[bộ][ô][0 thường | 1 đặc]; NULL = không có.
    made = {}
    rows = []
    for pi, (pname, (pdir, _credit, slots)) in enumerate(PACKS.items()):
        h.append(f"#define ICON_PACK_{pname.upper()} {pi}")
        row = []
        for s in SLOTS:
            pair = slots.get(s) or PACKS["phosphor"][2].get(s, (None, None))
            src_dir = pdir if s in slots else PACKS["phosphor"][0]
            ent = []
            for v, f in enumerate(pair):
                if not f:
                    ent.append("NULL")
                    continue
                key = (src_dir, f)
                if key not in made:
                    cname = f"IC_{len(made)}"
                    px = PACK_PX.get(src_dir, ICON_PX)
                    emit(c, cname, render(os.path.join(HERE, src_dir, f),
                                          px), px)
                    made[key] = cname
                    n += 1
                ent.append("&" + made[key])
            row.append("{" + ", ".join(ent) + "}")
        rows.append(f"    /* {pname} */ {{" + ", ".join(row) + "},")
    c.append("const ui_icon_t *const ICONPACK[ICON_PACK_COUNT]"
             "[ICON_SLOT_COUNT][2] = {")
    c.extend(rows)
    c.append("};")
    h.append("")
    h.append("extern const ui_icon_t *const ICONPACK[ICON_PACK_COUNT]"
             "[ICON_SLOT_COUNT][2];")
    open(os.path.join(MAIN, "icons_gen.c"), "w").write("\n".join(c) + "\n")
    open(os.path.join(MAIN, "icons_gen.h"), "w").write("\n".join(h) + "\n")
    print(f"{n} icon, {len(PACKS)} bộ -> main/icons_gen.[ch]")


if __name__ == "__main__":
    main()
