/*
 * tca9555_keys.c — xem tca9555_keys.h ve pham vi va ranh gioi an toan.
 * Thanh ghi TCA9555: Input 0x00/0x01, Output 0x02/0x03,
 * Polarity 0x04/0x05, Config 0x06/0x07 (bit=1 la input).
 */
#include "tca9555_keys.h"

#include <stdatomic.h>

#include "button_classifier.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "metalio_4plus.h"

static const char *TAG = "tca_keys";

/* Dia chi da chot bang probe 1 tren may that (board header con ghi
 * TODO_VERIFY nen khai bao cuc bo nhu probe2/panel_power). */
#define EXP_I2C_ADDR 0x20

#define TCA_REG_IN0  0x00
#define TCA_REG_IN1  0x01
#define TCA_REG_OUT0 0x02
#define TCA_REG_OUT1 0x03
#define TCA_REG_POL0 0x04
#define TCA_REG_POL1 0x05
#define TCA_REG_CFG0 0x06
#define TCA_REG_CFG1 0x07

/* Bit nut tren port 1 (quy uoc Pxy cua board header: P10 = port 1
 * bit 0, P11 = port 1 bit 1, P17 = port 1 bit 7). */
#define KEY_BIT_VOL_UP 0x01
#define KEY_BIT_VOL_DN 0x02
#define KEY_BIT_POWER  0x80
#define KEY_BITS_PORT1 (KEY_BIT_VOL_UP | KEY_BIT_VOL_DN | KEY_BIT_POWER)

/*
 * GIA DINH CUC TINH (chua chot — xem header): 1 = nhan khi bit = 0
 * (active-low, pull-up). Phim AI/GPIO61 dung cung gia dinh nay
 * (ESP32 boot button chuan la active-low).
 */
#define KEYS_ACTIVE_LOW 1

#define SCAN_PERIOD_MS 10  /* nhip poll du phong + nhip khang rung */
#define DEBOUNCE_MS    10  /* muc dien phai on dinh >= 10 ms moi nhan */
#define KEYS_STACK     4096
#define KEYS_PRIO      5
#define I2C_TIMEOUT_MS 100

static i2c_master_dev_handle_t s_dev;
static TaskHandle_t s_scan_task;
static volatile uint16_t s_last_raw = 0xFFFF;
static atomic_bool s_pause_req = false;
static atomic_bool s_paused_ack = false;

/* ------------------------------------------------------------------ */
/* Helpers I2C (phong cach probe2/panel_power: repeated-start)         */
/* ------------------------------------------------------------------ */
static esp_err_t reg_read(uint8_t reg, uint8_t *val)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1,
                                       I2C_TIMEOUT_MS);
}

static esp_err_t reg_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

/* Doc-sua-ghi 1 thanh ghi; log gia tri truoc/sau nhu panel_power. */
static esp_err_t reg_rmw(uint8_t reg, uint8_t set_mask, uint8_t clear_mask,
                         const char *what)
{
    uint8_t old_v = 0;
    esp_err_t err = reg_read(reg, &old_v);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s: doc reg 0x%02X loi %s", what, reg,
                 esp_err_to_name(err));
        return err;
    }
    uint8_t new_v = (uint8_t)((old_v | set_mask) & ~clear_mask);
    if (new_v == old_v) {
        ESP_LOGI(TAG, "%s: reg 0x%02X da la 0x%02X, khong can ghi", what,
                 reg, old_v);
        return ESP_OK;
    }
    err = reg_write(reg, new_v);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "%s: ghi reg 0x%02X loi %s", what, reg,
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "%s: reg 0x%02X 0x%02X -> 0x%02X", what, reg, old_v,
             new_v);
    return ESP_OK;
}

