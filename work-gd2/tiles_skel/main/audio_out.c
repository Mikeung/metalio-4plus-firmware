/*
 * audio_out.c — Duong ra loa trong Metalio E-Ink 4 Plus (BH1098G + I2S slave).
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT) + FreeInk SDK (MIT):
 *   Copyright (c) FreeInk SDK Contributors / trungtypo-png (MIT License)
 *   Tham chieu: MetalioAudio.h, MetalioPcm.h, AudioManager.cpp, BoardConfig.h.
 */
#include "audio_out.h"

#include <stdatomic.h>
#include <string.h>

#include "driver/i2s_std.h"
#include "driver/uart.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "panel_power.h"

static const char *TAG = "audio_out";

/* Ban do chan Metalio E-Ink 4 Plus tu eFlower BoardConfig.h / MetalioAudio.h */
#define AUDIO_UART_NUM      UART_NUM_1
#define AUDIO_UART_RX_GPIO  38
#define AUDIO_UART_TX_GPIO  39
#define AUDIO_UART_BAUD     115200

#define AUDIO_I2S_NUM       I2S_NUM_0
#define AUDIO_I2S_BCLK_GPIO 42
#define AUDIO_I2S_WS_GPIO   43
#define AUDIO_I2S_DOUT_GPIO 44

#define AUDIO_PLAY_STACK    6144
#define AUDIO_PLAY_PRIO     10
#define AUDIO_PLAY_CORE     0

#define BH_RETRIES          3
#define BH_SETTLE_MS        700
#define BH_ACK_TIMEOUT_MS   1200

static bool s_uart_ready;
static bool s_speaker_mode_ready;
static i2s_chan_handle_t s_tx_chan;
static bool s_i2s_enabled;

static audio_pcm_pull_cb_t s_pull_cb;
static void *s_pull_ctx;
static atomic_bool s_playing = false;
static atomic_bool s_stop_req = false;
static atomic_uint_fast8_t s_volume = 80;

/* Cong thuc am luong binh phuong + dich sang khe I2S 32-bit tu MetalioPcm.h */
static inline int32_t scale_sample_32(int16_t sample, uint8_t volume) {
    uint32_t v = volume > 100 ? 100 : volume;
    int32_t gain = (int32_t)((v * v * 65536u) / 10000u);
    return (int32_t)((int64_t)sample * gain);
}

static int64_t now_ms(void) {
    return esp_timer_get_time() / 1000;
}

static bool poll_uart_lines(char *line, size_t cap, size_t *len,
                            bool *overflow, const char *expect_tok,
                            bool *matched, bool *cmd_err) {
    uint8_t ch = 0;
    while (uart_read_bytes(AUDIO_UART_NUM, &ch, 1, 0) == 1) {
        char c = (char)ch;
        if (c == '\r' || c == '\n') {
            line[*len] = '\0';
            if (!*overflow && *len > 0) {
                ESP_LOGD(TAG, "BH1098G RX: %s", line);
                if (expect_tok) {
                    const char *tok = strstr(line, expect_tok);
                    size_t tlen = strlen(expect_tok);
                    if (tok && (tok[tlen] == '\0' || tok[tlen] == ' ')) {
                        *matched = true;
                    }
                }
                if (strstr(line, "ERROR") || strstr(line, "FAIL")) {
                    *cmd_err = true;
                }
            }
            *len = 0;
            *overflow = false;
        } else if (c >= 32 && c < 127) {
            if (*len + 1 < cap) {
                line[(*len)++] = c;
            } else {
                *overflow = true;
            }
        }
    }
    return *matched;
}

static esp_err_t ensure_uart_init(void) {
    if (s_uart_ready) {
        return ESP_OK;
    }
    uart_config_t cfg = {
        .baud_rate = AUDIO_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    esp_err_t err = uart_driver_install(AUDIO_UART_NUM, 1024, 0, 0, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "uart_driver_install(UART%d) loi %s",
                 (int)AUDIO_UART_NUM, esp_err_to_name(err));
        return err;
    }
    err = uart_param_config(AUDIO_UART_NUM, &cfg);
    if (err == ESP_OK) {
        err = uart_set_pin(AUDIO_UART_NUM, AUDIO_UART_TX_GPIO,
                           AUDIO_UART_RX_GPIO, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "cau hinh UART%d TX=%d RX=%d loi %s",
                 (int)AUDIO_UART_NUM, AUDIO_UART_TX_GPIO,
                 AUDIO_UART_RX_GPIO, esp_err_to_name(err));
        uart_driver_delete(AUDIO_UART_NUM);
        return err;
    }
    s_uart_ready = true;
    ESP_LOGI(TAG, "UART%d san sang: TX=GPIO%d RX=GPIO%d @ %d",
             (int)AUDIO_UART_NUM, AUDIO_UART_TX_GPIO, AUDIO_UART_RX_GPIO,
             AUDIO_UART_BAUD);
    return ESP_OK;
}

