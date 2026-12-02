/*
 * panel_power.c — TCA9555 @0x20 + TPS65185 @0x68 cho panel E0470A14-AF.
 *
 * Xem panel_power.h ve ranh gioi an toan. Ban do chan expander theo
 * PANEL-DESIGN.md muc 3 (ky hieu TI: port 0 = P0..P7):
 *   P0 = VCOM_CTRL (out), P1 = PWRUP (out), P2 = WAKEUP (out),
 *   P7 = PWR_GOOD (in).
 * Thanh ghi TPS65185 theo muc 6 cua tai lieu thiet ke.
 */
#include "panel_power.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "metalio_4plus.h"

static const char *TAG = "panel_power";

/* --- Dia chi + thanh ghi ------------------------------------------- */
#define EXP_I2C_ADDR 0x20 /* TCA9555 — probe 1 xac nhan tren may that */
#define TPS_I2C_ADDR 0x68 /* TPS65185 */

/* Thanh ghi TCA9555: Input/Output/Polarity/Config x port 0/1. */
#define TCA_REG_IN0  0x00
#define TCA_REG_IN1  0x01
#define TCA_REG_OUT0 0x02
#define TCA_REG_OUT1 0x03
#define TCA_REG_POL0 0x04
#define TCA_REG_POL1 0x05
#define TCA_REG_CFG0 0x06
#define TCA_REG_CFG1 0x07

/* Bit port 0 cua expander (PANEL-DESIGN muc 3). */
#define EXP_BIT_VCOM_CTRL  0x01 /* P0 */
#define EXP_BIT_PWRUP      0x02 /* P1 */
#define EXP_BIT_WAKEUP     0x04 /* P2 */
#define EXP_BIT_AMP_ENABLE 0x10 /* P4 — khuech dai loa (FreeInk MetalioEInk4PlusBoard) */
#define EXP_BIT_SCR_EN     0x20 /* P5 — CAM/SCR_EN, enable chung screen (PANEL-DESIGN muc 3) */
#define EXP_BIT_PWR_GOOD   0x80 /* P7 (input) */
#define EXP_CTRL_OUT_MASK  (EXP_BIT_VCOM_CTRL | EXP_BIT_PWRUP | EXP_BIT_WAKEUP)

/* Bit port 1 cua expander (P1.x = bit x cua OutputPort1). */
#define EXP1_BIT_VOUT     0x10 /* P1.4 — VOUT, rail logic panel (P1 lan panel-fix) */

/* Chan GPIO truc tiep cua LCD (metalio_board.c: PIN_XOE/PIN_MODE).
 * P3 (lan panel-fix): panel_power_off() ep hai chan nay xuong 0
 * ngay tai day, khong dua vao duong thanh cong cua epdiy. */
#define PANEL_PIN_XOE  18 /* ep_output_enable */
#define PANEL_PIN_MODE 19 /* ep_mode */
/* Datasheet panel yeu cau XOE thap >= 12 us truoc khi cat rail;
 * cho 50 us cho du (esp_rom_delay_us — dung duoc o moi ngu canh). */
#define PANEL_XOE_LOW_US 50

/* Thanh ghi TPS65185 (PANEL-DESIGN muc 6). TUYET DOI khong ghi OTP:
 * chi dung cac thanh ghi van hanh duoi day. */
#define TPS_REG_ENABLE 0x01
#define TPS_REG_VCOM1  0x03
#define TPS_REG_VCOM2  0x04
#define TPS_REG_UPSEQ0 0x09
#define TPS_REG_UPSEQ1 0x0A
#define TPS_REG_PG     0x0F
#define TPS_REG_REVID  0x10 /* ung vien — probe 2 doc duoc 0x65 */
#define TPS_REG_INT1   0x07 /* doc = xoa loi latch (P5) */
#define TPS_REG_INT2   0x08 /* doc = xoa loi latch (P5) */

/* P5: so lan thu doc REVID trong power_on (co che tham chieu: 3). */
#define TPS_REVID_ATTEMPTS 3
#define TPS_REVID_RETRY_MS 10

#define TPS_ENABLE_ALL_RAILS 0x3F
#define TPS_UPSEQ0_VALUE     0xE4
#define TPS_UPSEQ1_VALUE     0x55
#define TPS_PG_MASK          0xFA

#define TPS_WAKE_SETTLE_MS   50
/* GĐ2 (ban tich hop trong tiles_skel): noi 300 -> 1000 ms. BAO-CAO-GD1
 * ghi nhan PWR_GOOD tren may that ve sau ~290 ms — sat nguong 300 ms
 * cua ban display_test; firmware that can du phong rong hon. Ban goc
 * trong work-gd1/display_test giu nguyen 300 de bao toan bang chung GĐ1. */
