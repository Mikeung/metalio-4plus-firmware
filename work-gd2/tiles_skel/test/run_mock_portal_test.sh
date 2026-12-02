#!/bin/sh
# Chay mock test hai phia GĐ5-D: host test devcode (C thuan) +
# device gia Python vs server portal that (../../portal/app.py).
# Thoat 0 = PASS toan bo.
set -e
cd "$(dirname "$0")/.."
python3 test/mock_portal_device_test.py
