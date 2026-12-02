/*
 * bq27220.h — Gauge pin TI BQ27220 @0x55 (board header: BOARD_GAUGE_I2C_ADDR).
 * Doc bang Standard Commands cua BQ27220 (tai lieu TI SLUUBD5):
 * moi gia tri 16-bit little-endian, doc truc tiep tu dia chi lenh.
 */
#ifndef BQ27220_H
#define BQ27220_H

#include <stdint.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

typedef struct {
    uint16_t voltage_mv;     /* Voltage() 0x08 — mV */
    int16_t  current_ma;     /* Current() 0x0C — mA (duong = dang sac) */
    uint16_t rsoc_pct;       /* RelativeStateOfCharge() 0x2C — % */
    uint16_t remaining_mah;  /* RemainingCapacity() 0x10 — mAh */
    float    temp_c;         /* Temperature() 0x06 — 0.1 K -> do C */
} bq27220_reading_t;

/* Gan device len bus (BQ27220 khong can lenh cau hinh de doc co ban). */
esp_err_t bq27220_init(i2c_master_bus_handle_t bus);

/* Doc rieng BatteryStatus() 0x0A (u16 tho, TI SLUUBD5): bit 0 = DSG
 * (pin dang xa — gauge tu danh gia theo nguong dong cua no). Cac bit
 * con lai caller tu dien giai; driver chi tra byte tho + DSG. */
esp_err_t bq27220_read_battery_status(uint16_t *out);

/* Doc tron mot luot cac gia tri chinh; loi o bat ky lenh nao thi tra loi. */
esp_err_t bq27220_read_all(bq27220_reading_t *out);

/* Nap dung luong pin that (1871 mAh) vao gauge neu con mac dinh 3000; chay nen. */
void bq27220_load_capacity_async(void);

#endif /* BQ27220_H */
