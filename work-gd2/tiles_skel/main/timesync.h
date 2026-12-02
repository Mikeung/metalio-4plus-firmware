// timesync.h — Dong bo gio mang (SNTP) -> RTC PCF8563 (GD5-A).
//
// Khi WiFi vua CONNECTED, main goi timesync_on_connected(): mot
// task nen chay SNTP (pool.ntp.org, du phong time.google.com), cho
// toi da ~10 giay moi server; thanh cong thi ghi gio UTC vao RTC
// PCF8563 (RTC chay UTC — xem periph) va log do lech truoc/sau, de
// dong ho may dung ca khi WiFi da tat. Moi phien WiFi chi dong bo
// mot lan; tat WiFi thi lan CONNECTED sau duoc dong bo lai.
#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Goi tu callback su kien WiFi cua main khi state -> CONNECTED. */
void timesync_on_connected(void);

/* Goi khi WiFi tat: cho phep phien sau dong bo lai. */
void timesync_on_disconnected(void);

bool timesync_in_progress(void);
bool timesync_done_this_session(void);

#ifdef __cplusplus
}
#endif
