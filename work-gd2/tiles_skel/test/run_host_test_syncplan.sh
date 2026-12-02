#!/bin/sh
# Host test logic doi chieu dong bo thu muc (main/syncplan.c — thuan
# C, khong phu thuoc ESP-IDF): bien dich bang gcc host va chay bo ca.
set -e
cd "$(dirname "$0")"
gcc -std=c11 -Wall -Wextra -Werror -I../main \
    host_test_syncplan.c ../main/syncplan.c -o host_test_syncplan
./host_test_syncplan
