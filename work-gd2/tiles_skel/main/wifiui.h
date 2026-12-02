// wifiui.h — Trang WiFi (PAGE_WIFI, GĐ5-A radio thật; GĐ5-C cấu
// hình ngay trên máy theo quyết định 6.14).
//
// Nội dung trang:
//   - trạng thái radio (tắt/đang nối/đã nối + SSID + IP + RSSI) và
//     mốc tự tắt theo thang idle;
//   - nút Bật/Tắt (bật = thử các mạng đã lưu theo ưu tiên);
//   - MẠNG ĐÃ LƯU (NVS qua wifi_manager, tối đa 8): chạm một mạng =
//     nối ngay; nút Quên ở từng mạng;
//   - nút Quét -> danh sách AP: chạm SSID — mạng mở thì nối luôn,
//     mạng có mật khẩu (chưa lưu) thì mở BÀN PHÍM CHẠM (chế độ mật
//     khẩu) -> nối thử -> thành công mới LƯU vào danh sách; thất bại
//     thì báo lý do trên trang và giữ mật khẩu để sửa lại.
// wifi.txt trên thẻ vẫn được đọc mỗi lần vào trang nhưng chỉ là
// đường PHỤ dev (mạng file thử sau mạng đã lưu) — trang ghi rõ.
#pragma once

#include "fb.h"
#include "wifi_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Vao trang: nap lai mang phu wifi.txt. */
void wifiui_enter(void);

void wifiui_render(fb_t *fb);

typedef enum {
    WIFIUI_ACT_NONE = 0,
    WIFIUI_ACT_BACK,       /* ve trang chinh */
    WIFIUI_ACT_CHANGED,    /* trang thai doi — ve lai trang */
    WIFIUI_ACT_OPEN_KB,    /* da mo ban phim — main chuyen PAGE_KEYBOARD */
} wifiui_action_t;

wifiui_action_t wifiui_handle_tap(int x, int y);

/* Main goi khi trang thai WiFi doi (cung luc xu ly co dirty): de
 * trang ghi nhan ket qua cua phien noi mang moi dang cho (luu thanh
 * cong / bao loi sai mat khau). */
void wifiui_on_wifi_event(wifi_mgr_state_t state,
                          wifi_mgr_off_reason_t reason);

#ifdef __cplusplus
}
#endif
