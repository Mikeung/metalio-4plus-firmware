#!/bin/sh
# Build + chạy bản xem trước trên host: xuất out/home.pgm và out/light.pgm
# kèm tự kiểm hit-map. Chạy từ thư mục gốc của project tiles_skel.
set -e
cd "$(dirname "$0")/.."
mkdir -p out
gcc -std=c11 -Wall -Wextra -O1 \
    -I tools/shim -I main \
    -o out/preview \
    main/fb.c main/text.c main/fonts.c main/ui.c tools/preview.c \
    -lm
./out/preview out
