/*
 * bq27220.c — Xem bq27220.h.
 * Anh xa Standard Commands BQ27220 (TI SLUUBD5, bang "Standard Commands"):
 *   0x06 Temperature()            u16, don vi 0.1 K
 *   0x08 Voltage()                u16, mV
 *   0x0A BatteryStatus()          u16, bit 0 = DSG (dang xa)
 *   0x0C Current()                s16, mA
 *   0x10 RemainingCapacity()      u16, mAh
 *   0x2C RelativeStateOfCharge()  u16, %
 */
#include "bq27220.h"
#include "esp_log.h"
#include "i2c_helpers.h"
#include "metalio_4plus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bq27220";

#define BQ_REG_TEMPERATURE   0x06
#define BQ_REG_VOLTAGE       0x08
#define BQ_REG_BATTERY_STATUS 0x0A
#define BQ_REG_CURRENT       0x0C
#define BQ_REG_REMAINING_CAP 0x10
#define BQ_REG_RSOC          0x2C

static i2c_master_dev_handle_t s_dev = NULL;

esp_err_t bq27220_init(i2c_master_bus_handle_t bus)
{
    esp_err_t err = i2c_dev_add(bus, BOARD_GAUGE_I2C_ADDR,
                                BOARD_I2C_FREQ_HZ, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X loi %s",
                 BOARD_GAUGE_I2C_ADDR, esp_err_to_name(err));
    }
    return err;
}

