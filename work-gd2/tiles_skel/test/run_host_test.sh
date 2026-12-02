#!/bin/sh
# Host test GĐ3-B1: sinh EPUB mau + fixtures, bien dich cac module
# thuan C (xml_lite/xhtml_text/png_gray) bang gcc host, chay kiem.
set -e
cd "$(dirname "$0")"
python3 gen_sample_epub.py
gcc -std=c11 -Wall -Wextra -Werror -I../main \
    host_test.c ../main/xml_lite.c ../main/xhtml_text.c \
    ../main/png_gray.c -lz -o host_test
./host_test fixtures