#define PWR_GOOD_TIMEOUT_MS  1000
#define PG_TIMEOUT_MS        200
#define POLL_STEP_MS         5

/* --- Trang thai ------------------------------------------------------ */
static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_tca_dev;
static i2c_master_dev_handle_t s_tps_dev;
static SemaphoreHandle_t s_tca_mux;
static bool s_power_on;
static int64_t s_rail_on_since_us;
/* P1: rail logic (SCR_EN/VOUT) dang bi cat cho thoi gian tat man. */
static bool s_rails_cut;
/* P5: lan power_on ke tiep phai doc INT1/INT2 + dump expander
 * (dat khi boot nay la wake tu ngu sau, hoac khi khoi phuc rail P1). */
static bool s_wake_diag_pending;

/* ------------------------------------------------------------------ */
/* Helpers I2C                                                         */
/* ------------------------------------------------------------------ */

static esp_err_t add_dev(uint8_t addr, i2c_master_dev_handle_t *out)
{
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = BOARD_I2C_FREQ_HZ,
    };
    return i2c_master_bus_add_device(s_bus, &cfg, out);
}

/* Doc thanh ghi TCA9555 (repeated-start nhu probe 1/2). */
static esp_err_t tca_read(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_tca_dev, &reg, 1, val, 1, 100);
}

static esp_err_t tca_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_tca_dev, buf, sizeof(buf), 100);
}

/* Doc-sua-ghi 1 thanh ghi expander; log gia tri truoc/sau. */
static esp_err_t tca_rmw(uint8_t reg, uint8_t set_mask, uint8_t clear_mask,
                         const char *what)
{
    if (s_tca_mux != NULL) {
        xSemaphoreTake(s_tca_mux, portMAX_DELAY);
    }
    uint8_t old_v = 0;
    esp_err_t err = tca_read(reg, &old_v);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[TCA] %s: doc reg 0x%02X loi %s", what, reg,
                 esp_err_to_name(err));
        if (s_tca_mux != NULL) {
            xSemaphoreGive(s_tca_mux);
        }
        return err;
    }
    uint8_t new_v = (uint8_t)((old_v | set_mask) & ~clear_mask);
    if (new_v == old_v) {
        ESP_LOGI(TAG, "[TCA] %s: reg 0x%02X da la 0x%02X, khong can ghi",
                 what, reg, old_v);
        if (s_tca_mux != NULL) {
            xSemaphoreGive(s_tca_mux);
        }
        return ESP_OK;
    }
    err = tca_write(reg, new_v);
    if (s_tca_mux != NULL) {
        xSemaphoreGive(s_tca_mux);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[TCA] %s: ghi reg 0x%02X loi %s", what, reg,
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "[TCA] %s: reg 0x%02X 0x%02X -> 0x%02X", what, reg, old_v,
             new_v);
    return ESP_OK;
}

/*
 * Doc thanh ghi TPS65185 theo kieu cua hang (PANEL-DESIGN muc 6): STOP
 * giua ghi dia chi thanh ghi va doc du lieu — hai giao dich rieng.
 */
static esp_err_t tps_read(uint8_t reg, uint8_t *val)
{
    esp_err_t err = i2c_master_transmit(s_tps_dev, &reg, 1, 100);
    if (err == ESP_OK) {
        err = i2c_master_receive(s_tps_dev, val, 1, 100);
    }
    return err;
}

static esp_err_t tps_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    esp_err_t err = i2c_master_transmit(s_tps_dev, buf, sizeof(buf), 100);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[TPS] ghi reg 0x%02X = 0x%02X loi %s", reg, val,
                 esp_err_to_name(err));
    } else {
        ESP_LOGI(TAG, "[TPS] ghi reg 0x%02X = 0x%02X", reg, val);
    }
    return err;
}

