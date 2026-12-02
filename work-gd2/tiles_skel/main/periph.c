// periph.c — xem periph.h.
#include "periph.h"

#include <stdio.h>
#include <string.h>

#include "bq27220.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "i2c_helpers.h"
#include "metalio_4plus.h"
#include "pcf8563.h"

static const char *TAG = "periph";

static bool s_gauge_ok;
static bool s_rtc_ok;

/* CX25601N (IC sac, 0x6B). Truoc 01/12 fw khong ghi IC sac; nay luc khoi dong ghi
 * thong so sac (charger_apply), con lai chi DOC trang thai cho guard ngu sau.
 * Vi sao ghi: IC giu thanh ghi chung nao con pin, nen dong sac la thu fw TRUOC
 * de lai (tac gia tenor bao fw xuat xuong de 80 mA -> sac rat cham); khi pin
 * can han IC ve mac dinh. Do 01/12: ICHG 960 / IINDPM 960 / VREG 4400 (do fw
 * tenor de lai). Ma hoa thanh ghi + thong so theo driver hang (MIT)
 * boards/common/power/cx25601n/cx25601n.cc + docs/battery-soc-and-charge.md:
 * ICHG buoc 80 mA = 0x02[7:6] | 0x03[3:0]<<2; IINDPM buoc 20 mA = 0x06[7:4] |
 * 0x07[3:0]<<4 (hang dat bang ICHG); VREG buoc 10 mV = 0x04[7:3] | 0x05[3:0]<<5;
 * 0x15 bit6 = 1 tat nhan dien D+/D- (khong thi cong may tinh bi ep 500 mA);
 * 0x16 bit4 HIZ, bit5 EN_CHG, bit1:0 watchdog. 960 mA ~ 0,5C pin 1871 mAh,
 * dung muc 1 A cua hang va tran BOARD_CHARGER_ICHG_MAX_MA. Khong chep cac
 * thanh ghi rieng khong tai lieu (0x86/0x3A/0x46...) va task "kick" sac lai. */
#define CX25601N_REG_CTRL   0x16
#define CX25601N_REG_OTG    0x18
#define CX25601N_REG_STATUS 0x1E
static i2c_master_dev_handle_t s_charger_dev;
static bool s_charger_ok;

static esp_err_t chg_bits(uint8_t reg, uint8_t mask, uint8_t val)
{
    uint8_t b = 0;
    esp_err_t err = i2c_reg_read(s_charger_dev, reg, &b, 1);
    if (err != ESP_OK || (b & mask) == (val & mask)) {
        return err;
    }
    b = (uint8_t)((b & ~mask) | (val & mask));
    return i2c_reg_write(s_charger_dev, reg, &b, 1);
}

static void charger_apply(void)
{
    const unsigned ichg = BOARD_CHARGER_ICHG_MAX_MA / 80;   /* 12 */
    const unsigned iin = ichg * 80 / 20;                    /* 48 */
    const unsigned vreg = BOARD_CHARGER_VREG_MV / 10;       /* 440 */
    esp_err_t err = chg_bits(0x16, 0x13, 0x00);              /* HIZ tat, watchdog tat */
    if (err == ESP_OK) err = chg_bits(0x15, 0x40, 0x40);
    if (err == ESP_OK) err = chg_bits(0x04, 0xF8, (uint8_t)((vreg & 0x1F) << 3));
    if (err == ESP_OK) err = chg_bits(0x05, 0x0F, (uint8_t)(vreg >> 5));
    if (err == ESP_OK) err = chg_bits(0x02, 0xC0, (uint8_t)((ichg & 3) << 6));
    if (err == ESP_OK) err = chg_bits(0x03, 0x0F, (uint8_t)(ichg >> 2));
    if (err == ESP_OK) err = chg_bits(0x06, 0xF0, (uint8_t)((iin & 0x0F) << 4));
    if (err == ESP_OK) err = chg_bits(0x07, 0x0F, (uint8_t)(iin >> 4));
    if (err == ESP_OK) err = chg_bits(0x16, 0x20, 0x20);     /* EN_CHG */
    uint8_t r[8] = {0};
    i2c_reg_read(s_charger_dev, 0x02, &r[0], 1); i2c_reg_read(s_charger_dev, 0x03, &r[1], 1);
    i2c_reg_read(s_charger_dev, 0x15, &r[2], 1); i2c_reg_read(s_charger_dev, 0x16, &r[3], 1);
    ESP_LOGI(TAG, "IC sac: ICHG=%u mA VREG=%u mV (%s) [02=%02x 03=%02x 15=%02x 16=%02x]",
             ((r[0] >> 6) | ((r[1] & 0x0F) << 2)) * 80, vreg * 10,
             esp_err_to_name(err), r[0], r[1], r[2], r[3]);
}

