/*
 * metalio_board.c — Board definition Metalio E-Ink 4 Plus cho EPDiy.
 *
 * Anh xa chan LCD da chot bang 2 nguon doc lap (PANEL-DESIGN.md muc 2):
 *   data D0..D7 = GPIO 8..15, clock = 16, ckv = 40, start_pulse = 4,
 *   leh = 17, stv = 35; XOE = GPIO18, MODE = GPIO19 (GPIO truc tiep).
 * Timing epd_lcd_init theo gia thuyet trong PANEL-DESIGN: stock goi
 * epd_lcd_init voi cac truong (60, 4, 9, bus_width=8, 10, 0). Ban fork
 * cua stock co 2 truong phu (dummy_clocks_after_data=10,
 * white_border_pixels=0) ma LcdEpdConfig_t cua EPDiy UPSTREAM khong
 * co — ban nay chi nap 4 truong upstream co: pixel_clock=20 MHz,
 * ckv_high_time=60, line_front_porch=4, le_high_time=9, bus_width=8.
 * (Tu quyet do khac biet upstream/fork — da ghi trong bao cao.)
 */
#include "metalio_board.h"

#include "driver/gpio.h"
#include "epdiy.h" /* epd_get_display */
#include "esp_log.h"
#include "metalio_4plus.h"
#include "metalio_waveform.h"
#include "output_lcd/lcd_driver.h"
#include "panel_power.h"

static const char *TAG = "metalio_board";

/* Chan dieu khien truc tiep (PANEL-DESIGN muc 2). */
#define PIN_XOE  18 /* ep_output_enable */
#define PIN_MODE 19 /* ep_mode */
#define PIN_UNK37 37 /* chua ro chuc nang — giu input + pull-down, xem duoi */

/* ------------------------------------------------------------------ */
/* Callbacks                                                           */
/* ------------------------------------------------------------------ */

static void board_init(uint32_t epd_row_width, const EpdInitConfig *init_config)
{
    (void)epd_row_width;
    (void)init_config;

    /* XOE + MODE: output, muc 0 ban dau. */
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << PIN_XOE) | (1ULL << PIN_MODE),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out_cfg));
    gpio_set_level(PIN_XOE, 0);
    gpio_set_level(PIN_MODE, 0);

    /*
     * GPIO37: nam trong nhom chan EPD cua stock (duoc keo xuong 0 luc
     * init o ban tham chieu) nhung CHUA RO chuc nang (PANEL-DESIGN
     * muc 8 #6). Tu quyet an toan: chi dat input + pull-down (xap xi
     * muc 0 ma khong chu dong lai chan chua biet), khong toggle.
     * GPIO3 (word ngoai struct bus cua stock) — khong dung vao.
     */
    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << PIN_UNK37),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in_cfg));

    const EpdDisplay_t *display = epd_get_display();
    LcdEpdConfig_t config = {
        .pixel_clock = display->bus_speed * 1000 * 1000, /* 20 MHz */
        .ckv_high_time = 60,                             /* gia thuyet stock */
        .line_front_porch = 4,                           /* gia thuyet stock */
        .le_high_time = 9,                               /* gia thuyet stock */
        .bus_width = display->bus_width,                 /* 8 */
        .bus = {
            /* stock dien data[8..15] = 15 (khong dung voi bus 8-bit) */
            .data = {8, 9, 10, 11, 12, 13, 14, 15,
                     15, 15, 15, 15, 15, 15, 15, 15},
            .clock = 16,
            .ckv = 40,
            .start_pulse = 4,
            .leh = 17,
            .stv = 35,
        },
    };
    ESP_LOGI(TAG,
             "epd_lcd_init: pixel_clock=%d Hz ckv_high_time=60 "
             "line_front_porch=4 le_high_time=9 bus_width=8 "
             "(anh xa gia thuyet stock 60/4/9/10/0 — 2 truong fork-only "
             "dummy_clocks_after_data=10, white_border_pixels=0 khong "
             "co trong LcdEpdConfig_t upstream nen bo qua)",
             (int)config.pixel_clock);
    ESP_LOGI(TAG,
             "bus: data=GPIO8..15 clock=GPIO16 ckv=GPIO40 "
             "start_pulse=GPIO4 leh=GPIO17 stv=GPIO35; XOE=GPIO18 "
             "MODE=GPIO19 (GPIO truc tiep)");
    /*
     * Do phan giai native truyen vao epd_lcd_init: dung 1216x684.
     * Luu y: dong log "using resolution 304x688" cua epdiy KHONG phai
     * width/height bi doc sai — do la don vi truyen cua LCD peripheral:
     * lcd_res_h = width/4 (moi transfer 8-bit mang 4 pixel x 2-bit
     * du lieu dieu khien) = 304, display_lines = height lam tron len
     * boi cua 8 = 688 (assign_lcd_parameters_from_config trong
     * lcd_driver.c cua upstream, hanh vi giong tren ESP32-S3).
     */
    ESP_LOGI(TAG, "epd_lcd_init voi display native: %dx%d",
             display->width, display->height);
    epd_lcd_init(&config, display->width, display->height);
}

