#!/bin/sh
# Host test GĐ3-B2: ttf_font + stb_truetype + text/fb tren host gcc.
# Thu muc Fonts gia lap: DejaVuSans.ttf that (co tieng Viet day du) +
# Hong.ttf (rac) + Rong.ttf (0 byte) + BoQua.txt (khong phai font).
set -e
cd "$(dirname "$0")"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
mkdir -p "$WORK/Fonts"
cp /usr/share/fonts/truetype/dejavu/DejaVuSans.ttf "$WORK/Fonts/"
printf 'day khong phai la font' > "$WORK/Fonts/Hong.ttf"
: > "$WORK/Fonts/Rong.ttf"
printf 'x' > "$WORK/Fonts/BoQua.txt"
gcc -std=c11 -Wall -Wextra -Werror -I shim_ttf -I ../tools/shim -I ../main \
    host_test_ttf.c ../main/ttf_font.c ../main/stb_impl.c \
    ../main/text.c ../main/fb.c -lm -o "$WORK/host_test_ttf"
"$WORK/host_test_ttf" "$WORK/Fonts"