/* Ghi + doc lai de xac nhan; log ca hai gia tri. */
static esp_err_t tps_write_verify(uint8_t reg, uint8_t val, const char *what)
{
    esp_err_t err = tps_write(reg, val);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t back = 0;
    err = tps_read(reg, &back);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "[TPS] %s: doc lai reg 0x%02X loi %s", what, reg,
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "[TPS] %s: reg 0x%02X doc lai = 0x%02X (ky vong 0x%02X)",
             what, reg, back, val);
    if (back != val) {
        ESP_LOGW(TAG, "[TPS] %s: gia tri doc lai LECH gia tri da ghi", what);
        return ESP_ERR_INVALID_RESPONSE;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* API                                                                 */
/* ------------------------------------------------------------------ */

esp_err_t panel_power_bind(i2c_master_bus_handle_t bus)
{
    s_bus = bus;
    if (s_tca_mux == NULL) {
        s_tca_mux = xSemaphoreCreateMutex();
    }
    esp_err_t err = add_dev(EXP_I2C_ADDR, &s_tca_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device TCA9555 @0x%02X loi %s", EXP_I2C_ADDR,
                 esp_err_to_name(err));
        return err;
    }
    err = add_dev(TPS_I2C_ADDR, &s_tps_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device TPS65185 @0x%02X loi %s", TPS_I2C_ADDR,
                 esp_err_to_name(err));
        return err;
    }
    s_power_on = false;
    s_rail_on_since_us = 0;
    s_rails_cut = false;
    /* P5: boot nay co phai wake tu ngu sau (ext1) khong — neu phai,
     * lan power_on dau tien se doc INT1/INT2 + dump expander. */
    s_wake_diag_pending =
        (esp_sleep_get_wakeup_causes() &
         (1U << ESP_SLEEP_WAKEUP_EXT1)) != 0;
    if (s_wake_diag_pending) {
        ESP_LOGI(TAG, "bind: boot nay la WAKE TU NGU SAU (ext1) — "
                      "se chan doan P5 o power_on dau tien");
    }
    ESP_LOGI(TAG, "bind xong: TCA9555 @0x%02X, TPS65185 @0x%02X",
             EXP_I2C_ADDR, TPS_I2C_ADDR);
    return ESP_OK;
}

