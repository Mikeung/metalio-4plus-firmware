/*
 * frontlight.c — Xem frontlight.h. LEDC low-speed, 2 kenh cool/warm,
 * PWM 20 kHz (tan so theo boot log stock).
 *
 * Do phan giai duty: 10 bit (1024 muc), KHONG dung 12 bit nhu du dinh ban
 * dau. Ly do (da chung tren may that, log GD1): tren esp32s31 bo chia LEDC
 * tinh div = (clk_nguon << 8) / (freq * 2^res) va chi hop le khi phan
 * nguyen >= 1, tuc div > 255 (LEDC_LL_FRACTIONAL_BITS = 8, xem
 * esp_hal_ledc/esp32s31/include/hal/ledc_ll.h va ledc_calculate_divisor
 * trong esp_driver_ledc/src/ledc.c). Voi clk nguon 80 MHz:
 *   12 bit @ 20 kHz -> div = 250 -> ledc_timer_config tra ESP_FAIL.
 *   10 bit @ 20 kHz -> div = 1000 (phan nguyen 3) -> dat thoai mai.
 * Giu nguyen 20 kHz va 1024 muc duty la qua du cho 100 nac thanh truot.
 */
#include "frontlight.h"
#include "esp_log.h"
#include "driver/ledc.h"
#include "metalio_4plus.h"

static const char *TAG = "frontlight";

#define FL_TIMER        LEDC_TIMER_0
#define FL_MODE         LEDC_LOW_SPEED_MODE
#define FL_CH_COOL      LEDC_CHANNEL_0
#define FL_CH_WARM      LEDC_CHANNEL_1
#define FL_RES_BITS     LEDC_TIMER_10_BIT
/* Gia tri enum LEDC_TIMER_x_BIT dung bang so bit; duty max cong bo ra
 * frontlight.h (FRONTLIGHT_DUTY_MAX) phai khop do phan giai cau hinh o
 * tren — static assert bat ngay khi lech. */
#define FL_DUTY_MAX     FRONTLIGHT_DUTY_MAX
#define FL_MAX_PCT      50u
_Static_assert(FL_DUTY_MAX == ((1u << FL_RES_BITS) - 1),
               "FRONTLIGHT_DUTY_MAX khong khop do phan giai FL_RES_BITS");

static uint8_t  s_brightness = 0;
static uint8_t  s_warmth = 50;
static uint32_t s_cool_duty = 0;
static uint32_t s_warm_duty = 0;

static uint8_t clamp_pct(int v)
{
    if (v < 0) {
        return 0;
    }
    if (v > 100) {
        return 100;
    }
    return (uint8_t)v;
}

static esp_err_t apply_duty(uint32_t cool_duty, uint32_t warm_duty)
{
    /* Ghi ca 2 duty "pending" truoc, update ca 2 sau: phan cung chot duty
     * moi o lan tran timer ke tiep sau ledc_update_duty, nen ca 2 kenh
     * cung co hieu luc trong MOT tran timer — ap dung dong thoi, khong
     * lech kenh. Thu tu set->update tung kenh nhu truoc khien kenh update
     * sau phai cho tran timer rieng. */
    esp_err_t err = ledc_set_duty(FL_MODE, FL_CH_COOL, cool_duty);
    if (err == ESP_OK) {
        err = ledc_set_duty(FL_MODE, FL_CH_WARM, warm_duty);
    }
    if (err == ESP_OK) {
        err = ledc_update_duty(FL_MODE, FL_CH_COOL);
    }
    if (err == ESP_OK) {
        err = ledc_update_duty(FL_MODE, FL_CH_WARM);
    }
    if (err == ESP_OK) {
        s_cool_duty = cool_duty;
        s_warm_duty = warm_duty;
    }
    return err;
}

