#!/bin/sh
# Font thêm cho các kiểu màn chính mới (03/12/2026): có chân DejaVu Serif
# (Nhật báo), đơn cách IBM Plex Mono (Terminal — DejaVu Sans Mono thiếu 46
# chữ Việt như ả, ấ, ể; Plex OFL 1.1 đủ), số lớn DejaVu Sans Bold (Đồng hồ).
# Cùng fontconvert của epdiy như ba font gốc (README-fonts.md); file gốc +
# LICENSE ở src/. Chạy trên máy dev:
#   PY=<python có freetype-py> sh main/fonts/gen_more.sh
set -e
cd "$(dirname "$0")"
PY=${PY:-python3}
FC=../../components/epdiy/scripts/fontconvert.py
CS=$(cat src/charset.txt)
gen() { # tên cỡ ttf [chuỗi]
    $PY $FC "$1" "$2" "src/$3" --string "${4:-$CS}" > "$1.h"
    echo "$1.h"
}
gen vi_serif_bold_21 21 DejaVuSerif-Bold.ttf
gen vi_serif_14 14 DejaVuSerif.ttf
gen vi_mono_14 14 IBMPlexMono-Regular.woff
gen vi_mono_bold_17 17 IBMPlexMono-Bold.woff
gen vi_digits_80 80 DejaVuSans-Bold.ttf " 0123456789:"
# tên báo của kiểu Nhật báo: chỉ đúng các chữ của "Nhật Báo Sách"
gen vi_mast_34 34 DejaVuSerif-Bold.ttf "Nhật Báo Sách"
