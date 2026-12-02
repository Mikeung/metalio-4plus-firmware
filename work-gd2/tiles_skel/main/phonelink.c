// phonelink.c — xem phonelink.h.
#include "phonelink.h"

#include <stdio.h>
#include <string.h>

#include "devcode.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "webfile.h"
#include "wifi_manager.h"

static const char *TAG = "phonelink";

static bool s_active;
static char s_ssid[40];
static char s_password[16];
static char s_url[48];
static char s_last_error[128];
static int s_last_stations = -1;

static void set_error(const char *msg) {
    snprintf(s_last_error, sizeof(s_last_error), "%s", msg ? msg : "");
    if (msg && msg[0]) {
        ESP_LOGW(TAG, "%s", msg);
    }
}

const char *phonelink_last_error(void) { return s_last_error; }
bool phonelink_is_active(void) { return s_active; }
const char *phonelink_ssid(void) { return s_active ? s_ssid : ""; }
const char *phonelink_password(void) { return s_active ? s_password : ""; }
const char *phonelink_url(void) { return s_active ? s_url : ""; }
int phonelink_station_count(void) {
    return s_active ? wifi_manager_ap_station_count() : 0;
}

/* SSID: "Metalio-" + 4 ky tu cuoi cua ma may (bo tien to MTL- va
 * dau gach). Ma may dai DEVCODE_STR_LEN-1 = 13 ky tu. */
static void build_ssid(void) {
    const char *code = device_code();
    size_t n = strlen(code);
    const char *tail = (n >= 4) ? code + n - 4 : code;
    snprintf(s_ssid, sizeof(s_ssid), "Metalio-%s", tail);
}

/* Mat khau: FNV-1a 64-bit cua 6 byte MAC -> 8 ky tu Crockford
 * (moi ky tu 5 bit, lay tu bit cao xuong). Tat dinh theo may. */
static void build_password(void) {
    static const char crock[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    uint8_t mac[6] = {0};
    (void)esp_read_mac(mac, ESP_MAC_WIFI_STA);
    uint64_t h = 1469598103934665603ULL;
    for (int i = 0; i < 6; i++) {
        h ^= mac[i];
        h *= 1099511628211ULL;
    }
    for (int i = 0; i < 8; i++) {
        s_password[i] = crock[(h >> (59 - 5 * i)) & 0x1F];
    }
    s_password[8] = '\0';
}

esp_err_t phonelink_start(void) {
    if (s_active) return ESP_OK;
    s_last_error[0] = '\0';
    build_ssid();
    build_password();
    /* Neu webfile dang chay tren STA (che do Truyen qua WiFi cu)
     * thi dung truoc: hai che do dung chung mot may chu. */
    if (webfile_active()) {
        ESP_LOGI(TAG, "dung webfile dang chay tren STA de chuyen "
                      "sang che do dien thoai");
        webfile_stop();
    }
    esp_err_t err = wifi_manager_ap_start(s_ssid, s_password);
    if (err != ESP_OK) {
        set_error("Không phát được mạng WiFi riêng cho điện thoại");
        ESP_LOGE(TAG, "phat SoftAP loi %s", esp_err_to_name(err));
        return err;
    }
    err = webfile_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "khoi dong webfile tren AP loi %s — tat AP "
                      "rollback", esp_err_to_name(err));
        wifi_manager_ap_stop();
        set_error("Không mở được trang quản lý sách trên máy");
        return err;
    }
    char ip[16] = "192.168.4.1";
    wifi_manager_ap_get_ip(ip, sizeof(ip));
    snprintf(s_url, sizeof(s_url), "http://%s:%d", ip, WEBFILE_PORT);
    s_active = true;
    s_last_stations = 0;
    ESP_LOGI(TAG, "che do dien thoai DANG BAT: SSID \"%s\", mo %s "
                  "tren dien thoai (mat khau hien tren man hinh may)",
             s_ssid, s_url);
    return ESP_OK;
}

esp_err_t phonelink_stop(void) {
    if (!s_active) return ESP_OK;
    webfile_stop();
    esp_err_t err = wifi_manager_ap_stop();
    s_active = false;
    s_ssid[0] = '\0';
    s_password[0] = '\0';
    s_url[0] = '\0';
    ESP_LOGI(TAG, "che do dien thoai da tat");
    return err;
}

int phonelink_session_remaining_s(void) {
    if (!s_active) return -1;
    int64_t last = webfile_last_activity_us();
    if (last <= 0) return PHONELINK_SESSION_IDLE_MS / 1000;
    int64_t idle_ms = (esp_timer_get_time() - last) / 1000;
    int64_t remain = PHONELINK_SESSION_IDLE_MS - idle_ms;
    return remain > 0 ? (int)(remain / 1000) : 0;
}

bool phonelink_poll(void) {
    if (!s_active) return false;
    /* Het han phien: 30 phut khong co request HTTP nao. */
    int64_t last = webfile_last_activity_us();
    if (last > 0 &&
        esp_timer_get_time() - last >
            (int64_t)PHONELINK_SESSION_IDLE_MS * 1000) {
        ESP_LOGW(TAG, "phien AP het han: %d phut khong co request "
                      "nao — tu tat phien",
                 PHONELINK_SESSION_IDLE_MS / 60000);
        phonelink_stop();
        return true;
    }
    int st = wifi_manager_ap_station_count();
    if (st != s_last_stations) {
        s_last_stations = st;
        ESP_LOGI(TAG, "so thiet bi noi vao AP: %d", st);
        return true;
    }
    return false;
}
