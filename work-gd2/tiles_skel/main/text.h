// text.h — Vẽ chữ UTF-8 (tiếng Việt đầy đủ dấu) lên fb_t.
//
// Dùng DỮ LIỆU font đúng định dạng epdiy (EpdFont/EpdGlyph/EpdUnicodeInterval
// trong epd_internals.h của component epdiy) và thuật toán bám theo font.c
// của epdiy:
//   - tra glyph theo khoảng unicode (như epd_get_glyph);
//   - bitmap glyph 4-bit/xám: x chẵn -> nibble thấp, x lẻ -> nibble cao;
//   - trộn màu theo LUT tuyến tính bg -> fg như draw_char của epdiy;
//   - glyph thiếu -> thay bằng '?'.
// Khác epdiy ở chỗ: renderer này vẽ trong không gian UI logic 684x1216 của
// fb_t, không phụ thuộc trạng thái board/rotation toàn cục của epdiy — vì vậy
// chạy được cả khi chưa có phần cứng (backend stub + xem trước trên host).
// Khi backend epd thật sẵn sàng, bộ font này vẫn dùng nguyên với font.c của
// epdiy (cùng định dạng dữ liệu, font->compressed = 0).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "epdiy.h"  // EpdFont & friends (host build: tools/shim/epdiy.h)
#include "fb.h"

// Giải mã 1 codepoint UTF-8 tại *p, tiến con trỏ qua ký tự vừa đọc.
// Trả 0 khi hết chuỗi.
uint32_t text_utf8_next(const char **p);

// Tra glyph; NULL nếu font không có codepoint này.
const EpdGlyph *text_get_glyph(const EpdFont *font, uint32_t code_point);

// True neu cp la dau ket hop Unicode (U+0300..U+036F va cac khoi bo sung)
// khong chiem do rong rieng khi thieu glyph. (Theo utf8IsCombiningMark - CrossPoint, MIT.)
static inline bool text_is_combining_mark(uint32_t cp) {
    return (cp >= 0x0300 && cp <= 0x036F) ||
           (cp >= 0x1DC0 && cp <= 0x1DFF) ||
           (cp >= 0x20D0 && cp <= 0x20FF) ||
           (cp >= 0xFE20 && cp <= 0xFE2F);
}

// Ghep to hop dau tieng Viet NFD -> NFC ngay tren buffer, khong cap phat.
// Port tu utf8ComposeNfcInPlace cua CrossPoint Reader (MIT), thu gon cho
// pham vi tieng Viet (nguyen am Latin + dau thanh + dau mu/moc/trang).
void text_utf8_compose_nfc_in_place(char *buf);

// Tổng advance_x của chuỗi (px). Glyph thiếu tính theo glyph '?'.
int text_width(const EpdFont *font, const char *str);

// Như text_width nhưng cộng `tracking` px vào advance của MỌI glyph
// (giãn chữ của trình đọc sách — READER-TYPO). tracking = 0 thì bằng
// text_width.
int text_width_tracked(const EpdFont *font, const char *str, int tracking);

// Vẽ chuỗi với `baseline_y` là đường nền (như epd_write_string của epdiy).
// fg/bg là mức xám 0..15. draw_bg=false: bỏ qua pixel glyph có độ phủ 0
// (giữ nguyên nền bên dưới) — đúng mặc định của epdiy khi không đặt
// EPD_DRAW_BACKGROUND.
void text_draw(fb_t *fb, const EpdFont *font, int x, int baseline_y, const char *str,
               uint8_t fg, uint8_t bg, int draw_bg);

// Như text_draw nhưng cộng `tracking` px vào advance của mọi glyph
// (đo và vẽ phải dùng cùng một tracking — xem text_width_tracked).
void text_draw_tracked(fb_t *fb, const EpdFont *font, int x, int baseline_y,
                       const char *str, uint8_t fg, uint8_t bg, int draw_bg,
                       int tracking);

// Như text_draw nhưng `top` là mép trên của dòng chữ (baseline = top + ascender).
void text_draw_top(fb_t *fb, const EpdFont *font, int x, int top, const char *str,
                   uint8_t fg, uint8_t bg, int draw_bg);

// Vẽ chuỗi canh giữa quanh cx, mép trên dòng chữ = top.
void text_draw_centered(fb_t *fb, const EpdFont *font, int cx, int top, const char *str,
                        uint8_t fg, uint8_t bg, int draw_bg);

// Vẽ chuỗi canh phải (mép phải = right), mép trên dòng chữ = top.
void text_draw_right(fb_t *fb, const EpdFont *font, int right, int top, const char *str,
                     uint8_t fg, uint8_t bg, int draw_bg);

// Sao chép `in` vào `out` (tối đa out_size byte, luôn kết thúc NUL), cắt
// bớt ở biên ký tự UTF-8 và thêm "…" nếu bề rộng vẽ vượt max_width px.
void text_truncate(const EpdFont *font, const char *in, char *out, size_t out_size,
                   int max_width);

// Ve chuoi tu dong xuong dong theo tu (dung text_width) trong be rong
// max_width px, toi da max_lines dong (0 = khong gioi han). Neu fb == NULL
// thi chi do chieu cao, khong ve. Dong cuoi neu van dai hon max_width thi
// cat bang "…". Tra ve toa do y ngay duoi dong cuoi (top + so_dong * step_y).
int text_draw_wrapped(fb_t *fb, const EpdFont *font, int x, int top,
                      int max_width, int step_y, int max_lines,
                      const char *str, uint8_t fg, uint8_t bg);

// Ve chuoi toi da 2 dong (ngat theo dau cach o dong 1, dong 2 cat "…"
// neu vuot max_width). Tra so dong da ve (1 hoac 2).
int text_draw_2lines(fb_t *fb, const EpdFont *font, int x, int top,
                     int max_width, const char *str, uint8_t fg, uint8_t bg);

// Vẽ nhãn canh giữa trong hộp (x,y,w,h), tự chọn cỡ cho vừa (Nae 30/11 —
// gốc lỗi "chữ đè nhau" ở menu đọc sách: mỗi trang tự vẽ nút bằng vi_bold_17
// cố định, nhãn dài tràn sang nút bên cạnh). Thứ tự thử: vi_bold_17 một dòng
// → vi_regular_14 một dòng → vi_regular_14 hai dòng (ngắt ở dấu cách) →
// cắt "…". Lề trong mỗi bên `pad` px (text_draw_in_box mac dinh pad = 12).
void text_draw_in_box_pad(fb_t *fb, int x, int y, int w, int h, int pad,
                          const char *label, uint8_t fg, uint8_t bg);
void text_draw_in_box(fb_t *fb, int x, int y, int w, int h, const char *label,
                      uint8_t fg, uint8_t bg);
