// sleepui.h — Khung man hinh ngu (screensaver) dang provider (chot 6.15).
//
// Cac provider ho tro:
//   0 (SLEEP_MODE_COVER):  Bia sach dang doc (EPUB; thieu bia -> dong ho)
//   1 (SLEEP_MODE_CLOCK):  Widget dong ho lon + thu/ngay + % pin + sach
//   2 (SLEEP_MODE_IMAGES): Anh ngau nhien tu /sdcard/Screensavers (PNG/JPEG,
//                          ke ca JPEG progressive; thieu anh -> dong ho)
//
// Sau khi sleep_screen_render() ve xong vao fb, main goi display_epd
// (GC16 toan man); panel chi tat nguon sau khi refresh hoan tat.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fb.h"
#include "store.h"

typedef enum {
    SLEEP_MODE_COVER = STORE_SCREENSAVER_COVER,
    SLEEP_MODE_CLOCK = STORE_SCREENSAVER_CLOCK,
    SLEEP_MODE_IMAGES = STORE_SCREENSAVER_IMAGES,
    SLEEP_MODE_COUNT = STORE_SCREENSAVER_COUNT,
} sleep_mode_t;

typedef struct {
    bool is_gray_image;        // true neu da ve anh xam (bia / anh the)
    sleep_mode_t actual_mode;  // provider thuc te da ve (sau fallback)
} sleep_render_info_t;

// Nhan ngan gon cho Cài đặt va tile Màn hình ngủ.
const char *sleep_mode_name(uint8_t mode);

// Ve man hinh ngu vao `fb` theo `mode`. Neu provider duoc chon khong
// kha dung (vi du khong co bia / thu muc /Screensavers rong), tu dong
// roi ve dong ho. Dien `info_out` neu != NULL.
void sleep_screen_render(fb_t *fb, int tz_offset_h, uint8_t mode,
                         sleep_render_info_t *info_out);
