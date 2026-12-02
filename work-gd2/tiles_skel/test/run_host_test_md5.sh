#!/bin/sh
# Host test GD5-A: docmd5 (partial-MD5 KOReader) — bien dich docmd5.c
# that cua firmware voi shim esp_rom_md5 tren host gcc, doi chieu
# Python/hashlib + vector RFC 1321.
set -e
cd "$(dirname "$0")"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
python3 gen_partial_md5_vectors.py "$WORK"
gcc -std=c11 -Wall -Wextra -Werror -Ishim_md5 -I../main \
    host_test_md5.c ../main/docmd5.c -o "$WORK/host_test_md5"
"$WORK/host_test_md5" "$WORK"