static void exp_isr(void *arg)
{
    (void)arg;
    BaseType_t higher_woken = pdFALSE;
    if (s_scan_task != NULL) {
        vTaskNotifyGiveFromISR(s_scan_task, &higher_woken);
    }
    if (higher_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

/* ------------------------------------------------------------------ */
/* Khang rung + phat hien canh                                         */
/* ------------------------------------------------------------------ */
typedef struct {
    input_button_t btn;
    const char *label;
    bool stable;          /* muc dien da chot (0/1 tho) */
    bool candidate;       /* muc dien dang cho on dinh */
    TickType_t cand_since;
    bool initialized;
} key_signal_t;

static bool level_to_pressed(bool level_high)
{
#if KEYS_ACTIVE_LOW
    return !level_high;
#else
    return level_high;
#endif
}

/*
 * Dua mot mau muc dien moi vao bo khang rung; khi muc chot thay doi
 * thi day su kien tho sang classifier va log doi chieu cuc tinh.
 */
static void signal_feed(key_signal_t *sig, bool level_high, TickType_t now)
{
    if (!sig->initialized) {
        sig->stable = level_high;
        sig->candidate = level_high;
        sig->cand_since = now;
        sig->initialized = true;
        ESP_LOGI(TAG, "nut %s: muc tho ban dau = %d (%s theo gia dinh "
                      "active-%s)",
                 sig->label, level_high ? 1 : 0,
                 level_to_pressed(level_high) ? "DANG NHAN" : "dang tha",
                 KEYS_ACTIVE_LOW ? "low" : "high");
        return;
    }
    if (level_high != sig->candidate) {
        sig->candidate = level_high;
        sig->cand_since = now;
    }
    if (sig->candidate != sig->stable &&
        (now - sig->cand_since) >= pdMS_TO_TICKS(DEBOUNCE_MS)) {
        sig->stable = sig->candidate;
        bool pressed = level_to_pressed(sig->stable);
        ESP_LOGI(TAG, "nut %s: canh tho -> muc %d (%s)", sig->label,
                 sig->stable ? 1 : 0, pressed ? "NHAN" : "THA");
        button_classifier_push_raw(sig->btn, pressed);
    }
}

/* ------------------------------------------------------------------ */
/* Task quet                                                           */
/* ------------------------------------------------------------------ */
static void scan_task(void *arg)
{
    (void)arg;
    key_signal_t sig_vol_up = {.btn = INPUT_BTN_VOL_UP, .label = "VOL+ (P10)"};
    key_signal_t sig_vol_dn = {.btn = INPUT_BTN_VOL_DN, .label = "VOL- (P11)"};
    key_signal_t sig_power = {.btn = INPUT_BTN_POWER, .label = "POWER (P17)"};
    key_signal_t sig_ai = {.btn = INPUT_BTN_AI, .label = "AI (GPIO61)"};
    uint16_t last_logged_raw = 0xFFFF;

    while (true) {
        if (atomic_load(&s_pause_req)) {
            atomic_store(&s_paused_ack, true);
            vTaskDelay(pdMS_TO_TICKS(SCAN_PERIOD_MS));
            continue;
        }
        atomic_store(&s_paused_ack, false);
        /* INT la duong nhanh; het 10 ms khong co ngat thi tu poll. */
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(SCAN_PERIOD_MS));
        if (atomic_load(&s_pause_req)) {
            atomic_store(&s_paused_ack, true);
            continue;
        }
        TickType_t now = xTaskGetTickCount();

        uint8_t in0 = 0, in1 = 0;
        esp_err_t err0 = reg_read(TCA_REG_IN0, &in0);
        esp_err_t err1 = reg_read(TCA_REG_IN1, &in1);
        if (err0 == ESP_OK && err1 == ESP_OK) {
            uint16_t raw = (uint16_t)(in0 | ((uint16_t)in1 << 8));
            s_last_raw = raw;
            if (raw != last_logged_raw) {
                ESP_LOGI(TAG, "raw doi: InputPort0 = 0x%02X, "
                              "InputPort1 = 0x%02X (VOL+=%d VOL-=%d "
                              "POWER=%d, bit tho chua doi cuc tinh)",
                         in0, in1, (in1 & KEY_BIT_VOL_UP) ? 1 : 0,
                         (in1 & KEY_BIT_VOL_DN) ? 1 : 0,
                         (in1 & KEY_BIT_POWER) ? 1 : 0);
                last_logged_raw = raw;
            }
            signal_feed(&sig_vol_up, (in1 & KEY_BIT_VOL_UP) != 0, now);
            signal_feed(&sig_vol_dn, (in1 & KEY_BIT_VOL_DN) != 0, now);
            signal_feed(&sig_power, (in1 & KEY_BIT_POWER) != 0, now);
        } else {
            ESP_LOGW(TAG, "doc InputPort loi (%s / %s) — bo qua nhip nay",
                     esp_err_to_name(err0), esp_err_to_name(err1));
        }

        /* Phim AI noi thang GPIO61 — quet cung nhip, cung bo khang
         * rung. (Hang so chan giu ten BOARD_BUTTON_BOOT_GPIO cua
         * board header: do la ten chan theo log stock.) */
        bool ai_level = gpio_get_level(BOARD_BUTTON_BOOT_GPIO) != 0;
        signal_feed(&sig_ai, ai_level, now);
    }
}

/* ------------------------------------------------------------------ */
/* Init                                                                */
/* ------------------------------------------------------------------ */
static esp_err_t dump_state(const char *label)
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
        esp_err_t err = reg_read(regs[i].reg, &v);
        if (err == ESP_OK) {
            ESP_LOGI(TAG, "[%s] %s (reg 0x%02X) = 0x%02X", label,
                     regs[i].name, regs[i].reg, v);
        } else {
            ESP_LOGW(TAG, "[%s] doc %s loi %s", label, regs[i].name,
                     esp_err_to_name(err));
            if (first_err == ESP_OK) {
                first_err = err;
            }
        }
    }
    return first_err;
}

