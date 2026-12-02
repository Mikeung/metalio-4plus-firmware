// prog_jpeg.h — Giai ma JPEG progressive (SOF2) ra anh xam 8-bit trong PSRAM.
//
// Thuat toan giai ma progressive Huffman (nhieu luot scan DC/AC +
// successive approximation + IDCT tach bien) duoc port sang C thuan
// tu FreeInk SDK (MIT License, libs/assets/ProgressiveJpeg/src/ProgressiveJpeg.cpp).
// Duong du phong DC-only khi anh qua lon vuot ngan sach PSRAM lay y
// tu FreeInkBook (MIT License, src/render/ImageRenderer.cpp).
// Copyright (c) 2026 FreeInk — toan van MIT trong THIRD_PARTY_NOTICES.md.
//
// Moi bo dem lon (he so DCT, strip IDCT, bang Huffman, anh dau ra)
// deu cap phat trong PSRAM — khong chiem RAM noi.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Kiem tra nhanh luong JPEG co phai SOF2 (progressive) hay khong.
bool prog_jpeg_is_sof2(const uint8_t *data, size_t len);

// Giai ma JPEG progressive trong bo nho `data[0..len)` ra anh xam 8-bit
// `gray_out` (cap phat PSRAM, caller giai phong bang heap_caps_free).
// Tu dong ha mau ve kich thuoc hop ly quanh `target_w x target_h`
// (prefer_ge=true: thu nho nhung giu >= target neu duoc; false: thu <= target).
// Neu bang he so DCT full vuot ngan sach PSRAM, tu dong ha xuong
// giai ma luot DC dau tien (ti le 1/8) de van co anh bia khong OOM.
esp_err_t prog_jpeg_decode_gray(const uint8_t *data, size_t len,
                                uint32_t target_w, uint32_t target_h,
                                bool prefer_ge, uint8_t **gray_out,
                                uint32_t *w_out, uint32_t *h_out);
