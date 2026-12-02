/*
 * tca9555_keys.h — Doc nut bam qua expander TCA9555 cho Metalio 4 Plus.
 *
 * Phan cung (metalio_4plus.h + probe 1/2 da xac nhan tren may that):
 *   - TCA9555 @0x20 tren bus I2C1, chan INT cua expander = GPIO2
 *     (open-drain, active-low: keo xuong khi bat ky input nao doi).
 *   - Nut tren port 1: VOL+ = P10 (bit 0), VOL- = P11 (bit 1),
 *     POWER = P17 (bit 7). Phim BOOT noi thang GPIO61.
 *
 * CUC TINH NUT CHUA CO DU KIEN CHOT: driver mac dinh active-low
 * (nhan = muc 0, gia dinh mach pull-up ngoai nhu thiet ke pho bien va
 * nhu phim BOOT cua ESP32). Gia dinh nay nam o mot hang so duy nhat
 * (TCA_KEYS_ACTIVE_LOW) de sua mot cho neu log vong flash dau cho
 * thay nguoc lai. De phuc vu viec chot do, task quet:
 *   - dump toan bo 8 thanh ghi expander luc khoi dong,
 *   - log trang thai THO (InputPort0/1 dang hex) moi khi co thay doi,
 *   - log rieng muc tho cua tung bit nut kem nhan "pressed?" theo
 *     gia dinh hien tai.
 *
 * Duong di du lieu: INT (GPIO2) la duong nhanh, poll dinh ky 10 ms la
 * duong dam bao; ca hai di qua mot vong quet duy nhat -> khang rung
 * 10 ms -> button_classifier_push_raw().
 *
 * RANH GIOI AN TOAN: driver CHI cau hinh 3 bit nut cua Config1 thanh
 * input (doc-sua-ghi). Khong dung vao Output/Config cua port 0 (noi
 * panel_power dieu khien PWRUP/VCOM_CTRL/WAKEUP) va khong dung cac
 * bit con lai cua port 1 (P13 "pulse" co the la output cua stock).
 */
#pragma once

#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Khoi tao device I2C, dump trang thai, cau hinh input cho 3 nut,
 * gan ngat GPIO2 va tao task quet. Yeu cau:
 *   - button_classifier_init() da chay (queue raw san sang);
 *   - app da goi gpio_install_isr_service().
 */
esp_err_t tca9555_keys_init(i2c_master_bus_handle_t bus);

/* Trang thai tho gan nhat: bit 0..7 = InputPort0, bit 8..15 =
 * InputPort1. 0xFFFF neu chua doc duoc lan nao. */
uint16_t tca9555_keys_last_raw(void);

/*
 * Doc NGAY ca hai InputPort cua expander (ghi ra port0/port1, con
 * tro nao khong can thi truyen NULL). Doc input port la thao tac
 * xoa dieu kien INT cua TCA9555 (INT chi nha khi input tro lai
 * khop trang thai da doc), nen ham nay dung de don sach trang
 * thai INT treo truoc khi ngu sau dung GPIO2 (INT) lam ext1 wake
 * source — xem powerman. An toan goi tu ngu canh task bat ky
 * (driver I2C master tu tuan tu hoa giao dich); task quet van chay
 * song song va doc trung la vo hai.
 */
esp_err_t tca9555_keys_read_inputs(uint8_t *port0, uint8_t *port1);

/*
 * Tam dung task quet va tat ngat GPIO2 truoc khi vao ngu sau, tranh
 * task quet chen giao dich I2C khi doi Config expander hoac dung luc
 * esp_deep_sleep_start() cat nguon ngoai vi (gay ket SDA=GPIO0 thap).
 */
void tca9555_keys_suspend_for_sleep(void);

/* Khoi phuc ngat GPIO2 va cho task quet chay lai khi huy ngu sau. */
void tca9555_keys_resume_from_sleep(void);

#ifdef __cplusplus
}
#endif
