// fb.h — Framebuffer 4-bit grayscale trong không gian UI logic (dọc 684x1216).
//
// Cách đóng gói pixel KHỚP HỆT epdiy (epd_draw_pixel trong epdiy.c):
//   - stride mỗi dòng = width/2 byte, 2 pixel/byte;
//   - pixel x chẵn -> nibble THẤP của byte, x lẻ -> nibble CAO;
//   - mức xám 0..15 (0 = đen, 15 = trắng; epdiy truyền dạng color = gray << 4).
// Nhờ khớp định dạng, buffer này sau này chép thẳng sang framebuffer của
// epd_hl (native 1216x684) kèm phép xoay là dùng được với backend epd thật.
//
// Lớp này không phụ thuộc ESP-IDF — biên dịch được cả trên host (tools/preview).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define FB_W 684   // chiều ngang UI logic (đã xoay 90° từ native 1216)
#define FB_H 1216  // chiều dọc UI logic

#define FB_GRAY_BLACK 0
#define FB_GRAY_WHITE 15

typedef struct {
    uint8_t *data;  // FB_W * FB_H / 2 byte
    int w;
    int h;
} fb_t;

// Gắn buffer có sẵn (do caller cấp phát) vào fb_t.
void fb_init(fb_t *fb, uint8_t *buffer);
uint32_t fb_buffer_size(const fb_t *fb);

void fb_clear(fb_t *fb, uint8_t gray);
void fb_set_pixel(fb_t *fb, int x, int y, uint8_t gray);
uint8_t fb_get_pixel(const fb_t *fb, int x, int y);

void fb_fill_rect(fb_t *fb, int x, int y, int w, int h, uint8_t gray);
void fb_draw_rect(fb_t *fb, int x, int y, int w, int h, int thickness, uint8_t gray);
void fb_hline(fb_t *fb, int x, int y, int w, uint8_t gray);
void fb_vline(fb_t *fb, int x, int y, int h, uint8_t gray);
// Đoạn thẳng Bresenham, nét dày `thickness` px.
void fb_draw_line(fb_t *fb, int x0, int y0, int x1, int y1, int thickness, uint8_t gray);
// Khung bo góc bán kính r (Nae 30/11).
void fb_fill_round_rect(fb_t *fb, int x, int y, int w, int h, int r, uint8_t gray);
void fb_draw_round_rect(fb_t *fb, int x, int y, int w, int h, int r, int t, uint8_t gray);
void fb_fill_circle(fb_t *fb, int cx, int cy, int r, uint8_t gray);
void fb_draw_circle(fb_t *fb, int cx, int cy, int r, int thickness, uint8_t gray);
// Cung tròn: góc đo bằng độ, 0° = hướng phải, tăng theo chiều kim đồng hồ
// (trục y hướng xuống như màn hình). Vẽ bằng các chấm dày `thickness` px.
void fb_draw_arc(fb_t *fb, int cx, int cy, int r, int a0_deg, int a1_deg, int thickness, uint8_t gray);
