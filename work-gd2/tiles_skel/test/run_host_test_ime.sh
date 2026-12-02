#!/bin/sh
# Host test engine go tieng Viet (main/vi_ime.c — thuan C, khong
# phu thuoc ESP-IDF): bien dich bang gcc host va chay bo vector.
set -e
cd "$(dirname "$0")"
gcc -std=c11 -Wall -Wextra -Werror -I../main \
    host_test_ime.c ../main/vi_ime.c -o host_test_ime
./host_test_ime