esp_err_t bq27220_read_battery_status(uint16_t *out)
{
    if (s_dev == NULL || out == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_reg_read_u16le(s_dev, BQ_REG_BATTERY_STATUS, out);
}

esp_err_t bq27220_read_all(bq27220_reading_t *out)
{
    if (s_dev == NULL || out == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint16_t raw = 0;
    esp_err_t err;

    err = i2c_reg_read_u16le(s_dev, BQ_REG_VOLTAGE, &raw);
    if (err != ESP_OK) {
        return err;
    }
    out->voltage_mv = raw;

    err = i2c_reg_read_u16le(s_dev, BQ_REG_CURRENT, &raw);
    if (err != ESP_OK) {
        return err;
    }
    out->current_ma = (int16_t)raw;

    err = i2c_reg_read_u16le(s_dev, BQ_REG_RSOC, &raw);
    if (err != ESP_OK) {
        return err;
    }
    out->rsoc_pct = raw;

    err = i2c_reg_read_u16le(s_dev, BQ_REG_REMAINING_CAP, &raw);
    if (err != ESP_OK) {
        return err;
    }
    out->remaining_mah = raw;

    err = i2c_reg_read_u16le(s_dev, BQ_REG_TEMPERATURE, &raw);
    if (err != ESP_OK) {
        return err;
    }
    /* 0.1 K -> do C: raw/10 - 273.15 */
    out->temp_c = (float)raw / 10.0f - 273.15f;
    return ESP_OK;
}

/* ---- Nap dung luong pin that vao gauge --------------------------------
 * Vi sao: gauge xuat xuong chay voi Design Capacity mac dinh cua TI 3000 mAh
 * (do tren may 01/12: DesignCap=3000 FCC=3000) trong khi pin that 1870,7 mAh
 * (tai lieu hang docs/battery-soc-and-charge.md, MIT) -> % pin sai. Fw goc
 * khong nap, va gauge quay ve 3000 moi lan mat dien (tac gia tenor xac nhan).
 * Trinh tu theo TI TRM SLUUBD4A 6.1, phong theo FreeInk BatteryMonitor.cpp
 * bq27220LoadStep (MIT): unseal -> full access -> CONFIG UPDATE -> ghi Learned
 * FCC (0x929D) roi Design Capacity (0x929F) kem checksum -> thoat (0x0091 =
 * reinit) -> seal. Khoa gui cach nhau 1,5 s (gauge bo qua khoa gui lien).
 * Chay trong task rieng de khong lam cham khoi dong. */
#define BQ_CTRL        0x00
#define BQ_FCC         0x12
#define BQ_OPSTATUS    0x3A
#define BQ_DESIGN_CAP  0x3C
#define BQ_MAC_CTRL    0x3E
#define BQ_MAC_DATA    0x40
#define BQ_MAC_SUM     0x60
#define BQ_DM_LEARNED_FCC 0x929D
#define BQ_DM_DESIGN_CAP  0x929F
#define BQ_CELL_MAH    1871

static esp_err_t bq_w16(uint8_t reg, uint16_t v)
{
    uint8_t b[2] = {(uint8_t)(v & 0xFF), (uint8_t)(v >> 8)};
    esp_err_t e = i2c_reg_write(s_dev, reg, b, 2);
    return e;
}

static bool bq_too_high(uint16_t learned) { return learned > BQ_CELL_MAH + BQ_CELL_MAH / 4; }

/* Ghi mot tham so 2 byte big-endian trong Data Memory, sua checksum theo byte doi. */
static bool bq_write_param(uint16_t addr, bool *wrote)
{
    uint16_t old = 0, sum = 0;
    if (bq_w16(BQ_MAC_CTRL, addr) != ESP_OK) return false;
    vTaskDelay(pdMS_TO_TICKS(10));
    if (i2c_reg_read_u16le(s_dev, BQ_MAC_DATA, &old) != ESP_OK ||
        i2c_reg_read_u16le(s_dev, BQ_MAC_SUM, &sum) != ESP_OK) return false;
    uint16_t val = __builtin_bswap16(old);
    if (addr == BQ_DM_LEARNED_FCC ? !bq_too_high(val) : val != 3000) return true;
    *wrote = true;
    uint16_t m = BQ_CELL_MAH;
    sum = (sum & 0xFF00) | (uint8_t)(sum + (old & 0xFF) + (old >> 8) - (m & 0xFF) - (m >> 8));
    if (bq_w16(BQ_MAC_CTRL, addr) != ESP_OK) return false;   /* doc SUM lam gauge nhay block: chon lai */
    vTaskDelay(pdMS_TO_TICKS(10));
    return bq_w16(BQ_MAC_DATA, __builtin_bswap16(m)) == ESP_OK &&
           bq_w16(BQ_MAC_SUM, sum) == ESP_OK;
}

static bool bq_wait_cfg(bool want, int tries)
{
    for (int i = 0; i < tries; i++) {
        uint16_t st = 0;
        if (i2c_reg_read_u16le(s_dev, BQ_OPSTATUS, &st) == ESP_OK &&
            ((st & 0x0400) != 0) == want) return true;
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    return false;
}

static void bq_capacity_task(void *arg)
{
    (void)arg;
    uint16_t dc = 0, fcc = 0, st = 0;
    bool wrote = false, ok = false;
    if (i2c_reg_read_u16le(s_dev, BQ_DESIGN_CAP, &dc) != ESP_OK ||
        i2c_reg_read_u16le(s_dev, BQ_OPSTATUS, &st) != ESP_OK ||
        i2c_reg_read_u16le(s_dev, BQ_FCC, &fcc) != ESP_OK) goto out;
    if (dc == BQ_CELL_MAH && !bq_too_high(fcc) && !(st & 0x0400)) {
        ESP_LOGI(TAG, "dung luong pin da dung: Design=%u FCC=%u mAh", dc, fcc);
        goto out;
    }
    ESP_LOGI(TAG, "nap dung luong pin: Design=%u FCC=%u -> %u mAh (OpStatus=0x%04x)",
             dc, fcc, BQ_CELL_MAH, st);
    /* SEC[1:0]: 3 = sealed, 2 = unsealed, 1 = full access */
    static const uint16_t keys[] = {0x0414, 0x3672, 0xFFFF, 0xFFFF, 0x0090};
    int sec = (st >> 1) & 3;
    /* Ke ca khi gauge dang ket CFGUPDATE (lan truoc bi reset giua chung) van phai
     * mo khoa: gauge sealed lo lenh thoat 0x0091/0x0092 (do 01/12: OpStatus 0x04b6
     * ket mai). Khi da o CFGUPDATE thi bo khoa cuoi 0x0090. */
    bool in_cfg = (st & 0x0400) != 0;
    if (in_cfg) wrote = true;   /* thoat bang 0x0091 de gauge tinh lai */
    int k = sec == 3 ? 0 : sec == 2 ? 2 : 4;
    for (; k < 5; k++) {
        if (k == 4 && in_cfg) break;
        if (bq_w16(BQ_CTRL, keys[k]) != ESP_OK) goto seal;
        vTaskDelay(pdMS_TO_TICKS(k == 4 ? 500 : 1500));
    }
    if (bq_wait_cfg(true, 10) && bq_write_param(BQ_DM_LEARNED_FCC, &wrote)) {
        vTaskDelay(pdMS_TO_TICKS(500));   /* gauge co the lo lenh chon block ngay sau ghi */
        ok = bq_write_param(BQ_DM_DESIGN_CAP, &wrote);
    }
    bq_w16(BQ_CTRL, wrote ? 0x0091 : 0x0092);   /* thoat CONFIG UPDATE (0x0091 = reinit) */
    /* Thoat co the mat hon 10 s (01/12: cho 5 s chua xong, mot phut sau moi
     * het CFGUPDATE) — cho lau truoc khi seal. */
    bq_wait_cfg(false, 40);
seal:
    bq_w16(BQ_CTRL, 0x0030);
    dc = fcc = st = 0;
    vTaskDelay(pdMS_TO_TICKS(100));
    i2c_reg_read_u16le(s_dev, BQ_DESIGN_CAP, &dc);
    i2c_reg_read_u16le(s_dev, BQ_FCC, &fcc);
    i2c_reg_read_u16le(s_dev, BQ_OPSTATUS, &st);
    ESP_LOGI(TAG, "nap dung luong pin %s: Design=%u FCC=%u mAh OpStatus=0x%04x",
             ok ? "xong" : "LOI", dc, fcc, st);
out:
    vTaskDelete(NULL);
}

void bq27220_load_capacity_async(void)
{
    if (s_dev != NULL) {
        xTaskCreate(bq_capacity_task, "bq_cap", 3072, NULL, 3, NULL);
    }
}
