// periph.h — Wrapper ngoai vi pin + dong ho cho GĐ4: BQ27220 (gauge)
// + PCF8563 (RTC), port nguyen van driver da chung minh tren may that
// o GĐ1 lan C (work-gd1/periph_test: bq27220.c/pcf8563.c/i2c_helpers.h).
//
// RTC PCF8563 chay UTC (chot o GĐ1); gio HIEN THI = UTC + offset mui
// gio trong Cai dat (mac dinh +7). Moi loi I2C deu duoc log va tra ma
// loi — caller tu quyet dinh fallback (thanh trang thai hien "--:--",
// man hinh ngu bo qua dong ho), firmware khong sap vi ngoai vi nay.
#pragma once

#include <stdbool.h>
#include <time.h>

#include "driver/i2c_master.h"
#include "esp_err.h"

// Gan ca 2 device len bus dung chung. Loi tung device duoc log rieng;
// tra ESP_OK neu ca hai san sang, nguoc lai tra loi cua device loi
// dau tien (cac ham doc cua device con lai van dung duoc).
esp_err_t periph_init(i2c_master_bus_handle_t bus);
bool periph_gauge_ok(void);
bool periph_rtc_ok(void);

// Doc gauge (co cache 10 s de tranh spam I2C khi ve lai trang thai):
// pct = RSOC 0..100, mv = dien ap pin. ESP_OK neu co so lieu moi/cache.
esp_err_t periph_battery(int *pct_out, int *mv_out);

// Dong pin (mA, duong = dang sac) tu cache gauge — dau hieu nguon
// ngoai cho powerman (cam USB/sac thi khong am ro).
esp_err_t periph_current_ma(int *ma_out);

// Anh chup trang thai IC sac CX25601N (doc thuan, KHONG ghi bat ky
// thanh ghi sac nao — cau hinh sac la cua stock/phan cung):
//   - reg 0x1E (status): bit 4..3 = GIAI DOAN SAC (0 = khong sac;
//     != 0 la bang chung dang sac that su, dpReader dung lam dau
//     hieu sac chinh), bit 2..0 = LOAI nguon VBUS (0 = khong phan
//     loai duoc, 7 = may dang xuat OTG, 1..6 = cac loai dau vao).
//     CANH BAO (bang chung may that 28/11 + tai lieu dpReader
//     BOARDS.md "do not infer input from VBUS type"): truong LOAI
//     VBUS khong phai chi thi hien dien nguon tren bo nay — may
//     cam USB doc ra 0 trong khi pin 100% khong xa (gauge 0 mA);
//     phan loai nguon di cung duong DPDM dang tat. Chi duoc tin
//     khi no bao 1..6 (duong tinh), khong bao gio ket luan "mat
//     nguon" tu gia tri 0.
//   - reg 0x16: bit 5 (0x20) = sac dang duoc phep (charge enable).
//   - reg 0x18: bit 6 (0x40) = HIZ/OTG (set = duong vao bi cat).
//     Cap 0x16/0x18 xac dinh trang thai "disabled" nhu dpReader:
//     disabled thi giai doan sac phai bi xoa ngay, khong tin.
// Moi thanh ghi doc doc lap: co nao doc duoc thi dien co ok_* tuong
// ung; tra ESP_OK neu doc duoc 0x1E, nguoc lai tra loi I2C.
typedef struct {
    bool status_ok;    // doc duoc reg 0x1E
    uint8_t raw_status;  // byte tho 0x1E
    int vbus_src;      // bit 2..0 (0..7) — LOAI nguon, xem canh bao
    int chg_stage;     // bit 4..3 (0..3) — giai doan sac
    bool ctrl_ok;      // doc duoc reg 0x16
    uint8_t raw_ctrl;  // byte tho 0x16
    bool chg_enabled;  // 0x16 bit 5
    bool otg_ok;       // doc duoc reg 0x18
    uint8_t raw_otg;   // byte tho 0x18
    bool hiz_otg;      // 0x18 bit 6
} periph_charger_status_t;

esp_err_t periph_charger_status(periph_charger_status_t *out);

// BatteryStatus() tho cua BQ27220 (0x0A) cho guard ngu sau: bit 0 =
// DSG (pin dang xa theo danh gia cua chinh gauge). Doc truc tiep
// moi lan goi (khong qua cache pin 10 s — guard can trang thai xa
// tai thoi diem danh gia). ESP_OK neu doc duoc.
esp_err_t periph_gauge_battery_status(uint16_t *out);

// Gio dia phuong (UTC cua RTC + offset) dang struct tm day du.
// vl_invalid: RTC bao gio khong dang tin (bit VL) — caller nen hien
// gio kem canh bao hoac bo qua.
esp_err_t periph_local_time(int tz_offset_h, struct tm *out,
                            bool *vl_invalid);

// Tien ich dinh dang "HH:MM" tu RTC + offset. Tra false neu doc loi
// hoac VL set (out van duoc dien "--:--").
bool periph_format_clock(int tz_offset_h, char *out, size_t out_size);

// GD5-A: ghi gio UTC (struct tm theo UTC) vao PCF8563 — dung sau khi
// SNTP dong bo duoc gio mang, de dong ho may dung ca khi tat WiFi.
esp_err_t periph_rtc_set_utc(const struct tm *utc);

// GD5-A: epoch (giay UTC) doc tu PCF8563, cung quy uoc mktime nhu
// periph_local_time — dung de do do lech truoc/sau khi SNTP ghi lai.
esp_err_t periph_rtc_epoch_utc(time_t *out);