static void board_deinit(void)
{
    epd_lcd_deinit();
    gpio_set_level(PIN_XOE, 0);
    gpio_set_level(PIN_MODE, 0);
}

static void board_set_ctrl(epd_ctrl_state_t *state,
                           const epd_ctrl_state_t *const mask)
{
    /* Tren duong LCD: latch/sth/stv do LCD engine xu ly; chi XOE va
     * MODE la GPIO that (PANEL-DESIGN muc 7). */
    if (mask->ep_output_enable) {
        gpio_set_level(PIN_XOE, state->ep_output_enable ? 1 : 0);
    }
    if (mask->ep_mode) {
        gpio_set_level(PIN_MODE, state->ep_mode ? 1 : 0);
    }
}

static void board_poweron(epd_ctrl_state_t *state)
{
    (void)state;
    esp_err_t err = panel_power_on();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "board poweron loi %s", esp_err_to_name(err));
    }
}

static void board_poweroff(epd_ctrl_state_t *state)
{
    (void)state;
    esp_err_t err = panel_power_off();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "board poweroff loi %s", esp_err_to_name(err));
    }
}

static void board_measure_vcom(epd_ctrl_state_t *state)
{
    (void)state;
    /* Stock khong do VCOM that (dung fallback 1200 mV) — khong cai dat. */
    ESP_LOGW(TAG, "measure_vcom: khong cai dat — VCOM co dinh %d mV",
             BOARD_PANEL_VCOM_MV);
}

static void board_set_vcom(int vcom_mv)
{
    esp_err_t err = panel_tps_set_vcom_mv(vcom_mv);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_vcom(%d) loi %s", vcom_mv, esp_err_to_name(err));
    }
}

static float board_get_temperature(void)
{
    /* Giong stock: tra hang 25.0 C (PANEL-DESIGN muc 7). */
    return 25.0f;
}

/* ------------------------------------------------------------------ */
/* Dinh nghia tinh                                                     */
/* ------------------------------------------------------------------ */

const EpdBoardDefinition metalio_epd_board = {
    .init = board_init,
    .deinit = board_deinit,
    .set_ctrl = board_set_ctrl,
    .poweron = board_poweron,
    .measure_vcom = board_measure_vcom,
    .poweroff = board_poweroff,
    .set_vcom = board_set_vcom,
    .get_temperature = board_get_temperature,
    .gpio_set_direction = NULL,
    .gpio_read = NULL,
    .gpio_write = NULL,
};

const EpdDisplay_t metalio_display = {
    .width = BOARD_PANEL_WIDTH,   /* 1216 */
    .height = BOARD_PANEL_HEIGHT, /* 684 */
    .bus_width = 8,  /* stock EpdDisplay_t: bus_width = 8 */
    .bus_speed = 20, /* stock EpdDisplay_t: bus_speed = 20 (MHz) */
    .default_waveform = &metalio_stock_waveform,
    .display_type = DISPLAY_TYPE_GENERIC, /* = 0, khop truong cuoi cua stock */
};
