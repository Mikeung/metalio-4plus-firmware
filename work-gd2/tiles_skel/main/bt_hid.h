// bt_hid.h — Nhận phím từ thiết bị HID qua BLE (remote lật trang, bàn
// phím Bluetooth, nút chụp ảnh điện thoại) — HID over GATT, vai trò
// client. btui.c lo kết nối/ghép đôi; module này chỉ:
//   1. sau khi mã hoá xong: tìm dịch vụ HID 0x1812, các đặc tính
//      Report 0x2A4D có NOTIFY, ghi CCCD = 1 để đăng ký nhận;
//   2. mỗi notification: đoán kiểu report theo độ dài (không đọc
//      Report Map — remote rẻ tiền chỉ có vài kiểu):
//        >= 8 byte  : report bàn phím [mod, 0, k1..k6]
//        1..4 byte  : report consumer (usage 8/16 bit đầu tiên)
//      chỉ bắt CẠNH NHẤN (phím mới xuất hiện), bỏ cạnh nhả;
//   3. dịch ra BT_KEY_NEXT / BT_KEY_PREV vào hàng đợi cho main.
// Mọi report đều được log dạng hex để chỉnh bảng phím khi gặp remote
// lạ (02/12 viết khi máy đang rời bàn — chưa thử với remote thật).
//
// Luồng: bt_hid_* (trừ bt_hid_take_key) chạy trong NimBLE host task.
#pragma once

#include <stdint.h>

#include "host/ble_gap.h"

#define BT_KEY_NONE 0
#define BT_KEY_NEXT 1
#define BT_KEY_PREV 2

/* Bắt đầu dò dịch vụ HID trên kết nối đã mã hoá. */
void bt_hid_start(uint16_t conn_handle);
/* Kết nối mất: xoá trạng thái. */
void bt_hid_reset(void);
/* GAP BLE_GAP_EVENT_NOTIFY_RX. */
void bt_hid_on_notify(const struct ble_gap_event *event);
/* Số report đã đăng ký được (0 = không phải thiết bị HID / chưa xong). */
int bt_hid_report_count(void);
/* Main task: lấy một phím đang chờ, BT_KEY_NONE nếu hết. */
int bt_hid_take_key(void);
