/*
 * frontlight.h — Den truoc Metalio E-Ink 4 Plus: PWM LEDC 20 kHz,
 * kenh cool = GPIO6, warm = GPIO7 (boot log stock GD0).
 *
 * Mo hinh dieu khien theo 2 thanh truot kieu Kindle da chot trong ke hoach
 * du an: (do sang 0..100, do vang 0..100). Duty suy ra:
 *   cool = sang * (100 - vang) / 100
 *   warm = sang * vang / 100
 * vang = 0 -> lanh hoan toan, 50 -> trung tinh, 100 -> am hoan toan;
 * tong sang ti le voi thanh "do sang".
 */
#ifndef FRONTLIGHT_H
#define FRONTLIGHT_H

#include <stdint.h>
#include "esp_err.h"

/* Duty lon nhat theo do phan giai LEDC dang cau hinh trong frontlight.c
 * (10 bit -> 1023). 20 kHz @ 10 bit la diem cao nhat bo chia LEDC cua
 * esp32s31 chap nhan — xem ghi chu dau frontlight.c. Noi khac (log, UI)
 * can in/gioi han theo duty max thi lay macro nay, dung hardcode. */
#define FRONTLIGHT_DUTY_MAX  ((1u << 10) - 1)

/* Khoi tao timer + 2 kenh LEDC, den o trang thai tat. */
esp_err_t frontlight_init(void);

/* Dat den theo 2 thanh truot (0..100, gia tri vuot dai bi kep lai). */
esp_err_t frontlight_set(uint8_t brightness_pct, uint8_t warmth_pct);

/* Tat han den (duty ca 2 kenh = 0), giu nguyen do vang da dat. */
esp_err_t frontlight_off(void);

/* Doc lai trang thai hien tai: 2 gia tri thanh truot + duty cua tung kenh
 * (0..FRONTLIGHT_DUTY_MAX). Duty tra ve la setpoint da ap dung o lan
 * set/off gan nhat (driver tu cache), KHONG doc nguoc thanh ghi LEDC:
 * ledc_get_duty tren esp32s31 doc duty_r — duty DANG PHAT cua phan cung,
 * chi cap nhat khi timer tran sau ledc_update_duty, nen doc ngay sau set
 * se tre 1 chu ky ap dung o kenh vua update. Con tro nao khong can thi
 * truyen NULL. */
void frontlight_get_state(uint8_t *brightness_pct, uint8_t *warmth_pct,
                          uint32_t *cool_duty, uint32_t *warm_duty);

#endif /* FRONTLIGHT_H */
