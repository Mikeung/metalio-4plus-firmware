/*
 * pcf8563.c — Xem pcf8563.h.
 * Anh xa thanh ghi PCF8563 (NXP, bang "Time and date registers"):
 *   0x02 VL_seconds    bit7 = VL, bit 6..0 = giay BCD
 *   0x03 Minutes       bit 6..0 = phut BCD
 *   0x04 Hours         bit 5..0 = gio BCD (che do 24h)
 *   0x05 Days          bit 5..0 = ngay BCD (1..31)
 *   0x06 Weekdays      bit 2..0 = thu (0..6, quy uoc 0 = Chu nhat nhu tm)
 *   0x07 Century_months bit7 = the ky (0 -> 20xx), bit 4..0 = thang BCD
 *   0x08 Years         nam BCD 00..99
 * Doc/ghi mot luot 7 byte tu 0x02 nho tu tang dia chi cua IC.
 */
#include "pcf8563.h"
#include "esp_log.h"
#include "i2c_helpers.h"
#include "metalio_4plus.h"

static const char *TAG = "pcf8563";

#define PCF_REG_SECONDS  0x02
#define PCF_VL_BIT       0x80

static i2c_master_dev_handle_t s_dev = NULL;

static uint8_t bin2bcd(int v)
{
    return (uint8_t)(((v / 10) << 4) | (v % 10));
}

static int bcd2bin(uint8_t v)
{
    return (int)((v >> 4) * 10 + (v & 0x0F));
}

esp_err_t pcf8563_init(i2c_master_bus_handle_t bus)
{
    esp_err_t err = i2c_dev_add(bus, BOARD_RTC_I2C_ADDR,
                                BOARD_I2C_FREQ_HZ, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X loi %s",
                 BOARD_RTC_I2C_ADDR, esp_err_to_name(err));
    }
    return err;
}

esp_err_t pcf8563_get_time(struct tm *out, bool *vl_invalid)
{
    if (s_dev == NULL || out == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t b[7] = {0};
    esp_err_t err = i2c_reg_read(s_dev, PCF_REG_SECONDS, b, sizeof(b));
    if (err != ESP_OK) {
        return err;
    }
    if (vl_invalid != NULL) {
        *vl_invalid = (b[0] & PCF_VL_BIT) != 0;
    }
    out->tm_sec = bcd2bin(b[0] & 0x7F);
    out->tm_min = bcd2bin(b[1] & 0x7F);
    out->tm_hour = bcd2bin(b[2] & 0x3F);
    out->tm_mday = bcd2bin(b[3] & 0x3F);
    out->tm_wday = b[4] & 0x07;
    out->tm_mon = bcd2bin(b[5] & 0x1F) - 1;
    /* The ky bit = 0 -> the ky 21: nam = 2000 + BCD; tm_year tinh tu 1900. */
    out->tm_year = 100 + bcd2bin(b[6]);
    out->tm_isdst = 0;
    return ESP_OK;
}

esp_err_t pcf8563_set_time(const struct tm *in)
{
    if (s_dev == NULL || in == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    /* tm_year - 100 = 2 so nam trong the ky 21 (vd 2026 -> 126 -> 26). */
    uint8_t b[7];
    b[0] = bin2bcd(in->tm_sec);            /* ghi 0 vao bit VL: gio hop le */
    b[1] = bin2bcd(in->tm_min);
    b[2] = bin2bcd(in->tm_hour);
    b[3] = bin2bcd(in->tm_mday);
    b[4] = (uint8_t)(in->tm_wday & 0x07);
    b[5] = bin2bcd(in->tm_mon + 1);        /* bit the ky = 0 -> 20xx */
    b[6] = bin2bcd(in->tm_year - 100);
    return i2c_reg_write(s_dev, PCF_REG_SECONDS, b, sizeof(b));
}