/* Cache gauge: doc that moi 10 giay la qua du cho thanh trang thai /
 * man hinh ngu / trang thong tin; tranh I2C thua khi ve lai lien tuc. */
#define GAUGE_CACHE_MS 10000
static bq27220_reading_t s_batt_cache;
static int64_t s_batt_cache_us = -GAUGE_CACHE_MS * 1000LL;

esp_err_t periph_init(i2c_master_bus_handle_t bus) {
    esp_err_t first_err = ESP_OK;
    esp_err_t err = bq27220_init(bus);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "BQ27220 init loi %s — khong co so lieu pin",
                 esp_err_to_name(err));
        first_err = err;
    } else {
        s_gauge_ok = true;
        bq27220_load_capacity_async();
    }
    err = pcf8563_init(bus);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "PCF8563 init loi %s — khong co dong ho RTC",
                 esp_err_to_name(err));
        if (first_err == ESP_OK) {
            first_err = err;
        }
    } else {
        s_rtc_ok = true;
    }
    err = i2c_dev_add(bus, BOARD_CHARGER_I2C_ADDR, BOARD_I2C_FREQ_HZ,
                      &s_charger_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "CX25601N add device 0x%02X loi %s — guard ngu "
                      "sau mat kenh IC sac, chi con USJ + gauge",
                 BOARD_CHARGER_I2C_ADDR, esp_err_to_name(err));
        s_charger_dev = NULL;
    } else {
        s_charger_ok = true;
        charger_apply();
    }
    if (s_gauge_ok && s_rtc_ok) {
        ESP_LOGI(TAG, "gauge BQ27220 + RTC PCF8563 san sang");
    }
    return first_err;
}

esp_err_t periph_charger_status(periph_charger_status_t *out) {
    if (!s_charger_ok || s_charger_dev == NULL || !out) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(out, 0, sizeof(*out));
    out->vbus_src = -1;
    out->chg_stage = -1;
    uint8_t raw = 0;
    esp_err_t err = i2c_reg_read(s_charger_dev, CX25601N_REG_STATUS,
                                 &raw, 1);
    if (err != ESP_OK) {
        return err;
    }
    out->status_ok = true;
    out->raw_status = raw;
    out->vbus_src = (int)(raw & 0x07);
    out->chg_stage = (int)((raw >> 3) & 0x03);
    /* Hai thanh ghi con lai la bo canh "disabled" — doc loi thi chi
     * mat co ok_* tuong ung, khong lam hong ca anh chup. */
    if (i2c_reg_read(s_charger_dev, CX25601N_REG_CTRL, &raw, 1) ==
        ESP_OK) {
        out->ctrl_ok = true;
        out->raw_ctrl = raw;
        out->chg_enabled = (raw & 0x20) != 0;
    }
    if (i2c_reg_read(s_charger_dev, CX25601N_REG_OTG, &raw, 1) ==
        ESP_OK) {
        out->otg_ok = true;
        out->raw_otg = raw;
        out->hiz_otg = (raw & 0x40) != 0;
    }
    return ESP_OK;
}

esp_err_t periph_gauge_battery_status(uint16_t *out) {
    if (!s_gauge_ok || !out) {
        return ESP_ERR_INVALID_STATE;
    }
    return bq27220_read_battery_status(out);
}

bool periph_gauge_ok(void) {
    return s_gauge_ok;
}

bool periph_rtc_ok(void) {
    return s_rtc_ok;
}

