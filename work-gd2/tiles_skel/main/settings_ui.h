// settings_ui.h — Trang Cài đặt thật (GĐ4) + trang Thông tin máy.
//
// Danh sách mục chỉnh bằng chạm (chạm 1 hàng = quay vòng giá trị qua
// các nấc cố định) hoặc nút VOL (ngắn = di chuyển khung chọn, giữ =
// lật trang danh sách như Thư viện). Mọi thay đổi áp dụng NGAY và
// bền hoá qua callback của main (main sở hữu store_settings_t, áp
// vào powerman/reader/wifi_manager rồi store_save_settings).
//
// Mục: tắt màn hình / khoá / ngủ sâu / WiFi tự tắt / BT tự tắt (nấc
// phút 0=Tắt,1,2,3,5,10,15,30), full refresh (0=Tắt,5,10,15,20,30
// lượt), múi giờ (UTC-12..+14), Font chữ ->, Vùng chạm ->, Thông
// tin máy -> (trang con PAGE_ABOUT).
#pragma once

#include "fb.h"
#include "store.h"
#include "ui.h"

// Gắn struct settings đang sống (do main sở hữu) + callback áp dụng
// sau mỗi thay đổi. Gọi 1 lần lúc boot.
void settings_bind(store_settings_t *live,
                   void (*on_changed)(const char *what));

void settings_enter(void);
void settings_render(fb_t *fb);

typedef enum {
    SET_ACT_NONE = 0,
    SET_ACT_BACK,        // về trang chính
    SET_ACT_CHANGED,     // giá trị/highlight/trang đổi — vẽ lại
    SET_ACT_OPEN_FONT,   // mở trang Font (main đặt return = SETTINGS)
    SET_ACT_OPEN_TOUCHMAP,
    SET_ACT_OPEN_LAYOUT,  // mở trang Trình bày đọc (READER-TYPO)
    SET_ACT_OPEN_BUTTONS,  // mở trang Nút bấm (GĐ4-B, mục 6.13)
    SET_ACT_OPEN_ABOUT,
    SET_ACT_OPEN_TTS,      // mở trang Đọc to (TTS)
} settings_action_t;

settings_action_t settings_handle_tap(int x, int y);
// VOL ngắn: di chuyển khung chọn. VOL giữ: lật trang danh sách.
settings_action_t settings_move_highlight(int dir);
settings_action_t settings_turn_page(int dir);

// Trang Thông tin máy (phiên bản, pin, thẻ, heap).
void settings_render_about(fb_t *fb);

ui_rect_t settings_about_ota_rect(void);

typedef enum {
    SET_ABOUT_NONE = 0,
    SET_ABOUT_BACK,     // về Cài đặt
    SET_ABOUT_OPEN_OTA, // mở trang Cập nhật firmware (GĐ5-B, otaupd.c)
} settings_about_action_t;

settings_about_action_t settings_about_handle_tap(int x, int y);

// Trang Ngày giờ & múi giờ (PAGE_DATETIME).
void settings_render_datetime(fb_t *fb);

typedef enum {
    SET_DT_NONE = 0,
    SET_DT_BACK,
    SET_DT_CHANGED,
    SET_DT_SYNC_NOW,
} settings_dt_action_t;

settings_dt_action_t settings_datetime_handle_tap(int x, int y);
