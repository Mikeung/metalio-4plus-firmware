// timesync.c — xem timesync.h.
#include "timesync.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "esp_netif_sntp.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "periph.h"

static const char *TAG = "timesync";

#define SNTP_WAIT_MS 10000

static bool s_running;
static bool s_done;
static const char *const s_servers[] = {"pool.ntp.org", "time.google.com"};

static bool sntp_try_server(const char *server) {
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(server);
    esp_err_t err = esp_netif_sntp_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sntp init (%s) loi %s", server,
                 esp_err_to_name(err));
        return false;
    }
    err = esp_netif_sntp_sync_wait(pdMS_TO_TICKS(SNTP_WAIT_MS));
    esp_netif_sntp_deinit();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "sntp cho dong bo (%s) loi %s sau %d ms", server,
                 esp_err_to_name(err), SNTP_WAIT_MS);
        return false;
    }
    return true;
}

static void timesync_task(void *arg) {
    (void)arg;
    time_t rtc_before = 0;
    bool have_before = periph_rtc_epoch_utc(&rtc_before) == ESP_OK;

    bool ok = false;
    for (size_t i = 0; i < sizeof(s_servers) / sizeof(s_servers[0]) && !ok;
         i++) {
        ok = sntp_try_server(s_servers[i]);
    }
    if (!ok) {
        ESP_LOGW(TAG, "SNTP THAT BAI ca 2 server — giu nguyen gio RTC");
        s_running = false;
        vTaskDelete(NULL);
        return;
    }

    time_t now = 0;
    time(&now);
    struct tm utc;
    gmtime_r(&now, &utc);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S UTC", &utc);
    if (have_before) {
        ESP_LOGI(TAG, "SNTP xong: gio mang %s; RTC truoc do lech %+lld "
                      "giay so voi mang",
                 buf, (long long)(now - rtc_before));
    } else {
        ESP_LOGI(TAG, "SNTP xong: gio mang %s; RTC truoc do khong doc "
                      "duoc/khong dang tin", buf);
    }
    esp_err_t err = periph_rtc_set_utc(&utc);
    if (err == ESP_OK) {
        s_done = true;
        time_t rtc_after = 0;
        if (periph_rtc_epoch_utc(&rtc_after) == ESP_OK) {
            ESP_LOGI(TAG, "da ghi RTC PCF8563 = gio mang; doc lai lech "
                          "%+lld giay",
                     (long long)(rtc_after - now));
        } else {
            ESP_LOGI(TAG, "da ghi RTC PCF8563 = gio mang");
        }
    } else {
        ESP_LOGW(TAG, "ghi RTC loi %s — dong ho may se sai khi tat WiFi",
                 esp_err_to_name(err));
    }
    s_running = false;
    vTaskDelete(NULL);
}

void timesync_on_connected(void) {
    if (s_running || s_done) {
        return;
    }
    s_running = true;
    BaseType_t r = xTaskCreate(timesync_task, "timesync", 4096, NULL,
                               tskIDLE_PRIORITY + 2, NULL);
    if (r != pdPASS) {
        s_running = false;
        ESP_LOGW(TAG, "tao task timesync that bai");
    }
}

void timesync_on_disconnected(void) {
    s_done = false;
}

bool timesync_in_progress(void) {
    return s_running;
}

bool timesync_done_this_session(void) {
    return s_done;
}
