#!/bin/sh
# Nae 30/11: build + chay xem_ui (ve trang chinh tung tab, do nhan tran), doi PGM -> PNG.
set -e
cd "$(dirname "$0")/.."
mkdir -p out
gcc -std=gnu11 -Wall -O1 -I tools/shim -I main -o out/xem_ui \
    main/fb.c main/text.c main/fonts.c main/ui.c main/icons_gen.c tools/xem_ui.c -lm
./out/xem_ui out
for f in out/home-tab*.pgm out/theme*.pgm; do python3 -c "
import sys,zlib,struct
d=open(sys.argv[1],'rb').read(); h=d.split(b'\n',3); w,hh=map(int,h[1].split()); px=h[3]
raw=b''.join(b'\0'+px[y*w:(y+1)*w] for y in range(hh))
c=lambda t,b:struct.pack('>I',len(b))+t+b+struct.pack('>I',zlib.crc32(t+b))
open(sys.argv[1][:-4]+'.png','wb').write(b'\x89PNG\r\n\x1a\n'+c(b'IHDR',struct.pack('>IIBBBBB',w,hh,8,0,0,0,0))+c(b'IDAT',zlib.compress(raw))+c(b'IEND',b''))
" "$f"; done