esp_err_t tca9555_keys_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = EXP_I2C_ADDR,
        .scl_speed_hz = BOARD_I2C_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X loi %s", EXP_I2C_ADDR,
                 esp_err_to_name(err));
        return err;
    }

    err = dump_state("hien-trang");
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "khong doc duoc expander — dung khoi tao nut");
        return err;
    }

    /* CHI 3 bit nut cua port 1 thanh input; moi bit khac giu nguyen
     * (port 0 khong dung vao — panel_power so huu). */
    err = reg_rmw(TCA_REG_CFG1, KEY_BITS_PORT1, 0,
                  "Config1: VOL+/VOL-/POWER = input");
    if (err != ESP_OK) {
        return err;
    }

    /* Phim AI = GPIO61: input + pull-up (active-low theo chuan
     * ESP32). */
    gpio_config_t boot_cfg = {
        .pin_bit_mask = 1ULL << BOARD_BUTTON_BOOT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&boot_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config phim AI loi %s", esp_err_to_name(err));
        return err;
    }

    /* INT cua expander = GPIO2: input + pull-up, ngat canh xuong
     * (TCA9555 INT la open-drain active-low). */
    gpio_config_t int_cfg = {
        .pin_bit_mask = 1ULL << BOARD_EXPANDER_INT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    err = gpio_config(&int_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config TCA_INT loi %s", esp_err_to_name(err));
        return err;
    }

    /* Stack o PSRAM (lan RAM 30/11): task chi poll I2C + nhan notify
     * — khong DMA tu stack, khong ngu canh ngat; cung tien le task
     * "storage" cua library.c. Giai phong KEYS_STACK byte RAM noi
     * thuong truc. */
    BaseType_t ok = xTaskCreateWithCaps(scan_task, "tca_keys",
                                        KEYS_STACK, NULL, KEYS_PRIO,
                                        &s_scan_task,
                                        MALLOC_CAP_SPIRAM |
                                            MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    err = gpio_isr_handler_add(BOARD_EXPANDER_INT_GPIO, exp_isr, NULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "gpio_isr_handler_add TCA_INT loi %s — van chay "
                      "bang poll %d ms",
                 esp_err_to_name(err), SCAN_PERIOD_MS);
    }
    ESP_LOGI(TAG, "san sang: INT GPIO%d + poll %d ms, khang rung %d ms, "
                  "gia dinh cuc tinh active-%s",
             BOARD_EXPANDER_INT_GPIO, SCAN_PERIOD_MS, DEBOUNCE_MS,
             KEYS_ACTIVE_LOW ? "low" : "high");
    return ESP_OK;
}

uint16_t tca9555_keys_last_raw(void)
{
    return s_last_raw;
}

esp_err_t tca9555_keys_read_inputs(uint8_t *port0, uint8_t *port1)
{
    if (s_dev == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t in0 = 0, in1 = 0;
    esp_err_t err = reg_read(TCA_REG_IN0, &in0);
    if (err == ESP_OK) {
        err = reg_read(TCA_REG_IN1, &in1);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "read_inputs loi %s", esp_err_to_name(err));
        return err;
    }
    s_last_raw = (uint16_t)(in0 | ((uint16_t)in1 << 8));
    if (port0 != NULL) {
        *port0 = in0;
    }
    if (port1 != NULL) {
        *port1 = in1;
    }
    return ESP_OK;
}

void tca9555_keys_suspend_for_sleep(void)
{
    if (s_scan_task == NULL) {
        return;
    }
    (void)gpio_intr_disable(BOARD_EXPANDER_INT_GPIO);
    atomic_store(&s_paused_ack, false);
    atomic_store(&s_pause_req, true);
    xTaskNotifyGive(s_scan_task);
    for (int i = 0; i < 50 && !atomic_load(&s_paused_ack); i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (!atomic_load(&s_paused_ack)) {
        ESP_LOGW(TAG, "suspend_for_sleep: het thoi gian cho scan_task dung");
    }
}

void tca9555_keys_resume_from_sleep(void)
{
    if (s_scan_task == NULL) {
        return;
    }
    gpio_config_t int_cfg = {
        .pin_bit_mask = 1ULL << BOARD_EXPANDER_INT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    (void)gpio_config(&int_cfg);
    (void)gpio_intr_enable(BOARD_EXPANDER_INT_GPIO);
    atomic_store(&s_paused_ack, false);
    atomic_store(&s_pause_req, false);
    xTaskNotifyGive(s_scan_task);
}