esp_err_t panel_expander_dump(const char *label)
{
    static const struct {
        uint8_t reg;
        const char *name;
    } regs[] = {
        {TCA_REG_IN0, "InputPort0 "},   {TCA_REG_IN1, "InputPort1 "},
        {TCA_REG_OUT0, "OutputPort0"},  {TCA_REG_OUT1, "OutputPort1"},
        {TCA_REG_POL0, "Polarity0  "},  {TCA_REG_POL1, "Polarity1  "},
        {TCA_REG_CFG0, "Config0    "},  {TCA_REG_CFG1, "Config1    "},
    };
    esp_err_t first_err = ESP_OK;
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        uint8_t v = 0;
        esp_err_t err = tca_read(regs[i].reg, &v);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "[TCA %s] %s (reg 0x%02X) = 0x%02X", label,
                     regs[i].name, regs[i].reg, v);
        } else {
            ESP_LOGW(TAG, "[TCA %s] doc %s (reg 0x%02X) loi %s", label,
                     regs[i].name, regs[i].reg, esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    return first_err;
}

esp_err_t panel_expander_prepare(void)
{
    /* Port nguyen van tu display_test (thi nghiem #38/#39, 27/11) —
     * ban tich hop GĐ2 (26/11) thieu phan nay nen sau mot chu ky ngu
     * sau lam TCA9555 roi ve POR (Config0=0xFF->0xF8, Config1=0xFF)
     * thi P5 (SCR_EN) va P12..P14 thanh input treo: TPS van bao tot
     * (REVID/PWR_GOOD/PG/VCOM deu chuan) nhung screen khong duoc
     * enable nen present chay err=0 ma hinh khong doi. Dump chan
     * doan 28/11 xac nhan: Config0=0xF8, TPS dung het.
     *
     * (a) Chot latch TRUOC: P0=0, P1=0, P2=1, P5=1 (SCR_EN) — cac
     * chan dang la input nen chua co tac dong ra pin, tranh xung la
     * khi chuyen output. */
    esp_err_t err = tca_rmw(TCA_REG_OUT0, EXP_BIT_WAKEUP | EXP_BIT_SCR_EN,
                            EXP_BIT_VCOM_CTRL | EXP_BIT_PWRUP,
                            "chot OutputPort0: WAKEUP=1, SCR_EN=1, PWRUP=0, VCOM_CTRL=0");
    if (err != ESP_OK) {
        return err;
    }
    /* (b) P0/P1/P2 + P5 (SCR_EN) thanh output; chan con lai giu nguyen. */
    err = tca_rmw(TCA_REG_CFG0, 0, EXP_CTRL_OUT_MASK | EXP_BIT_SCR_EN,
                  "Config0: P0/P1/P2/P5 = output");
    if (err != ESP_OK) {
        return err;
    }
    /* (c) Sao NGUYEN cau hinh expander ma stock de lai khi dang tinh
     * (dump display_test 15:49 27/11): Config0=0xC0 (P0..P5 output),
     * Config1=0xE3 (P12/P13/P14 output), Output1=0x14 (P12=1, P14=1,
     * P13=0), Output0 bit3/bit4=0. Latch ghi truoc, config ghi sau
     * (tranh xung la). */
    err = tca_write(TCA_REG_OUT1, 0x14);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA #39] OutputPort1 := 0x14 (nhu stock tinh)");
    /* Chi xoa bit3; giu bit4 (P0.4 = amp loa NS4150). 02/12: xoa ca 0x18 o moi
     * panel_power_on lam tat amp ngay sau khi TTS vua bat -> doc ma khong ra tieng.
     * Stock tinh co bit4=0 chi vi luc do khong phat tieng; amp do audio_out quan ly. */
    err = tca_rmw(TCA_REG_OUT0, 0, 0x08, "[TCA #39] OutputPort0 bit3 := 0 (giu amp P0.4)");
    if (err != ESP_OK) {
        return err;
    }
    err = tca_write(TCA_REG_CFG1, 0xE3);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA #39] Config1 := 0xE3 (P12/P13/P14 output)");
    err = tca_write(TCA_REG_CFG0, 0xC0);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA #39] Config0 := 0xC0 (P0..P5 output)");
    ESP_LOGI(TAG, "expander prepare xong: WAKEUP dang cao, PWRUP/VCOM_CTRL thap");
    return ESP_OK;
}

esp_err_t panel_expander_set_amp(bool on)
{
    if (s_tca_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    return tca_rmw(TCA_REG_OUT0, on ? EXP_BIT_AMP_ENABLE : 0,
                   on ? 0 : EXP_BIT_AMP_ENABLE,
                   on ? "bat amp P0.4" : "tat amp P0.4");
}

esp_err_t panel_tps_probe_id(void)
{
    static const struct {
        uint8_t reg;
        const char *name;
    } regs[] = {
        {0x0E, "reg 0x0E (doi chieu)"},
        {TPS_REG_PG, "reg 0x0F (PG, mask 0xFA)"},
        {TPS_REG_REVID, "reg 0x10 (ung vien REVID, probe 2 thay 0x65)"},
    };
    esp_err_t first_err = ESP_OK;
    for (size_t i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
        uint8_t v = 0;
        esp_err_t err = tps_read(regs[i].reg, &v);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "[TPS] %s = 0x%02X", regs[i].name, v);
        } else {
            ESP_LOGW(TAG, "[TPS] doc reg 0x%02X loi %s", regs[i].reg,
                     esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    return first_err;
}

int panel_power_vcom_read_mv(void)
{
    uint8_t v1 = 0, v2 = 0;
    if (tps_read(TPS_REG_VCOM1, &v1) != ESP_OK ||
        tps_read(TPS_REG_VCOM2, &v2) != ESP_OK) {
        return -1;
    }
    int raw = ((v2 & 0x01) << 8) | v1; /* 9 bit, don vi 10 mV */
    return raw * 10;
}

esp_err_t panel_tps_set_vcom_mv(int mv)
{
    if (mv != PANEL_VCOM_MV_FIXED) {
        ESP_LOGW(TAG, "VCOM yeu cau %d mV bi KEP ve %d mV (ranh gioi an toan)",
                 mv, PANEL_VCOM_MV_FIXED);
        mv = PANEL_VCOM_MV_FIXED;
    }
    if (!s_power_on) {
        ESP_LOGW(TAG, "set_vcom khi panel dang OFF — bo qua");
        return ESP_ERR_INVALID_STATE;
    }
    int raw = mv / 10; /* 1200 mV -> 120 */
    /* Thu tu cua hang: VCOM2 (bit 8) truoc, VCOM1 (8 bit thap) sau. */
    esp_err_t err = tps_write(TPS_REG_VCOM2, (uint8_t)((raw >> 8) & 0x01));
    if (err != ESP_OK) {
        return err;
    }
    err = tps_write(TPS_REG_VCOM1, (uint8_t)(raw & 0xFF));
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TPS] VCOM da ghi = %d mV (raw %d)", mv, raw);
    return ESP_OK;
}

bool panel_power_is_on(void)
{
    return s_power_on;
}

uint32_t panel_power_rail_on_ms(void)
{
    if (!s_power_on) {
        return 0;
    }
    return (uint32_t)((esp_timer_get_time() - s_rail_on_since_us) / 1000);
}

esp_err_t panel_power_on(void)
{
    if (s_power_on) {
        ESP_LOGI(TAG, "power-on: rail dang ON (%lu ms), bo qua",
                 (unsigned long)panel_power_rail_on_ms());
        return ESP_OK;
    }
    ESP_LOGI(TAG, "=== POWER-ON panel (trinh tu stock) ===");
    esp_err_t err;

    /* Buoc 1 — prepare: WAKEUP=1 voi PWRUP=0, VCOM_CTRL=0; cho 50 ms. */
    err = panel_expander_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "power-on dung o prepare: %s", esp_err_to_name(err));
        goto fail;
    }
    vTaskDelay(pdMS_TO_TICKS(TPS_WAKE_SETTLE_MS));

    /* Buoc 2 — doc REVID xac nhan TPS da thuc.
     * P5: thu toi da TPS_REVID_ATTEMPTS lan, cach TPS_REVID_RETRY_MS
     * (ban cu doc 1 lan, loi la huy power_on — kem ben khi TPS thuc
     * day cham sau ngu dai). */
    uint8_t revid = 0;
    err = ESP_FAIL;
    for (int attempt = 1; attempt <= TPS_REVID_ATTEMPTS; attempt++) {
        err = tps_read(TPS_REG_REVID, &revid);
        if (err == ESP_OK) {
            break;
        }
        ESP_LOGW(TAG, "power-on: doc REVID lan %d/%d loi %s",
                 attempt, TPS_REVID_ATTEMPTS, esp_err_to_name(err));
        if (attempt < TPS_REVID_ATTEMPTS) {
            vTaskDelay(pdMS_TO_TICKS(TPS_REVID_RETRY_MS));
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "power-on dung: doc REVID loi %s sau %d lan "
                      "(TPS chua thuc?)",
                 esp_err_to_name(err), TPS_REVID_ATTEMPTS);
        goto fail;
    }
    ESP_LOGI(TAG, "[TPS] REVID (reg 0x%02X) = 0x%02X", TPS_REG_REVID, revid);

    /* P5 — chan doan lan power-on dau tien sau khi thuc: doc INT1/
     * INT2 (doc = xoa loi latch trong TPS theo datasheet, gia tri
     * log o day la gia tri TRUOC khi xoa) + dump expander de phat
     * hien POR (Config roi ve 0xFF) som. Chi doc, khong doi trinh
     * tu len nguon. */
    if (s_wake_diag_pending) {
        s_wake_diag_pending = false;
        uint8_t int1 = 0, int2 = 0;
        esp_err_t e1 = tps_read(TPS_REG_INT1, &int1);
        esp_err_t e2 = tps_read(TPS_REG_INT2, &int2);
        if (e1 == ESP_OK && e2 == ESP_OK) {
            ESP_LOGI(TAG, "P5 sau thuc: TPS INT1=0x%02X INT2=0x%02X "
                          "(da doc = da xoa latch)",
                     int1, int2);
        } else {
            ESP_LOGW(TAG, "P5 sau thuc: doc INT1/INT2 loi (%s / %s)",
                     esp_err_to_name(e1), esp_err_to_name(e2));
        }
        panel_expander_dump("P5 sau thuc");
    }

    /* Buoc 3 — thu tu len nguon cac rail. */
    err = tps_write_verify(TPS_REG_UPSEQ0, TPS_UPSEQ0_VALUE, "UPSEQ0");
    if (err != ESP_OK) {
        goto fail;
    }
    err = tps_write_verify(TPS_REG_UPSEQ1, TPS_UPSEQ1_VALUE, "UPSEQ1");
    if (err != ESP_OK) {
        goto fail;
    }

    /* Buoc 4 — nang PWRUP + VCOM_CTRL CUNG LUC (mot lan ghi port 0). */
    err = tca_rmw(TCA_REG_OUT0, EXP_BIT_PWRUP | EXP_BIT_VCOM_CTRL, 0,
                  "nang PWRUP + VCOM_CTRL cung luc");
    if (err != ESP_OK) {
        goto fail;
    }
    s_rail_on_since_us = esp_timer_get_time();

    /* Buoc 5 — cho PWR_GOOD (expander P7 = 1), poll 5 ms, timeout
     * PWR_GOOD_TIMEOUT_MS (1000 ms o ban tich hop GĐ2). */
    bool pwr_good = false;
    for (int waited = 0; waited < PWR_GOOD_TIMEOUT_MS;
         waited += POLL_STEP_MS) {
        uint8_t in0 = 0;
        if (tca_read(TCA_REG_IN0, &in0) == ESP_OK &&
            (in0 & EXP_BIT_PWR_GOOD)) {
            pwr_good = true;
            ESP_LOGI(TAG, "PWR_GOOD = 1 sau ~%d ms (InputPort0 = 0x%02X)",
                     waited, in0);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_STEP_MS));
    }
    if (!pwr_good) {
        ESP_LOGE(TAG, "power-on dung: het %d ms van chua co PWR_GOOD",
                 PWR_GOOD_TIMEOUT_MS);
        err = ESP_ERR_TIMEOUT;
        goto fail;
    }

    /* Buoc 6 — bat ca 6 rail. */
    err = tps_write_verify(TPS_REG_ENABLE, TPS_ENABLE_ALL_RAILS, "ENABLE");
    if (err != ESP_OK) {
        goto fail;
    }

    /* Buoc 7 — ghi VCOM SAU ENABLE (VCOM2 truoc, VCOM1 sau). Tam thoi
     * set trang thai de panel_tps_set_vcom_mv chap nhan ghi. */
    s_power_on = true;
    err = panel_tps_set_vcom_mv(PANEL_VCOM_MV_FIXED);
    if (err != ESP_OK) {
        goto fail;
    }
    int mv_back = panel_power_vcom_read_mv();
    ESP_LOGI(TAG, "[TPS] VCOM doc lai = %d mV (ky vong %d mV)", mv_back,
             PANEL_VCOM_MV_FIXED);

    /* Buoc 8 — cho PG dat (pg & 0xFA) == 0xFA, poll 5 ms, timeout 200 ms. */
    bool pg_ok = false;
    for (int waited = 0; waited < PG_TIMEOUT_MS; waited += POLL_STEP_MS) {
        uint8_t pg = 0;
        if (tps_read(TPS_REG_PG, &pg) == ESP_OK &&
            (pg & TPS_PG_MASK) == TPS_PG_MASK) {
            pg_ok = true;
            ESP_LOGI(TAG, "PG dat (reg 0x%02X = 0x%02X) sau ~%d ms",
                     TPS_REG_PG, pg, waited);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(POLL_STEP_MS));
    }
    if (!pg_ok) {
        ESP_LOGE(TAG, "power-on dung: het %d ms PG van chua dat mask 0x%02X",
                 PG_TIMEOUT_MS, TPS_PG_MASK);
        err = ESP_ERR_TIMEOUT;
        goto fail;
    }

    ESP_LOGI(TAG, "=== POWER-ON thanh cong (VCOM = %d mV) ===",
             PANEL_VCOM_MV_FIXED);
    return ESP_OK;

