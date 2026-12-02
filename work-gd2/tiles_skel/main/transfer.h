// transfer.h — Trang Truyền file (tile Truyền file, quyết định
// 6.3): hai phương thức chép sách:
//   1) "Chép sách qua cáp USB" (USB Mass Storage): TỪ GĐ4-B DÙNG
//      THẬT managed component espressif/esp_tinyusb 3.0.1 (PM đã
//      duyệt thêm managed component). Luồng do main điều phối qua
//      module usb_msc: chạm mục này -> main lưu vị trí đọc, đóng
//      sách, library_unmount(), usb_msc_start(); trang con hiện
//      trạng thái phiên (đang chờ host / đã kết nối). Kết thúc khi
//      host eject an toàn, rút cáp, hoặc người dùng chạm Back /
//      nhấn nút bất kỳ trên máy -> main gọi usb_msc_stop(), mount
//      lại thẻ, quét lại thư viện + Fonts. Bắt đầu thất bại ->
//      trang con hiện lý do lỗi (transfer_usb_set_error).
//      LƯU Ý: enumerate trên cổng USB của board chưa kiểm chứng
//      trên máy thật ở vòng GĐ4-B (chỉ build + log) — xem báo cáo.
//   2) "Truyền qua WiFi" (GĐ5-B): máy chủ web trên máy (webfile.c,
//      esp_http_server cong 8080) — người dùng bật/tắt tay ở trang
//      con PAGE_TRANSFER_WIFI; trình duyệt trong LAN mở
//      http://<IP>:8080 để tải sách lên / xoá sách. Tự dừng khi
//      WiFi mất (thang idle WiFi GĐ4 dẫn tới sự kiện OFF, main gọi
//      webfile_stop).
//   3) "Nhận sách qua Portal" (GĐ5-D, quyết định 6.17 — tài khoản
//      theo mã máy): mở trang PAGE_PORTAL của portal_client (hiển
//      thị mã máy XXXX-XXXX, tự đăng ký và kéo sách khi có WiFi).
//   4) "Kết nối với điện thoại" (quyết định 6.18 + 6.19): trang
//      con PAGE_TRANSFER_PHONE của phonelink — máy phát SoftAP
//      riêng, điện thoại bắt vào mở trang webfile (quản lý file +
//      đồng bộ thư mục) tại http://192.168.4.1:8080.
#pragma once

#include "fb.h"

typedef enum {
    TR_ACT_NONE = 0,
    TR_ACT_BACK,      // về trang chính
    TR_ACT_OPEN_USB,  // chọn USB: main thử bắt đầu phiên MSC
    TR_ACT_OPEN_PORTAL, // mở trang Portal (portal_client — GĐ5-D)
    TR_ACT_OPEN_WIFI, // mở trang con Truyền qua WiFi (GĐ5-B)
    TR_ACT_OPEN_PHONE, // mở trang con Kết nối với điện thoại (6.18)
    TR_ACT_OPEN_CLOUD, // mở trang Đồng bộ Cloud OneDrive (GĐ5-E)
    TR_ACT_SUB_BACK,  // từ trang con về trang Truyền file
    TR_ACT_USB_END,   // từ trang USB: kết thúc phiên (hoặc quay về
                      // trang Truyền file nếu phiên không chạy)
    TR_ACT_WIFI_TOGGLE, // từ trang WiFi: bật/tắt máy chủ webfile
    TR_ACT_PHONE_TOGGLE, // từ trang Điện thoại: bật/tắt phiên AP
} transfer_action_t;

// Trang danh sách phương thức.
void transfer_render(fb_t *fb);
transfer_action_t transfer_handle_tap(int x, int y);

// Trang con USB: trạng thái phiên MSC (đang nối / lỗi khi bắt đầu).
// Main đặt chuỗi lỗi trước khi chuyển trang khi usb_msc_start()
// thất bại; NULL/rỗng = không có lỗi.
void transfer_usb_set_error(const char *msg);
void transfer_render_usb(fb_t *fb);
transfer_action_t transfer_usb_handle_tap(int x, int y);

// Trang con Truyền qua WiFi (GĐ5-B): trạng thái máy chủ webfile,
// địa chỉ http://<IP>:8080 khi đang chạy, nút Bật/Tắt máy chủ.
void transfer_render_wifi(fb_t *fb);
transfer_action_t transfer_wifi_handle_tap(int x, int y);

// Trang con Kết nối với điện thoại (6.18): trạng thái phiên
// phonelink; khi đang bật hiện SSID + mật khẩu + địa chỉ trang +
// số điện thoại đang nối; nút Bật/Tắt kết nối. Quay về (←) chỉ
// rời trang, phiên vẫn chạy — tắt hẳn bằng nút Tắt kết nối.
void transfer_render_phone(fb_t *fb);
transfer_action_t transfer_phone_handle_tap(int x, int y);

// Ghi chú tối đa 2 dòng hiện dưới nút Bật/Tắt trên trang Điện
// thoại khi phiên đang bật (main đặt khi bắt đầu phiên có điều
// kiện đặc biệt — vd đã đóng sách đang đọc để giải phóng bộ nhớ
// trước khi phát AP, lane SoftAP-crash 28/11). line1 NULL/rỗng
// = xoá ghi chú.
void transfer_phone_set_note(const char *line1, const char *line2);