/* Lam moi cache gauge neu da qua GAUGE_CACHE_MS (dung chung). */
static esp_err_t gauge_ensure_fresh(void) {
    if (!s_gauge_ok) {
        return ESP_ERR_INVALID_STATE;
    }
    int64_t now = esp_timer_get_time();
    if (now - s_batt_cache_us >= GAUGE_CACHE_MS * 1000LL) {
        bq27220_reading_t r;
        esp_err_t err = bq27220_read_all(&r);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "doc BQ27220 loi %s", esp_err_to_name(err));
            return err;
        }
        s_batt_cache = r;
        s_batt_cache_us = now;
        ESP_LOGI(TAG, "pin: %u%% (%u mV, %d mA, con %u mAh, %.1f C)",
                 r.rsoc_pct, r.voltage_mv, r.current_ma,
                 r.remaining_mah, (double)r.temp_c);
    }
    return ESP_OK;
}

esp_err_t periph_battery(int *pct_out, int *mv_out) {
    esp_err_t err = gauge_ensure_fresh();
    if (err != ESP_OK) {
        return err;
    }
    if (pct_out) {
        *pct_out = s_batt_cache.rsoc_pct > 100 ? 100
                                               : s_batt_cache.rsoc_pct;
    }
    if (mv_out) {
        *mv_out = s_batt_cache.voltage_mv;
    }
    return ESP_OK;
}

/* Dong pin hien tai (mA, duong = dang sac) tu cung cache gauge —
 * powerman dung de nhan biet may dang co nguon ngoai (cam USB/sac):
 * cam nguon thi dong >= ~0 (sac hoac day/no tai), chay pin thuan
 * thi dong am ro (tai he thong). */
esp_err_t periph_current_ma(int *ma_out) {
    esp_err_t err = gauge_ensure_fresh();
    if (err != ESP_OK) {
        return err;
    }
    if (ma_out) {
        *ma_out = s_batt_cache.current_ma;
    }
    return ESP_OK;
}

esp_err_t periph_local_time(int tz_offset_h, struct tm *out,
                            bool *vl_invalid) {
    if (!s_rtc_ok || !out) {
        return ESP_ERR_INVALID_STATE;
    }
    struct tm utc;
    bool vl = false;
    esp_err_t err = pcf8563_get_time(&utc, &vl);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "doc PCF8563 loi %s", esp_err_to_name(err));
        return err;
    }
    if (vl_invalid) {
        *vl_invalid = vl;
    }
    /* PCF8563 khong co nam nhuan/giay nhuan phuc tap: cong offset tren
     * epoch roi tach lai bang gmtime_r (POSIX, khong phu thuoc TZ). */
    time_t t = mktime(&utc); /* utc o day that ra la "local" cua mktime */
    /* mktime dung TZ cua he thong (mac dinh UTC tren ESP-IDF khi chua
     * setenv TZ) — cong thang offset de duoc gio hien thi. */
    t += (time_t)tz_offset_h * 3600;
    struct tm tmp;
    gmtime_r(&t, &tmp);
    *out = tmp;
    return ESP_OK;
}

esp_err_t periph_rtc_set_utc(const struct tm *utc) {
    if (!s_rtc_ok || !utc) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = pcf8563_set_time(utc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ghi PCF8563 loi %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t periph_rtc_epoch_utc(time_t *out) {
    if (!s_rtc_ok || !out) {
        return ESP_ERR_INVALID_STATE;
    }
    struct tm utc;
    bool vl = false;
    esp_err_t err = pcf8563_get_time(&utc, &vl);
    if (err != ESP_OK) {
        return err;
    }
    if (vl) {
        return ESP_ERR_INVALID_STATE; /* gio khong dang tin */
    }
    *out = mktime(&utc); /* cung quy uoc nhu periph_local_time */
    return ESP_OK;
}

bool periph_format_clock(int tz_offset_h, char *out, size_t out_size) {
    if (!out || out_size < 6) {
        return false;
    }
    snprintf(out, out_size, "--:--");
    struct tm lt;
    bool vl = false;
    if (periph_local_time(tz_offset_h, &lt, &vl) != ESP_OK) {
        return false;
    }
    if (vl) {
        ESP_LOGW(TAG, "RTC bao VL (gio khong dang tin) — hien --:--");
        return false;
    }
    snprintf(out, out_size, "%02d:%02d", lt.tm_hour, lt.tm_min);
    return true;
}