fail:
    ESP_LOGE(TAG, "power-on THAT BAI (%s) — tat rail ngay", esp_err_to_name(err));
    panel_power_off();
    return err;
}

esp_err_t panel_power_diag_dump(const char *label)
{
    /* Dump TOAN BO dai thanh ghi TPS 0x00..0x10 (port tu panel_tps_dump
     * cua display_test GĐ1). LUU Y: doc INT1 (0x07) / INT2 (0x08) se
     * XOA co loi da latch trong TPS (co che clear-on-read cua hang) —
     * gia tri log o day la gia tri TRUOC khi xoa, chinh la bang chung. */
    static const char *const tps_names[0x11] = {
        "TMST1",  "ENABLE",   "VADJ",    "VCOM1",   "VCOM2",
        "INT_EN1", "INT_EN2", "INT1",    "INT2",    "UPSEQ0",
        "UPSEQ1",  "DWNSEQ0", "DWNSEQ1", "TMST2",   "reg0E?",
        "PG",      "REVID",
    };
    static const struct {
        uint8_t reg;
        const char *name;
    } tca_regs[] = {
        {TCA_REG_IN0, "IN0"},  {TCA_REG_IN1, "IN1"},
        {TCA_REG_OUT0, "OUT0"}, {TCA_REG_CFG0, "CFG0"},
        {TCA_REG_OUT1, "OUT1"}, {TCA_REG_CFG1, "CFG1"},
    };
    esp_err_t first_err = ESP_OK;
    for (uint8_t reg = 0x00; reg <= 0x10; reg++) {
        uint8_t v = 0;
        esp_err_t err = tps_read(reg, &v);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "DIAG[%s] TPS reg 0x%02X (%s) = 0x%02X", label,
                     reg, tps_names[reg], v);
        } else {
            ESP_LOGW(TAG, "DIAG[%s] TPS reg 0x%02X (%s) loi %s", label,
                     reg, tps_names[reg], esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    for (size_t i = 0; i < sizeof(tca_regs) / sizeof(tca_regs[0]); i++) {
        uint8_t v = 0;
        esp_err_t err = tca_read(tca_regs[i].reg, &v);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "DIAG[%s] TCA %s (reg 0x%02X) = 0x%02X", label,
                     tca_regs[i].name, tca_regs[i].reg, v);
        } else {
            ESP_LOGW(TAG, "DIAG[%s] TCA %s (reg 0x%02X) loi %s", label,
                     tca_regs[i].name, tca_regs[i].reg,
                     esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    return first_err;
}

/* Hoi sinh TPS65185 theo datasheet SLVSAQ8G (vong 2, 28/11): loi
 * latch (TSD/UVLO/VB_UV/VN_UV/VCOMF) khoa rail cho toi khi INT1/INT2
 * duoc DOC hoac WAKEUP duoc toggle; va WAKEUP chi duoc ha SAU khi
 * DWNSEQ + xa dien chu dong ~100 ms chay xong (panel_power_off thuong
 * chi cho 5 ms). Trinh tu: prepare (WAKEUP=1, PWRUP/VCOM_CTRL=0) ->
 * cho settle -> dump Q-A (doc INT tai day = xoa latch) -> cho 300 ms
 * xa dien -> ha WAKEUP giu 50 ms (TPS ve SLEEP, reset toan bo thanh
 * ghi) -> prepare lai -> settle -> dump Q-B (INT phai ve 0). Khong
 * bat rail o day — caller goi panel_power_on() sau. */
esp_err_t panel_power_diag_recovery(void)
{
    esp_err_t err = panel_expander_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DIAG Q: prepare #1 loi %s", esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(TPS_WAKE_SETTLE_MS));
    panel_power_diag_dump("Q-A");

    /* PWRUP + VCOM_CTRL da o muc 0 trong latch cua prepare. Cho du
     * DWNSEQ (~81 ms) + cua so xa dien 100 ms roi moi ha WAKEUP. */
    vTaskDelay(pdMS_TO_TICKS(300));
    err = tca_rmw(TCA_REG_OUT0, 0, EXP_BIT_WAKEUP,
                  "Q: ha WAKEUP (TPS SLEEP reset)");
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DIAG Q: ha WAKEUP loi %s", esp_err_to_name(err));
        return err;
    }
    s_power_on = false;
    s_rail_on_since_us = 0;
    vTaskDelay(pdMS_TO_TICKS(50));

    err = panel_expander_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "DIAG Q: prepare #2 loi %s", esp_err_to_name(err));
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(TPS_WAKE_SETTLE_MS));
    panel_power_diag_dump("Q-B");
    return ESP_OK;
}

