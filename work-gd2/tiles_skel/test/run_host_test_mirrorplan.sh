#!/bin/sh
# Host test planner mirror (main/mirrorplan.c — thuần C, không phụ
# thuộc ESP-IDF): biên dịch bằng gcc host và chạy bộ ca.
set -e
cd "$(dirname "$0")"
gcc -std=c11 -Wall -Wextra -Werror -I../main \
    host_test_mirrorplan.c ../main/mirrorplan.c -o host_test_mirrorplan
./host_test_mirrorplan