esp_err_t frontlight_init(void)
{
    ledc_timer_config_t timer_cfg = {
        .speed_mode = FL_MODE,
        .duty_resolution = FL_RES_BITS,
        .timer_num = FL_TIMER,
        .freq_hz = BOARD_FRONTLIGHT_PWM_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    esp_err_t err = ledc_timer_config(&timer_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ledc_timer_config loi %s", esp_err_to_name(err));
        return err;
    }

    const ledc_channel_config_t ch_cfg[2] = {
        {
            .gpio_num = BOARD_FRONTLIGHT_COOL_GPIO,
            .speed_mode = FL_MODE,
            .channel = FL_CH_COOL,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = FL_TIMER,
            .duty = 0,
            .hpoint = 0,
        },
        {
            .gpio_num = BOARD_FRONTLIGHT_WARM_GPIO,
            .speed_mode = FL_MODE,
            .channel = FL_CH_WARM,
            .intr_type = LEDC_INTR_DISABLE,
            .timer_sel = FL_TIMER,
            .duty = 0,
            .hpoint = 0,
        },
    };
    for (int i = 0; i < 2; i++) {
        err = ledc_channel_config(&ch_cfg[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "ledc_channel_config kenh %d loi %s",
                     i, esp_err_to_name(err));
            return err;
        }
    }
    s_brightness = 0;
    s_warmth = 50;
    s_cool_duty = 0;
    s_warm_duty = 0;
    ESP_LOGI(TAG, "init ok: PWM %d Hz, cool=GPIO%d warm=GPIO%d, do phan giai %d bit (duty max %lu)",
             BOARD_FRONTLIGHT_PWM_HZ,
             BOARD_FRONTLIGHT_COOL_GPIO, BOARD_FRONTLIGHT_WARM_GPIO,
             (int)FL_RES_BITS, (unsigned long)FL_DUTY_MAX);
    return ESP_OK;
}

esp_err_t frontlight_set(uint8_t brightness_pct, uint8_t warmth_pct)
{
    s_brightness = clamp_pct(brightness_pct);
    s_warmth = clamp_pct(warmth_pct);
    /* Nhan cheo trong uint32: max FL_DUTY_MAX * 100 * 100
     * = 1023 * 10000 = 10.230.000, an toan. */
    /* Tran 50% PWM (Mike 02/12): thanh truot 100% = 50% duty. Hang va FreeInk
     * chan o 10%; ta de 100% thi sang gap 10 lan hang -> hao pin. */
    uint32_t cool = (FL_DUTY_MAX * s_brightness * (100u - s_warmth)) / 10000u * FL_MAX_PCT / 100u;
    uint32_t warm = (FL_DUTY_MAX * s_brightness * s_warmth) / 10000u * FL_MAX_PCT / 100u;
    return apply_duty(cool, warm);
}

esp_err_t frontlight_off(void)
{
    s_brightness = 0;
    return apply_duty(0, 0);
}

void frontlight_get_state(uint8_t *brightness_pct, uint8_t *warmth_pct,
                          uint32_t *cool_duty, uint32_t *warm_duty)
{
    if (brightness_pct != NULL) {
        *brightness_pct = s_brightness;
    }
    if (warmth_pct != NULL) {
        *warmth_pct = s_warmth;
    }
    /* Tra setpoint da ap dung (cache cua driver), khong doc ledc_get_duty:
     * tren esp32s31 ham do doc thanh ghi duty_r — duty DANG PHAT, chi
     * nhan gia tri moi khi timer tran sau update_duty. Doc ngay sau set
     * thi kenh update cuoi (warm) luon tra duty cua buoc truoc — tre
     * dung 1 chu ky ap dung (da chung tren may that, log GD1 lan C);
     * lenh tat cung tre tuong tu. Cache duoi day cap nhat cung luc voi
     * apply_duty nen ca 2 kenh luon dung ngay. */
    if (cool_duty != NULL) {
        *cool_duty = s_cool_duty;
    }
    if (warm_duty != NULL) {
        *warm_duty = s_warm_duty;
    }
}