/* Chuyen module BH1098G sang Speaker Mode 1 (AT+RX=2 -> cho 700 ms -> AT+MODE=1)
 * theo MetalioAudio.h cua eFlower/FreeInk SDK. */
static esp_err_t ensure_speaker_mode(void) {
    if (s_speaker_mode_ready) {
        return ESP_OK;
    }
    esp_err_t err = ensure_uart_init();
    if (err != ESP_OK) {
        return err;
    }
    (void)panel_expander_set_amp(false);

    const char *pre_cmd = "AT+RX=2\r\n";
    const char *mode_cmd = "AT+MODE=1\r\n";
    const char *expect_ack = "SET MODE 1";
    char line[128] = {0};

    for (int attempt = 1; attempt <= BH_RETRIES; attempt++) {
        uart_flush_input(AUDIO_UART_NUM);
        if (uart_write_bytes(AUDIO_UART_NUM, pre_cmd, strlen(pre_cmd)) <= 0) {
            continue;
        }
        uart_wait_tx_done(AUDIO_UART_NUM, pdMS_TO_TICKS(100));

        size_t len = 0;
        bool overflow = false;
        bool matched = false;
        bool cmd_err = false;
        int64_t settle_end = now_ms() + BH_SETTLE_MS;
        while (now_ms() < settle_end) {
            poll_uart_lines(line, sizeof(line), &len, &overflow, NULL,
                            &matched, &cmd_err);
            if (cmd_err) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        if (cmd_err) {
            ESP_LOGW(TAG, "BH1098G AT+RX=2 loi lan %d/%d", attempt,
                     BH_RETRIES);
            vTaskDelay(pdMS_TO_TICKS(250));
            continue;
        }

        len = 0;
        overflow = false;
        matched = false;
        if (uart_write_bytes(AUDIO_UART_NUM, mode_cmd, strlen(mode_cmd)) <= 0) {
            continue;
        }
        uart_wait_tx_done(AUDIO_UART_NUM, pdMS_TO_TICKS(100));

        int64_t ack_end = now_ms() + BH_ACK_TIMEOUT_MS;
        while (now_ms() < ack_end) {
            poll_uart_lines(line, sizeof(line), &len, &overflow, expect_ack,
                            &matched, &cmd_err);
            if (matched) {
                s_speaker_mode_ready = true;
                ESP_LOGI(TAG, "BH1098G: SET MODE 1 OK (lan %d)", attempt);
                return ESP_OK;
            }
            if (cmd_err) {
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        ESP_LOGW(TAG, "BH1098G: khong nhan duoc '%s' lan %d/%d",
                 expect_ack, attempt, BH_RETRIES);
        vTaskDelay(pdMS_TO_TICKS(250));
    }

    ESP_LOGE(TAG, "BH1098G: vao Speaker Mode 1 that bai sau %d lan",
             BH_RETRIES);
    return ESP_FAIL;
}

static esp_err_t ensure_i2s_init(void) {
    if (s_tx_chan != NULL) {
        return ESP_OK;
    }
    /* BH1098G cap xung BCLK/WS -> ESP32-S31 lam I2S slave, 2 khe 32-bit Philips */
    i2s_chan_config_t chan =
        I2S_CHANNEL_DEFAULT_CONFIG(AUDIO_I2S_NUM, I2S_ROLE_SLAVE);
    chan.auto_clear = true;
    esp_err_t err = i2s_new_channel(&chan, &s_tx_chan, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_new_channel loi %s", esp_err_to_name(err));
        s_tx_chan = NULL;
        return err;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(
            I2S_DATA_BIT_WIDTH_32BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = AUDIO_I2S_BCLK_GPIO,
            .ws = AUDIO_I2S_WS_GPIO,
            .dout = AUDIO_I2S_DOUT_GPIO,
            .din = I2S_GPIO_UNUSED,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    err = i2s_channel_init_std_mode(s_tx_chan, &std_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2s_channel_init_std_mode loi %s",
                 esp_err_to_name(err));
        i2s_del_channel(s_tx_chan);
        s_tx_chan = NULL;
        return err;
    }
    ESP_LOGI(TAG, "I2S0 slave san sang: BCLK=%d WS=%d DOUT=%d %u Hz 32-bit stereo",
             AUDIO_I2S_BCLK_GPIO, AUDIO_I2S_WS_GPIO, AUDIO_I2S_DOUT_GPIO,
             (unsigned)AUDIO_SAMPLE_RATE);
    return ESP_OK;
}

static bool i2s_write_all(const void *data, size_t bytes) {
    const uint8_t *p = (const uint8_t *)data;
    while (bytes > 0 && !atomic_load(&s_stop_req)) {
        size_t written = 0;
        esp_err_t err = i2s_channel_write(s_tx_chan, p, bytes, &written, 100);
        if (err != ESP_OK || written == 0 || written > bytes) {
            ESP_LOGW(TAG, "i2s_channel_write loi %s (written=%u/%u)",
                     esp_err_to_name(err), (unsigned)written,
                     (unsigned)bytes);
            return false;
        }
        p += written;
        bytes -= written;
    }
    return bytes == 0;
}

static void audio_play_task(void *arg) {
    (void)arg;
    int16_t mono[128];
    int32_t slots[256];
    memset(slots, 0, sizeof(slots));

    /* Nap truoc im lang roi moi bat amp P0.4 de tranh tieng nop loa. */
    bool ok = i2s_write_all(slots, sizeof(slots));
    if (ok && !atomic_load(&s_stop_req)) {
        if (panel_expander_set_amp(true) != ESP_OK) {
            ESP_LOGW(TAG, "bat amp P0.4 loi — van thu phat");
        }
    }

    while (ok && !atomic_load(&s_stop_req)) {
        int n = s_pull_cb(mono, 128, s_pull_ctx);
        if (n <= 0) {
            if (n < 0) {
                ok = false;
            }
            break;
        }
        if (n > 128) {
            n = 128;
        }
        uint8_t vol = (uint8_t)atomic_load(&s_volume);
        for (int i = 0; i < n; i++) {
            int32_t out = scale_sample_32(mono[i], vol);
            slots[i * 2] = out;
            slots[i * 2 + 1] = out;
        }
        ok = i2s_write_all(slots, (size_t)n * 2 * sizeof(int32_t));
    }

    /* Xa het 6 DMA descriptor bang im lang neu ket thuc binh thuong. */
    memset(slots, 0, sizeof(slots));
    for (int i = 0; ok && i < 6 && !atomic_load(&s_stop_req); i++) {
        ok = i2s_write_all(slots, sizeof(slots));
    }

    (void)panel_expander_set_amp(false);
    if (s_i2s_enabled && s_tx_chan != NULL) {
        i2s_channel_disable(s_tx_chan);
        s_i2s_enabled = false;
    }
    atomic_store(&s_playing, false);
    vTaskDelete(NULL);
}

esp_err_t audio_out_start(audio_pcm_pull_cb_t cb, void *ctx) {
    if (!cb) {
        return ESP_ERR_INVALID_ARG;
    }
    audio_out_stop();

    esp_err_t err = ensure_speaker_mode();
    if (err != ESP_OK) {
        return err;
    }
    err = ensure_i2s_init();
    if (err != ESP_OK) {
        return err;
    }
    if (!s_i2s_enabled) {
        err = i2s_channel_enable(s_tx_chan);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "i2s_channel_enable loi %s", esp_err_to_name(err));
            return err;
        }
        s_i2s_enabled = true;
    }

    s_pull_cb = cb;
    s_pull_ctx = ctx;
    atomic_store(&s_stop_req, false);
    atomic_store(&s_playing, true);

    BaseType_t ok = pdFAIL;
    for (int attempt = 0; attempt < 3; attempt++) {
        ok = xTaskCreatePinnedToCore(audio_play_task, "audio_play",
                                     AUDIO_PLAY_STACK, NULL, AUDIO_PLAY_PRIO,
                                     NULL, AUDIO_PLAY_CORE);
        if (ok == pdPASS) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (ok != pdPASS) {
        ESP_LOGE(TAG, "tao audio_play that bai (internal free=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
        atomic_store(&s_playing, false);
        if (s_i2s_enabled) {
            i2s_channel_disable(s_tx_chan);
            s_i2s_enabled = false;
        }
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void audio_out_stop(void) {
    if (!atomic_load(&s_playing)) {
        return;
    }
    atomic_store(&s_stop_req, true);
    for (int i = 0; i < 2000 && atomic_load(&s_playing); i++) {
        vTaskDelay(pdMS_TO_TICKS(1));
    }
    (void)panel_expander_set_amp(false);
}

void audio_out_deinit(void) {
    audio_out_stop();
    if (s_tx_chan != NULL) {
        if (s_i2s_enabled) {
            i2s_channel_disable(s_tx_chan);
            s_i2s_enabled = false;
        }
        i2s_del_channel(s_tx_chan);
        s_tx_chan = NULL;
    }
    if (s_uart_ready) {
        uart_driver_delete(AUDIO_UART_NUM);
        s_uart_ready = false;
    }
    s_speaker_mode_ready = false;
}

bool audio_out_is_playing(void) {
    return atomic_load(&s_playing);
}

void audio_out_set_volume(uint8_t percent) {
    if (percent > 100) {
        percent = 100;
    }
    atomic_store(&s_volume, percent);
}

uint8_t audio_out_get_volume(void) {
    return (uint8_t)atomic_load(&s_volume);
}
