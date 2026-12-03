// img_gray.h — Helper giai ma PNG/JPEG (ke ca JPEG progressive SOF2)
// ra anh xam 8-bit va khu nhieu Floyd-Steinberg 4-bit (16 muc xam)
// trong PSRAM. Tach ra tu epub.c de dung chung cho bia sach va
// man hinh ngu (screensaver).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_err.h"
#include "fb.h"
#include "ui.h"

// Doc `len` byte tu `f` vao bo dem PSRAM `dst` qua bo dem stack nho
// (1 KB) de driver SDMMC khong cap phat bounce buffer DMA lon trong
// RAM noi.
bool img_fread_psram(FILE *f, void *dst, size_t len);

// Giai nen 1 luong deflate/zlib bang tinfl ROM (buffer giai nen nam
// trong PSRAM). `out` phai chua dung `out_len` byte ket qua.
esp_err_t img_inflate_tinfl(const uint8_t *in, size_t in_len,
                            uint8_t *out, size_t out_len, bool zlib);

// Giai ma JPEG (baseline qua TJpgDec ROM; progressive SOF2 qua
// prog_jpeg) ra anh xam 8-bit trong PSRAM (`heap_caps_free` de giai
// phong). Tu dong ha mau quanh `target_w x target_h` va kep tran pixel.
esp_err_t img_decode_jpeg_gray(const uint8_t *data, size_t len,
                               uint32_t target_w, uint32_t target_h,
                               bool prefer_ge, uint8_t **gray_out,
                               uint32_t *w_out, uint32_t *h_out);

// Giai ma PNG (png_gray + tinfl ROM) ra anh xam 8-bit trong PSRAM
// (`heap_caps_free` de giai phong).
esp_err_t img_decode_png_gray(const uint8_t *data, size_t len,
                              uint8_t **gray_out, uint32_t *w_out,
                              uint32_t *h_out);

// Giai ma BMP khong nen (1/4/8 bit bang mau, 24/32 bit) ra anh xam 8-bit
// trong PSRAM (`heap_caps_free` de giai phong).
esp_err_t img_decode_bmp_gray(const uint8_t *data, size_t len,
                              uint8_t **gray_out, uint32_t *w_out,
                              uint32_t *h_out);

// Tinh vung cat can giua trong anh (w x h) khop ti le khung (bw x bh).
void img_crop_fill_region(uint32_t w, uint32_t h, int bw, int bh,
                          uint32_t *sx0, uint32_t *sy0,
                          uint32_t *sw, uint32_t *sh);

// Lay mau (trung binh vung khi thu, song tuyen tinh 8.8 khi phong) +
// khu nhieu Floyd-Steinberg 4-bit (16 muc xam) ra `fb` va/hoac
// `out_4bpp` (x chan = nibble thap, x le = nibble cao).
void img_render_gray_fs4(const uint8_t *src, uint32_t w, uint32_t h,
                         uint32_t sx0, uint32_t sy0,
                         uint32_t sw, uint32_t sh,
                         int ow, int oh,
                         fb_t *fb, int ox, int oy,
                         uint8_t *out_4bpp);

// Ve anh xam 8-bit giu nguyen ti le vua khung `box`, can giua.
// allow_upscale: true = phong/thu cho cham canh khung (man hinh ngu);
//                false = chi thu nho neu lon hon khung.
// draw_border:   true = ve vien xam quanh anh.
void img_render_gray_fit(fb_t *fb, const uint8_t *gray, uint32_t w,
                         uint32_t h, ui_rect_t box, bool allow_upscale,
                         bool draw_border);
