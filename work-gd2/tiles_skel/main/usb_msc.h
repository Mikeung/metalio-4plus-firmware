// usb_msc.h — USB Mass Storage cho trang Truyền file (GĐ4-B).
//
// Đường đã chọn (ít xâm lấn nhất với library hiện tại):
//   1. main lưu vị trí đọc, đóng sách (epub_close + reader_close),
//      rồi library_unmount() — IDF tự free card + deinit host.
//   2. Module này tự init lại thẻ SDMMC độc lập (cùng cấu hình
//      1-bit như library), cài esp_tinyusb MSC driver + storage
//      (medium = card, mount point ban đầu = USB) + TinyUSB driver.
//      Máy tính thấy thẻ như ổ đĩa và chép sách trực tiếp.
//   3. Kết thúc phiên khi: host eject an toàn (stack tự chuyển
//      storage về APP và bắn sự kiện — xem usb_msc_take_ejected),
//      host rút cáp (TINYUSB_EVENT_DETACHED), hoặc người dùng nhấn
//      nút bất kỳ trên máy / chạm Back (main gọi usb_msc_stop()).
//   4. usb_msc_stop(): gỡ TinyUSB driver -> xoá storage -> gỡ MSC
//      driver -> deinit host + free card; sau đó main mount lại
//      thẻ qua library và quét lại thư viện + Fonts.
//
// do_not_format = true tuyệt đối: thẻ của người dùng không bao giờ
// bị format bởi stack này. Mọi lỗi đều log lý do cụ thể.
//
// Định tuyến cổng USB (kiikoread-s31 + dữ kiện phần cứng):
// GPIO36 là công tắc đường USB của board — HIGH = cổng USB-C nối
// USB-Serial-JTAG (thường), LOW = cổng nhả cho UTMI/OTG HS PHY.
// Phiên MSC kéo GPIO36 xuống LOW trước khi TinyUSB khởi động và
// trả HIGH ngay khi TinyUSB gỡ xong; ngoài phiên MSC không nơi nào
// khác được đụng vào chân này. Trong lúc GPIO36=LOW, tắt ESP_LOG*
// (ESP_LOG_NONE) để console phụ USB_SERIAL_JTAG không nghẽn FIFO TX.
//
// Phiên tự thoát sau USB_MSC_NO_HOST_TIMEOUT_MS (20 s) nếu chưa có
// host enumerate, hoặc sau USB_MSC_IDLE_TIMEOUT_MS (3 phút) nếu đã
// enumerate nhưng không có lệnh READ/WRITE nào, hoặc khi host eject /
// rút cáp / user chạm Back / nhấn nút bất kỳ.
#pragma once

#include <stdbool.h>

#include "esp_err.h"

#define USB_MSC_NO_HOST_TIMEOUT_MS 20000
#define USB_MSC_IDLE_TIMEOUT_MS (3 * 60 * 1000)
// Host enumerate xong ma qua 30 s chua READ sector nao: coi nhu host
// khong nhan dia, thoat phien (aux=1 trong vet IDLE_TMO).
#define USB_MSC_NO_MEDIA_TIMEOUT_MS 30000

// Init GPIO36 (công tắc đường USB) ở đầu boot: INPUT_OUTPUT + pull-up,
// mức HIGH — cổng ở đường Serial-JTAG. Main gọi một lần duy nhất trong
// app_main, trước mọi thứ có thể bắt đầu phiên MSC.
esp_err_t usb_msc_route_init(void);

// Bắt đầu phiên MSC. Điều kiện tiên quyết: thẻ đã unmount khỏi
// library. Lỗi ở bất kỳ bước nào -> rollback sạch (trả GPIO36 HIGH,
// không để lại driver/card treo) và trả mã lỗi.
esp_err_t usb_msc_start(void);

// Kết thúc phiên MSC (tud_disconnect -> chờ/retry delete_storage ->
// uninstall TinyUSB -> uninstall MSC -> trả GPIO36 HIGH -> free card).
// Chưa bắt đầu -> ESP_OK.
esp_err_t usb_msc_stop(void);

// Dump vet chan doan MSC (RTC RAM) ra log. usb_msc_stop() va
// usb_msc_route_init() (khi phien truoc chua dump) da tu goi;
// lenh serial 'D' (shot task) goi truc tiep tren ket noi dang mo.
void usb_msc_diag_dump(void);

// Ghi toan bo vet chan doan ra file /sdcard/msc-diag.txt (ghi de
// moi phien, dong dau la uptime/epoch/phien). Main goi ngay sau khi
// mount lai the thanh cong trong end_usb_session().
esp_err_t usb_msc_diag_save_to_file(void);

// Luc boot (sau khi SD mount): neu /sdcard/msc-diag.txt ton tai thi in
// noi dung ra log roi doi ten thanh /sdcard/msc-diag.txt.old.
void usb_msc_diag_dump_saved_file(void);

// Vong lap main goi dinh ky: sau khi phien ket thuc va cong serial quay
// lai, tu in lai bang MSC DIAG ra log moi 2 s trong 30 s.
void usb_msc_diag_poll_post_dump(void);

bool usb_msc_active(void);
// Host đã cắm và enumerate xong (TINYUSB_EVENT_ATTACHED / tud_mounted).
bool usb_msc_host_attached(void);
// Các cờ sự kiện consume-once cho vòng lặp chính của main:
bool usb_msc_take_ejected(void);         // host eject (START STOP UNIT)
bool usb_msc_take_detached(void);        // mất kết nối USB (rút cáp/tắt)
bool usb_msc_take_error(void);           // MOUNT_FAILED / FORMAT_* từ stack
bool usb_msc_take_no_host_timeout(void); // quá 20 s chưa có host enumerate
bool usb_msc_take_idle_timeout(void);    // đã enumerate nhưng rỗi READ/WRITE >= 3 phút