esp_err_t panel_power_off(void)
{
    ESP_LOGI(TAG, "power-off: ha VCOM_CTRL + PWRUP truoc, roi WAKEUP");
    esp_err_t first_err = ESP_OK;

    /* P3 (lan panel-fix, doi chieu muc #9): ep XOE (GPIO18) + MODE
     * (GPIO19) xuong 0 bang GPIO truc tiep va cho >= 12 us TRUOC
     * khi cat rail. Ban cu dua vao epdiy tu ha hai chan nay tren
     * duong update THANH CONG — duong loi/timeout va cac caller goi
     * thang power_off (powerman, main) co the bo qua. Lam o dau ham
     * nay thi moi duong tat deu duoc bao phu. */
    gpio_set_level(PANEL_PIN_XOE, 0);
    gpio_set_level(PANEL_PIN_MODE, 0);
    esp_rom_delay_us(PANEL_XOE_LOW_US);

    /* Ha VCOM_CTRL + PWRUP cung luc (WAKEUP van giu cao trong luc nay). */
    esp_err_t err = tca_rmw(TCA_REG_OUT0, 0,
                            EXP_BIT_VCOM_CTRL | EXP_BIT_PWRUP,
                            "ha VCOM_CTRL + PWRUP");
    if (err != ESP_OK && first_err == ESP_OK) {
        first_err = err;
    }
    vTaskDelay(pdMS_TO_TICKS(5));
    /* Sau do ha WAKEUP — TPS ve sleep. */
    err = tca_rmw(TCA_REG_OUT0, 0, EXP_BIT_WAKEUP, "ha WAKEUP (TPS sleep)");
    if (err != ESP_OK && first_err == ESP_OK) {
        first_err = err;
    }
    s_power_on = false;
    s_rail_on_since_us = 0;
    if (first_err == ESP_OK) {
        ESP_LOGI(TAG, "power-off xong — panel da tat han");
    } else {
        ESP_LOGW(TAG, "power-off co loi %s (trang thai noi bo da ve OFF)",
                 esp_err_to_name(first_err));
    }
    return first_err;
}

