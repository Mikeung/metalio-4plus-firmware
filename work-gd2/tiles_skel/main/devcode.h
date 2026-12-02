// devcode.h — Định danh công khai của máy dạng "XXXX-XXXX" (8 ký tự
// Crockford base32: 0-9 A-Z bỏ I L O U).
//
// Sinh ngẫu nhiên lần đầu bằng esp_random() + lưu NVS (store.c),
// không đổi trừ khi người dùng "Gỡ liên kết" trên trang Portal.
// Dùng cho màn Portal, trang Thông tin máy / Về máy và SSID SoftAP
// của phonelink ("Metalio-XXXX").
#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Kích thước buffer cho mã máy: "XXXX-XXXX" + NUL. */
#define DEVCODE_STR_LEN 10

/* Mã máy hiện tại dạng "XXXX-XXXX" (trỏ tới chuỗi trong RAM của
 * portal_client, tự nạp từ NVS nếu chưa init). Không free(). */
const char *device_code(void);

#ifdef __cplusplus
}
#endif
