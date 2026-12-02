/*
 * pcf8563.h — RTC NXP PCF8563 @0x51 (board header: BOARD_RTC_I2C_ADDR).
 * Thanh ghi thoi gian 0x02..0x08, ma BCD; bit VL (0x02 bit 7) bao gio
 * khong con dang tin (mat nguon dao dong) — xem tai lieu NXP PCF8563.
 */
#ifndef PCF8563_H
#define PCF8563_H

#include <stdbool.h>
#include <time.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

/* Gan device len bus. */
esp_err_t pcf8563_init(i2c_master_bus_handle_t bus);

/* Doc gio hien tai sang struct tm (tm_year tinh tu 1900 nhu chuan C;
 * PCF8563 chi luu 2 so nam nen nam hieu luc la 2000..2099).
 * vl_invalid (neu khac NULL) = true khi bit VL dang set. */
esp_err_t pcf8563_get_time(struct tm *out, bool *vl_invalid);

/* Dat gio tu struct tm (dung cac truong tm_sec/min/hour/mday/wday/mon/year). */
esp_err_t pcf8563_set_time(const struct tm *in);

#endif /* PCF8563_H */
