#!/bin/sh
# Host test làn FONT (đợt 30/11): pipeline font qua code thật —
# extractor XHTML -> giải mã UTF-8 -> glyph EpdFont dựng từ font
# Bookerly THẬT của thẻ (fonts-mike ở gốc repo) -> render fb.
# Kèm kiểm liệt kê 9 font thật và glyph font nội tại vi_*.
set -e
cd "$(dirname "$0")"
# Temp dat canh script (khong dung /tmp: tmpfs 512 MB de day tran).
WORK=$(mktemp -d "$PWD/.font-test.XXXXXX")
trap 'rm -rf "$WORK"' EXIT
export TMPDIR="$WORK"
mkdir -p "$WORK/Fonts"
cp ../../../fonts-mike/*.ttf "$WORK/Fonts/"
gcc -std=c11 -Wall -Wextra -Werror -I shim_ttf -I ../tools/shim -I ../main \
    host_test_font.c ../main/ttf_font.c ../main/stb_impl.c \
    ../main/text.c ../main/fb.c ../main/xhtml_text.c ../main/xml_lite.c \
    ../main/fonts.c -lm -o "$WORK/host_test_font"
"$WORK/host_test_font" "$WORK/Fonts"
