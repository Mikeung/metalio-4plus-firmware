#!/usr/bin/env python3
"""Tải SVG + LICENSE của các bộ trong packs.py từ jsDelivr về
tools/icons/<bộ>/ (chỉ chạy trên máy dev, một lần khi thêm bộ/ô).
In ra ô nào thiếu để sửa tên trong packs.py."""
import os
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from packs import SPEC  # noqa: E402


def get(url):
    try:
        with urllib.request.urlopen(url, timeout=20) as r:
            return r.read()
    except Exception:
        return None


def main():
    only = set(sys.argv[1:])
    for name, sp in SPEC.items():
        if only and name not in only:
            continue
        d = os.path.join(HERE, name)
        os.makedirs(d, exist_ok=True)
        lic = get(sp["license"])
        if lic:
            open(os.path.join(d, "LICENSE"), "wb").write(lic)
        miss = [] if lic else ["LICENSE"]
        for slot, n in sp["names"].items():
            for key, suffix in (("off", ""), ("on", "-on")):
                if not sp.get(key):
                    continue
                b = get(sp[key].format(n=n))
                if b and b.lstrip().startswith(b"<"):
                    open(os.path.join(d, slot + suffix + ".svg"),
                         "wb").write(b)
                elif key == "off":
                    miss.append(slot)
        print(f"{name}: thiếu {miss}" if miss else f"{name}: đủ")


if __name__ == "__main__":
    main()