/* ------------------------------------------------------------------ */
/* P1/P2 (lan panel-fix) — quan ly rail + expander cho thoi gian ngu  */
/* ------------------------------------------------------------------ */

esp_err_t panel_power_sleep_cut_rails(void)
{
    /* Thu tu cat theo co che tham chieu: SCR_EN (P0.5) -> 0 TRUOC,
     * VOUT (P1.4) -> 0 SAU. Ca hai ghi qua RMW nhu moi thao tac
     * expander khac trong file nay. */
    esp_err_t err = tca_rmw(TCA_REG_OUT0, 0, EXP_BIT_SCR_EN,
                            "P1 ngu: ha SCR_EN (P0.5) = 0");
    if (err != ESP_OK) {
        return err;
    }
    err = tca_rmw(TCA_REG_OUT1, 0, EXP1_BIT_VOUT,
                  "P1 ngu: ha VOUT (P1.4) = 0");
    if (err != ESP_OK) {
        return err;
    }
    s_rails_cut = true;
    ESP_LOGI(TAG, "P1: da cat SCR_EN + VOUT — panel xuong dien han "
                  "cho thoi gian tat man/ngu");
    return ESP_OK;
}

esp_err_t panel_power_sleep_restore_rails(void)
{
    if (!s_rails_cut) {
        return ESP_OK;
    }
    /* Thu tu khoi phuc NGUOC luc cat: VOUT (P1.4) -> 1 TRUOC,
     * SCR_EN (P0.5) -> 1 SAU. */
    esp_err_t err = tca_rmw(TCA_REG_OUT1, EXP1_BIT_VOUT, 0,
                            "P1 thuc: nang VOUT (P1.4) = 1");
    if (err != ESP_OK) {
        return err;
    }
    err = tca_rmw(TCA_REG_OUT0, EXP_BIT_SCR_EN, 0,
                  "P1 thuc: nang SCR_EN (P0.5) = 1");
    if (err != ESP_OK) {
        return err;
    }
    s_rails_cut = false;
    /* P5: power_on ke tiep doc INT1/INT2 + dump expander. */
    s_wake_diag_pending = true;
    ESP_LOGI(TAG, "P1: da khoi phuc VOUT -> SCR_EN — san sang present");
    return ESP_OK;
}

