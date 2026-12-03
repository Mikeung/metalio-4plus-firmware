// fonts.h — Các font tiếng Việt nhúng trong firmware.
//
// Sinh bằng scripts/fontconvert.py CỦA EPDIY từ DejaVu Sans / DejaVu Sans Bold
// (giấy phép DejaVu: tự do, xem fonts/README-fonts.md), tập ký tự rút gọn:
// ASCII + Latin-1 + Ăă Đđ Ĩĩ Ũũ Ơơ Ưư + khối Latin Extended Additional cho tiếng
// Việt (U+1EA0–U+1EF9) + vài dấu câu/mũi tên. Dữ liệu đúng định dạng EpdFont
// của epdiy (compressed = 0) nên dùng được cả với renderer trong text.c lẫn
// font.c của epdiy sau này.
//
// Lưu ý cỡ: fontconvert đặt 150 DPI nên "size 21" cho chiều cao thực ~51 px
// advance_y / 41 px ascender. Ba cỡ đang dùng:
//   vi_bold_21    — tiêu đề trang, nhãn tile lớn (Đọc tiếp)
//   vi_bold_17    — nhãn tile, nhãn thanh trượt
//   vi_regular_14 — chữ phụ, giá trị, ghi chú
#pragma once

#include "epdiy.h"

extern const EpdFont vi_bold_21;
extern const EpdFont vi_bold_17;
extern const EpdFont vi_regular_14;
// 03/12 — cho các kiểu màn chính (main/fonts/gen_more.sh):
extern const EpdFont vi_serif_bold_21;  // Nhật báo: tít
extern const EpdFont vi_serif_14;       // Nhật báo: chữ thân
extern const EpdFont vi_mono_14;        // Terminal (IBM Plex Mono)
extern const EpdFont vi_mono_bold_17;
extern const EpdFont vi_digits_80;      // Đồng hồ: chỉ " 0123456789:"
extern const EpdFont vi_mast_34;        // Nhật báo: chỉ chữ của "Nhật Báo Sách"
