#!/usr/bin/env python3
"""Sinh file mau + gia tri partial-MD5 ky vong (Python/hashlib) theo
dung dac ta KOReader util.partialMD5:
  mau 1024 byte tai offset 1024 << (2i), i = -1..10 (i=-1 -> 0: LuaJIT bit.lshift(1024,-2) tran 32 bit).
Chay boi run_host_test_md5.sh, ghi vao thu muc dich: expected.txt.
"""
import hashlib
import os
import sys


def partial_md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for i in range(-1, 11):
            off = 0 if i == -1 else 1024 << (2 * i)
            f.seek(off)
            data = f.read(1024)
            if data:
                h.update(data)
    return h.hexdigest()


def pattern(n, seed=7):
    # Mau gia ngau nhien xac dinh (LCG) de hai lan sinh giong nhau.
    out = bytearray(n)
    x = seed
    for i in range(n):
        x = (1103515245 * x + 12345) & 0x7FFFFFFF
        out[i] = (x >> 8) & 0xFF
    return bytes(out)


def main():
    dst = sys.argv[1]
    os.makedirs(dst, exist_ok=True)
    cases = {
        "tiny100.bin": pattern(100),          # moi mau deu vuot EOF
        "small300.bin": pattern(300),         # chi mau @256 (44 byte)
        "mid200k.bin": pattern(200_000),      # mau toi @65536
        "big5m.bin": pattern(5_000_000),      # mau toi @4194304 (mot phan)
        "exact1024.bin": pattern(1024),       # mau @256 day 768 byte
    }
    lines = []
    for name, data in cases.items():
        p = os.path.join(dst, name)
        with open(p, "wb") as f:
            f.write(data)
        lines.append(f"{name} {partial_md5(p)}")
    with open(os.path.join(dst, "expected.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
    print("da sinh", len(lines), "vector vao", dst)


if __name__ == "__main__":
    main()
