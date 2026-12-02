/*
 * ft6336u.h — Driver cam ung FocalTech FT6336U cho Metalio E-Ink 4 Plus.
 *
 * Phan cung (metalio_4plus.h, da chot tren may that qua boot log stock):
 * I2C 0x38 tren bus I2C1 (SDA=GPIO0, SCL=GPIO1, 100 kHz), INT=GPIO5,
 * chip id ky vong 0x64, firmware ky vong 0x04. Stock chay che do
 * "irq+feed" (ngat + doc dinh ky) — driver nay cung cap ca hai duong:
 *   - ft6336u_wait_irq(): cho ngat INT (semaphore tu ISR), va
 *   - ft6336u_read_report(): doc diem cham bat ky luc nao (poll).
 * Giao dien tiles chi can cham diem (tap) — khong giai ma cu chi vuot;
 * truong gesture cua report chi de log doi chieu.
 *
 * LUU Y cuc tinh INT: datasheet FT6x36 ghi INT active-low (kich khi co
 * du lieu moi, doc I2C se xoa). Boot log stock ghi "level=1" — chua ro
 * la muc kich hoat hay che do chan. Driver cau hinh canh xuong theo
 * datasheet, nhung app test van poll du phong nen neu thuc te khac,
 * log muc chan tinh + du lieu poll se lo ra o vong flash dau.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

#define FT6336U_MAX_POINTS 2

/* Co su kien trong thanh ghi XH cua diem cham (bit 7:6). */
typedef enum {
    FT6336U_EVT_DOWN = 0,    /* vua cham xuong */
    FT6336U_EVT_UP = 1,      /* vua nha len */
    FT6336U_EVT_CONTACT = 2, /* dang giu tiep xuc */
    FT6336U_EVT_RESERVED = 3
} ft6336u_event_t;

typedef struct {
    uint16_t x; /* toa do tho 12-bit theo truc cua controller — chieu
                   anh xa sang panel 1216x684 chua verify, xem README */
    uint16_t y;
    uint8_t id; /* touch id (bit 7:4 cua YH) */
    ft6336u_event_t event;
} ft6336u_point_t;

typedef struct {
    uint8_t count; /* so diem cham trong TD_STATUS (kep toi da 2) */
    uint8_t gesture; /* GEST_ID (0x01) — 0x00 = khong co cu chi */
    ft6336u_point_t points[FT6336U_MAX_POINTS];
} ft6336u_report_t;

/* Su kien canh cham da tach trong task doc nen (khong mat khi UI ban). */
typedef enum {
    FT6336U_TOUCH_DOWN = 0,
    FT6336U_TOUCH_UP,
} ft6336u_touch_type_t;

typedef struct {
    ft6336u_touch_type_t type;
    uint16_t x;
    uint16_t y;
    uint8_t id;
    uint32_t time_ms;
} ft6336u_touch_event_t;

/*
 * Khoi tao: gan device I2C, kiem tra chip id/fw (lech thi canh bao
 * nhung van chay), dat G_MODE = trigger, cau hinh INT GPIO5 canh xuong,
 * va tao task doc nen + hang doi su kien cham.
 * Yeu cau app da goi gpio_install_isr_service() truoc.
 */
esp_err_t ft6336u_init(i2c_master_bus_handle_t bus);

/* Doc mot report day du (burst tu reg 0x01, 12 byte). */
esp_err_t ft6336u_read_report(ft6336u_report_t *out);

/* Kiem tra diem 0 trong report co dang cham that (DOWN/CONTACT, bo UP/RSVD). */
bool ft6336u_point_active(const ft6336u_report_t *rep);

/* Lay su kien DOWN/UP tiep theo tu hang doi cua task doc nen. */
bool ft6336u_pop_event(ft6336u_touch_event_t *out, TickType_t timeout);

/* Xoa sach su kien cham ton dong (dung sau khi doi trang de tranh cham nham). */
void ft6336u_flush_events(void);
/* Chi xoa su kien co time_ms <= cutoff_ms (giu cham moi sau khi chuyen trang). */
void ft6336u_flush_events_before(uint32_t cutoff_ms);

/* Doc trang thai cham truc tiep moi nhat (cho xac nhan phim mat truoc >= 12 ms). */
void ft6336u_current_point(bool *active, uint16_t *x, uint16_t *y);

/*
 * Cho ngat INT toi da timeout; true neu co ngat ke tu lan cho truoc.
 * Poll du phong: het timeout van nen goi ft6336u_read_report().
 */
bool ft6336u_wait_irq(TickType_t timeout);

/* Muc logic hien tai cua chan INT (de log doi chieu cuc tinh). */
int ft6336u_int_level(void);

/*
 * Tam dung task doc cam ung va tat ngat GPIO5 truoc khi vao ngu sau,
 * tranh giao dich I2C 12 byte voi FT6336U @0x38 bi cat ngang luc
 * esp_deep_sleep_start() (gay ket SDA=GPIO0 thap).
 */
void ft6336u_suspend_for_sleep(void);

/* Khoi phuc ngat GPIO5 va cho task doc cam ung chay lai khi huy ngu sau. */
void ft6336u_resume_from_sleep(void);

const char *ft6336u_event_name(ft6336u_event_t evt);

#ifdef __cplusplus
}
#endif
