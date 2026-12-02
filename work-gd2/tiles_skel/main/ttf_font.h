// ttf_font.h — Font TTF/OTF tự do từ thư mục Fonts trên thẻ SD (GĐ3-B2).
//
// Quyết định đã chốt (KE-HOACH-DU-AN.md 6.6): nạp font = chép file vào
// thư mục Fonts là dùng được; cỡ chữ theo số 1..14 kiểu Kindle (Mike 02/12; trước là 3 nấc).
//
// Cách cắm vào text engine hiện có: module này dùng stb_truetype
// (public domain — xem THIRD_PARTY_NOTICES.md) rasterize TOÀN BỘ tập
// ký tự của engine (ASCII + Latin-1 + phụ trợ tiếng Việt + U+1EA0–
// U+1EF9 + dấu câu) thành ĐÚNG cấu trúc EpdFont/EpdGlyph của epdiy mà
// text.c đang dùng — 3 bản dựng cho 3 nấc cỡ (chiều cao pixel cố định
// 33/40/50). Nhờ vậy reader/text.c không phân biệt font nội tại hay
// TTF: chỉ đổi con trỏ EpdFont đang dùng.
//
// Kiểm chứng font (mỗi file, lúc quét): stbtt_InitFont phải qua, các
// glyph tiếng Việt nền tảng 'ă' (U+0103), 'ế' (U+1EBF), 'ộ' (U+1ED9),
// 'ữ' (U+1EEF) và '?' phải có glyph VÀ rasterize ra nét thật (tổng độ
// phủ > ngưỡng) — font CFF/OTF mà stb không rasterize được, font hỏng,
// file quá lớn đều bị bỏ qua kèm log lý do. Font hợp lệ đầu tiên (theo
// thứ tự tên) là ứng viên mặc định khi người dùng chưa chọn font nào.
#pragma once

#include <stdbool.h>

#include "epdiy.h"  // EpdFont
#include "esp_err.h"

#define TTF_FONT_LEVELS 14
// Trần số TÊN file font quét được trong thư mục Fonts (GĐ4 nâng từ
// 16): chỉ lưu tên (không nạp file lúc quét), sắp xếp ABC không phân
// biệt hoa thường TRƯỚC, kiểm chứng hợp lệ LƯỜI (xem ttf_font_scan).
#define TTF_MAX_FONTS 64
#define TTF_NAME_MAX 64
// Trần kích thước file font: PSRAM 16 MB phải chừa cho luồng sách
// (tới 12 MB) + framebuffer; font lớn hơn bị từ chối kèm log.
#define TTF_MAX_FILE_BYTES (4 * 1024 * 1024)

// Quét lại thư mục fonts (đường dẫn đầy đủ, vd "/sdcard/Fonts"):
// CHỈ liệt kê tên file .ttf/.otf (tối đa TTF_MAX_FONTS), sắp xếp ABC
// không phân biệt hoa thường — KHÔNG nạp/kiểm chứng file ở bước này
// và KHÔNG đổi font đang dùng. Kiểm chứng hợp lệ là LƯỜI: mỗi tên có
// trạng thái chưa biết/hợp lệ/loại; việc kiểm chứng (nạp file + dò
// glyph tiếng Việt) chỉ chạy khi cần: ttf_font_first_valid() kiểm
// chứng theo thứ tự ABC tới font hợp lệ đầu tiên thì dừng (đường
// boot), ttf_font_count()/ttf_font_name() kiểm chứng nốt toàn bộ
// (đường mở trang chọn Font). Trả số TÊN file quét được (0 nếu thư
// mục không có/không mở được — đã log lý do).
int ttf_font_scan(const char *fonts_dir);
int ttf_font_count(void);             // số font HỢP LỆ (kiểm chứng toàn bộ nếu cần)
const char *ttf_font_name(int idx);   // tên font HỢP LỆ thứ idx, NULL nếu ngoài khoảng
// Tên font hợp lệ đầu tiên theo ABC trong TOÀN BỘ danh sách đã sắp
// xếp (ứng viên mặc định), NULL nếu không có.
const char *ttf_font_first_valid(void);

// Chọn font đọc: name = basename trong thư mục fonts (nạp file + dựng
// thử 1 cỡ để kiểm; các cỡ khác dựng LƯỜI khi cần, giữ tối đa 2 cỡ). name == NULL -> bỏ chọn, về font nội tại.
// Lỗi (không nạp/dựng được) -> giữ nguyên lựa chọn cũ, trả mã lỗi.
esp_err_t ttf_font_select(const char *fonts_dir, const char *name);
bool ttf_font_active(void);
const char *ttf_font_active_name(void);  // NULL khi đang dùng font nội tại
// EpdFont cho cỡ 0..TTF_FONT_LEVELS-1 (dựng lười lần đầu, mất vài trăm
// ms). NULL khi không có TTF đang chọn hoặc dựng lỗi (caller tự fallback
// font nội tại). Con trỏ trả về còn hợp lệ tới lần gọi với cỡ thứ 3
// khác (bộ nhớ chỉ giữ 2 cỡ) — reader chỉ dùng cỡ hiện tại nên đủ.
// Chiều cao pixel của cỡ: ttf_font_level_px().
const EpdFont *ttf_font_for_level(int level);
int ttf_font_level_px(int level);
// Độ đậm nét 0..TTF_WEIGHT_MAX (Mike 02/12: chữ TTF trông nhạt). 0 = nét
// gốc; 1 = làm đen viền nét; 2–3 = thêm nới nét ngang theo cỡ chữ. Đổi
// mức thì bỏ các cỡ đã dựng (dựng lại lười) — caller tự phân trang lại.
#define TTF_WEIGHT_MAX 3
void ttf_font_set_weight(int weight);
int ttf_font_weight(void);
