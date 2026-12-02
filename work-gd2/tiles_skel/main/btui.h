// btui.h — Trang Bluetooth (PAGE_BLUETOOTH, GĐ5-C, quyết định 6.14).
//
// ESP32-S31 chi co Bluetooth LE — dung NimBLE (host + controller
// co san trong ESP-IDF local: components/bt/host/nimble), vai tro
// CENTRAL: quet -> chon thiet bi -> ket noi -> ghep doi/bonding
// (SM: passkey nhap bang ban phim so, hoac xac nhan so NUMCMP).
// Thiet bi da bond duoc luu trong NimBLE store (NVS persist) +
// danh sach "mirror" ten/dia chi trong NVS "btui" de hien thi va
// Quen. Vong nay la KHUNG ghep doi + ket noi — chua co profile
// ung dung (HID/remote se di qua GATT client o vong sau; NimBLE
// trong IDF co san GATT client + HID service defs khi can).
//
// An toan luong: moi callback GAP chay trong NimBLE host task —
// chi ghi trang thai duoc bao ve bang mutex + dat co dirty; viec
// ve va mo ban phim do main loop lam (btui_poll/btui_take_dirty).
// Tu tat theo thang powerman: btui_poll tu tat BT khi idle vuot
// moc bt_off_min (main nap qua btui_set_auto_off_min). Passkey
// KHONG bao gio duoc log.
#pragma once

#include "esp_err.h"
#include <stdbool.h>

#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BTUI_ACT_NONE = 0,
    BTUI_ACT_BACK,
    BTUI_ACT_CHANGED,
    BTUI_ACT_OPEN_KB, /* da mo ban phim — main chuyen PAGE_KEYBOARD */
} btui_action_t;

/* Vao trang: nap danh sach da ghep (mirror NVS) + xoa ghi chu. */
void btui_enter(void);
void btui_render(fb_t *fb);
btui_action_t btui_handle_tap(int x, int y);

/* Main loop goi moi vong: tu tat khi het idle, het han passkey.
 * Tra true neu trang BT can ve lai (hoac dang o trang khac ma
 * trang thai BT doi — main tu quyet). */
bool btui_poll(void);
/* Co dirty tu NimBLE host task: main doc de ve lai trang BT. */
bool btui_take_dirty(void);
bool btui_is_on(void);
/* Bat/tat nhanh Bluetooth tu tile man hinh chinh. */
esp_err_t btui_set_enabled(bool enable);
/* Co yeu cau nhap passkey dang cho: main (khi dang o trang BT)
 * goi btui_open_passkey_keyboard() de mo ban phim so. */
bool btui_passkey_pending(void);
btui_action_t btui_open_passkey_keyboard(void);

/* Moc tu tat (phut) tu Cài đặt (store_settings.bt_off_min); 0 = khong tu tat. */
void btui_set_auto_off_min(int minutes);
/* Chuoi trang thai 1 dong cho tab Thiet bi. */
void btui_status_line(char *out, size_t sz);

#ifdef __cplusplus
}
#endif