esp_err_t panel_expander_sleep_prepare(void)
{
    /* Xem panel_power.h ve y nghia tung buoc. Dung ghi TUYET DOI
     * (khong RMW) cho Config va cac latch da tinh du gia tri dich,
     * dung doc-sua-ghi cho hai latch can giu bit hien tai. Dung o
     * loi dau tien va tra loi — trang thai chuan se duoc
     * panel_expander_prepare() khoi phuc o present dau sau boot. */
    uint8_t out = 0;
    esp_err_t err = tca_read(TCA_REG_OUT0, &out);
    if (err != ESP_OK) {
        return err;
    }
    err = tca_write(TCA_REG_OUT0, (uint8_t)(out & 0x38));
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA P2] OutputPort0 := 0x%02X (giu bits 3..5, "
                  "zero bits dieu khien TPS)", (unsigned)(out & 0x38));
    err = tca_write(TCA_REG_CFG0, 0x00);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA P2] Config0 := 0x00 (ca port 0 thanh output)");

    err = tca_read(TCA_REG_OUT1, &out);
    if (err != ESP_OK) {
        return err;
    }
    uint8_t out1_sleep = (uint8_t)((out & 0x14) | 0x83);
    err = tca_write(TCA_REG_OUT1, out1_sleep);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA P2] OutputPort1 := 0x%02X (giu P1.2/P1.4, "
                  "latch P1.0/P1.1/P1.7 = 1)", (unsigned)out1_sleep);
    err = tca_write(TCA_REG_CFG1, 0x00);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA P2] Config1 := 0x00 (ca port 1 thanh output)");

    /* Doi P1.7/POWER thanh input TRUOC khi doc InputPort (vendor v2.0.74):
     * doi huong output->input co the tao canh gia INT tren TCA9555, nen
     * phai doc InputPort sau khi doi huong moi xoa sach duoc INT. */
    err = tca_write(TCA_REG_CFG1, 0x80);
    if (err != ESP_OK) {
        return err;
    }
    vTaskDelay(pdMS_TO_TICKS(10));

    /* Doc ca hai InputPort de xa INT dang treo (INT chi nha khi
     * input duoc doc) — powerman se kiem tra lai muc GPIO2 sau. */
    uint8_t in = 0;
    err = tca_read(TCA_REG_IN0, &in);
    if (err != ESP_OK) {
        return err;
    }
    err = tca_read(TCA_REG_IN1, &in);
    if (err != ESP_OK) {
        return err;
    }
    ESP_LOGI(TAG, "[TCA P2] Config1 := 0x80 (chi P1.7/POWER la input) "
                  "— expander o trang thai ngu xac dinh");
    return ESP_OK;
}
