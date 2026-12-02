// readcfg.h — Các trang cấu hình đọc (GĐ3-B2 + READER-TYPO), mở từ
// panel đọc / Cài đặt:
//   - PAGE_FONT: chọn font đọc (mặc định máy / từng TTF hợp lệ trong
//     /sdcard/Fonts). Chạm 1 dòng = chọn; main thực thi việc đổi font
//     (ttf_font_select + reader_on_font_changed + lưu prefs).
//   - PAGE_TOUCHMAP: bản đồ vùng chạm của màn hình đọc — 2 preset
//     (Kindle / Neo Reader) + tự gán từng vùng bằng cách chạm vào
//     vùng trên sơ đồ để quay vòng hành động. Thay đổi áp dụng ngay
//     qua reader_zone_set/apply_preset; main lưu prefs sau mỗi thay
//     đổi (hàm xử lý chạm trả RC_TM_CHANGED).
// Cả hai trang chỉ làm UI + hit-test; bền hoá do main/store giữ.
#pragma once

#include "fb.h"

/* --- Trang font ------------------------------------------------------ */
void readcfg_font_enter(void);
void readcfg_render_font(fb_t *fb);

typedef enum {
    RC_FONT_NONE = 0,
    RC_FONT_BACK,
    RC_FONT_SELECT,       // lua chon o readcfg_font_selected()
    RC_FONT_PAGE_CHANGED  // doi trang danh sach — ve lai
} readcfg_font_action_t;

readcfg_font_action_t readcfg_font_handle_tap(int x, int y);
// -1 = "Mặc định máy"; >= 0 = chỉ số trong ttf_font (ttf_font_name()).
int readcfg_font_selected(void);

/* --- Trang vung cham --------------------------------------------------- */
void readcfg_render_touchmap(fb_t *fb);

typedef enum {
    RC_TM_NONE = 0,
    RC_TM_BACK,
    RC_TM_CHANGED  // preset/vùng vừa đổi — main lưu prefs + vẽ lại
} readcfg_tm_action_t;

readcfg_tm_action_t readcfg_touchmap_handle_tap(int x, int y);

/* --- Trang Trình bày (READER-TYPO) --------------------------------------
 * Lề hai bên / lề trên / lề dưới / giãn dòng / giãn chữ + hàng khôi
 * phục mặc định. Chạm 1 hàng = quay vòng sang nấc kế của thông số đó;
 * thay đổi áp dụng NGAY qua reader_apply_layout (phân trang lại giữ
 * offset đang đọc) — trang này chỉ làm UI + hit-test, main bền hoá
 * prefs khi nhận RC_LAYOUT_CHANGED (kèm lưu lại vị trí vì tổng số
 * trang thay đổi). */
void readcfg_render_layout(fb_t *fb);

typedef enum {
    RC_LAYOUT_NONE = 0,
    RC_LAYOUT_BACK,
    RC_LAYOUT_CHANGED,    // một thông số trình bày vừa đổi — main lưu prefs + vị trí
    RC_LAYOUT_FR_CHANGED  // khoảng làm mới toàn phần vừa đổi — main lưu settings
} readcfg_layout_action_t;

readcfg_layout_action_t readcfg_layout_handle_tap(int x, int y);
