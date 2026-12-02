/*
 * wifi_manager.c — xem wifi_manager.h. GD5-A: radio esp_wifi THAT.
 *
 * Luong ket noi: connect() -> CONNECTING, thu nets[cur] (moi mang
 * retry toi da WIFI_MGR_MAX_RETRY lan qua su kien DISCONNECTED) ->
 * het mang thi OFF/FAILED. GOT_IP -> CONNECTED + arm timer idle.
 * Tat (tay hoac het idle) = esp_wifi_disconnect + esp_wifi_stop:
 * radio tat that, khong con "gia lap" nhu vong chuan bi.
 */
#include "wifi_manager.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"

static const char *TAG = "wifi_mgr";

#define WIFI_NVS_NS "wifi"
#define WIFI_MGR_MAX_RETRY 3
#define WIFI_FILE_MAX_BYTES 4096

typedef struct {
    char ssid[WIFI_MANAGER_SSID_MAX_LEN + 1];
    char password[WIFI_MANAGER_PASS_MAX_LEN + 1];
} wifi_net_t;

static struct {
    bool ready;
    wifi_mgr_state_t state;
    wifi_mgr_event_cb_t event_cb;
    /* GĐ5-C: ba danh sach tach biet —
     *   saved[]: mang DA LUU (duong chinh, ben trong NVS blob
     *     "netlist", toi da 8, thu tu uu tien = gan nhat truoc);
     *   file_nets[]: mang tu wifi.txt tren the (duong phu dev);
     *   nets[]: danh sach THU KET NOI hieu luc (thu tu: saved ->
     *     file khong trung; hoac 1 mang duy nhat khi connect_saved /
     *     connect_new). nets[] la cai ma may trang thai ket noi doc. */
    wifi_net_t saved[WIFI_MANAGER_MAX_NETWORKS];
    int saved_count;
    wifi_net_t file_nets[WIFI_MANAGER_MAX_NETWORKS];
    int file_count;
    wifi_net_t nets[WIFI_MANAGER_MAX_NETWORKS];
    int net_count;
    int cur;              /* mang dang thu ket noi */
    int retries;          /* so lan DISCONNECTED lien tiep cua mang cur */
    bool want_off;        /* tat co chu dich: bo qua retry khi DISCONNECTED */
    bool radio_inited;    /* esp_wifi_init + handler da dang ky */
    bool radio_started;   /* esp_wifi_start dang hieu luc */
    esp_netif_t *netif;
    /* SoftAP (6.18): netif rieng, trang thai tach khoi may STA. */
    esp_netif_t *ap_netif;
    bool ap_on;
    char ap_ssid[WIFI_MANAGER_SSID_MAX_LEN + 1];
    int ap_stations;
    char ip[16];
    uint32_t idle_timeout_ms;
    int64_t last_interaction_us;
    esp_timer_handle_t idle_timer;
    bool idle_hold;       /* dich vu mang dang chay: treo timer idle */
    bool hold_logged;     /* da log lan idle_fired bi giu trong
                             episode giu nay chua */
} s_wm;

static void wifi_mgr_set_state(wifi_mgr_state_t state, wifi_mgr_off_reason_t reason)
{
    if (s_wm.state == state) {
        return;
    }
    s_wm.state = state;
    ESP_LOGI(TAG, "trang thai -> %d (reason=%d)", (int)state, (int)reason);
    if (s_wm.event_cb != NULL) {
        s_wm.event_cb(state, reason);
    }
}

/* ---------------- Danh sach da luu (GĐ5-C) ---------------- */

/* Dinh dang blob NVS "netlist": count + mang theo thu tu uu tien. */
typedef struct {
    uint8_t count;
    wifi_net_t nets[WIFI_MANAGER_MAX_NETWORKS];
} wifi_saved_blob_t;

/* Ghi saved[] xuong NVS (+ cap nhat khoa ssid/pass cu = mang dau
 * danh sach, de firmware cu hon van doc duoc). Mat khau khong log. */
static void wifi_mgr_persist_saved(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu danh sach mang: mo NVS loi %s",
                 esp_err_to_name(err));
        return;
    }
    wifi_saved_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.count = (uint8_t)s_wm.saved_count;
    memcpy(blob.nets, s_wm.saved, sizeof(blob.nets));
    err = nvs_set_blob(h, "netlist", &blob, sizeof(blob));
    if (err == ESP_OK) {
        if (s_wm.saved_count > 0) {
            (void)nvs_set_str(h, "ssid", s_wm.saved[0].ssid);
            (void)nvs_set_str(h, "pass", s_wm.saved[0].password);
        } else {
            (void)nvs_erase_key(h, "ssid");
            (void)nvs_erase_key(h, "pass");
        }
        err = nvs_commit(h);
    }
    nvs_close(h);
    ESP_LOGI(TAG, "danh sach mang da luu: %d mang (ghi NVS %s)",
             s_wm.saved_count, esp_err_to_name(err));
}

/* Dung lai nets[] (danh sach thu) = saved theo thu tu + file nets
 * khong trung SSID. Dang CONNECTING/CONNECTED thi giu cur tro dung
 * mang dang noi theo SSID. */
static void wifi_mgr_rebuild_try_list(void)
{
    char cur_ssid[WIFI_MANAGER_SSID_MAX_LEN + 1] = "";
    bool active = (s_wm.state == WIFI_MGR_STATE_CONNECTING ||
                   s_wm.state == WIFI_MGR_STATE_CONNECTED);
    if (active && s_wm.cur >= 0 && s_wm.cur < s_wm.net_count) {
        strlcpy(cur_ssid, s_wm.nets[s_wm.cur].ssid, sizeof(cur_ssid));
    }
    int n = 0;
    for (int i = 0; i < s_wm.saved_count; i++) {
        s_wm.nets[n++] = s_wm.saved[i];
    }
    for (int i = 0; i < s_wm.file_count; i++) {
        bool dup = false;
        for (int j = 0; j < s_wm.saved_count; j++) {
            if (strcmp(s_wm.file_nets[i].ssid, s_wm.saved[j].ssid) == 0) {
                dup = true;
                break;
            }
        }
        if (!dup && n < WIFI_MANAGER_MAX_NETWORKS) {
            s_wm.nets[n++] = s_wm.file_nets[i];
        }
    }
    s_wm.net_count = n;
    s_wm.cur = 0;
    if (active && cur_ssid[0]) {
        for (int i = 0; i < n; i++) {
            if (strcmp(s_wm.nets[i].ssid, cur_ssid) == 0) {
                s_wm.cur = i;
                break;
            }
        }
    }
}

/* Dua mang vua noi thanh cong len dau danh sach da luu (chua co
 * thi them moi, cap nhat mat khau neu da co) roi ben hoa. */
static void wifi_mgr_promote_connected(void)
{
    if (s_wm.cur < 0 || s_wm.cur >= s_wm.net_count) {
        return;
    }
    wifi_net_t net = s_wm.nets[s_wm.cur];
    int found = -1;
    for (int i = 0; i < s_wm.saved_count; i++) {
        if (strcmp(s_wm.saved[i].ssid, net.ssid) == 0) {
            found = i;
            break;
        }
    }
    bool changed = false;
    if (found > 0) {
        wifi_net_t tmp = s_wm.saved[found];
        memmove(&s_wm.saved[1], &s_wm.saved[0],
                (size_t)found * sizeof(wifi_net_t));
        s_wm.saved[0] = tmp;
        changed = true;
    } else if (found < 0) {
        int shift = s_wm.saved_count;
        if (shift >= WIFI_MANAGER_MAX_NETWORKS) {
            shift = WIFI_MANAGER_MAX_NETWORKS - 1;
        }
        memmove(&s_wm.saved[1], &s_wm.saved[0],
                (size_t)shift * sizeof(wifi_net_t));
        s_wm.saved[0] = net;
        if (s_wm.saved_count < WIFI_MANAGER_MAX_NETWORKS) {
            s_wm.saved_count++;
        }
        changed = true;
    }
    if (found >= 0 &&
        strcmp(s_wm.saved[0].password, net.password) != 0) {
        strlcpy(s_wm.saved[0].password, net.password,
                sizeof(s_wm.saved[0].password));
        changed = true;
    }
    if (changed) {
        wifi_mgr_persist_saved();
        wifi_mgr_rebuild_try_list();
    }
}

static void wifi_mgr_idle_arm(void)
{
    if (s_wm.idle_timer == NULL) {
        return;
    }
    if (s_wm.idle_hold) {
        /* Dang giu boi dich vu mang: khong de timer nao pending —
         * moi duong arm (GOT_IP, notify_interaction) deu dung o
         * day, timer chi chay lai khi tha giu. */
        esp_timer_stop(s_wm.idle_timer);
        return;
    }
    esp_timer_stop(s_wm.idle_timer);
    esp_err_t err = esp_timer_start_once(s_wm.idle_timer,
                                         (uint64_t)s_wm.idle_timeout_ms * 1000ULL);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "arm timer idle that bai: %s", esp_err_to_name(err));
    }
}

static void wifi_mgr_idle_cancel(void)
{
    if (s_wm.idle_timer != NULL) {
        esp_timer_stop(s_wm.idle_timer);
    }
}

static esp_err_t wifi_mgr_disconnect_internal(wifi_mgr_off_reason_t reason);

/* Het idle ma van CONNECTED -> tu tat. */
static void wifi_mgr_idle_fired(void *arg)
{
    (void)arg;
    if (s_wm.state != WIFI_MGR_STATE_CONNECTED) {
        return;
    }
    if (s_wm.idle_hold) {
        /* Duong phong thu: timer nao do da armed truoc khi giu
         * (arm() binh thuong da bi chan o tren). Dang co dich vu
         * mang chay — khong ngat, arm lai tron vong va log mot
         * lan moi episode giu. */
        if (!s_wm.hold_logged) {
            s_wm.hold_logged = true;
            ESP_LOGI(TAG, "idle: het moc nhung dang GIU boi dich vu "
                          "mang — khong tat WiFi");
        }
        esp_timer_start_once(s_wm.idle_timer,
                             (uint64_t)s_wm.idle_timeout_ms * 1000ULL);
        return;
    }
    int64_t idle_us = esp_timer_get_time() - s_wm.last_interaction_us;
    if (idle_us < (int64_t)s_wm.idle_timeout_ms * 1000) {
        esp_timer_start_once(s_wm.idle_timer,
                             (uint64_t)((int64_t)s_wm.idle_timeout_ms * 1000 - idle_us));
        return;
    }
    ESP_LOGI(TAG, "het %u ms khong tuong tac -> tu tat WiFi",
             (unsigned)s_wm.idle_timeout_ms);
    (void)wifi_mgr_disconnect_internal(WIFI_MGR_OFF_AUTO_IDLE);
}

/* ---------------- Radio that ---------------- */

static void wifi_mgr_apply_config(int idx)
{
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, s_wm.nets[idx].ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, s_wm.nets[idx].password,
            sizeof(wc.sta.password));
    /* Co mat khau -> yeu cau toi thieu WPA2; mang mo -> de mo. */
    wc.sta.threshold.authmode = s_wm.nets[idx].password[0]
                                    ? WIFI_AUTH_WPA2_PSK
                                    : WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    wc.sta.pmf_cfg.required = false;
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "set_config \"%s\" loi %s", s_wm.nets[idx].ssid,
                 esp_err_to_name(err));
    }
}

/* Chuyen sang mang tiep theo trong danh sach; het mang -> tat + FAILED. */
static void wifi_mgr_next_network_or_fail(void)
{
    s_wm.cur++;
    s_wm.retries = 0;
    if (s_wm.cur >= s_wm.net_count) {
        ESP_LOGE(TAG, "da thu het %d mang — khong noi duoc mang nao",
                 s_wm.net_count);
        (void)wifi_mgr_disconnect_internal(WIFI_MGR_OFF_FAILED);
        return;
    }
    ESP_LOGI(TAG, "chuyen sang mang %d/%d: \"%s\"", s_wm.cur + 1,
             s_wm.net_count, s_wm.nets[s_wm.cur].ssid);
    wifi_mgr_apply_config(s_wm.cur);
    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_connect loi %s", esp_err_to_name(err));
    }
}

static void wifi_mgr_event_handler(void *arg, esp_event_base_t base,
                                   int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_AP_START) {
        ESP_LOGI(TAG, "SoftAP \"%s\" da phat (cho dien thoai noi vao)",
                 s_wm.ap_ssid);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STACONNECTED) {
        const wifi_event_ap_staconnected_t *e =
            (const wifi_event_ap_staconnected_t *)data;
        s_wm.ap_stations++;
        if (e != NULL) {
            ESP_LOGI(TAG, "SoftAP: thiet bi noi vao (aid=%d, MAC "
                          MACSTR ") — tong %d thiet bi",
                     e->aid, MAC2STR(e->mac), s_wm.ap_stations);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_ASSIGNED_IP_TO_CLIENT) {
        const ip_event_assigned_ip_to_client_t *e =
            (const ip_event_assigned_ip_to_client_t *)data;
        if (e != NULL) {
            ESP_LOGI(TAG, "SoftAP: da cap IP " IPSTR " cho " MACSTR,
                     IP2STR(&e->ip), MAC2STR(e->mac));
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_AP_STADISCONNECTED) {
        const wifi_event_ap_stadisconnected_t *e =
            (const wifi_event_ap_stadisconnected_t *)data;
        if (s_wm.ap_stations > 0) {
            s_wm.ap_stations--;
        }
        if (e != NULL) {
            ESP_LOGI(TAG, "SoftAP: thiet bi ngat (aid=%d, MAC " MACSTR
                          ") — con %d thiet bi",
                     e->aid, MAC2STR(e->mac), s_wm.ap_stations);
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        if (s_wm.state == WIFI_MGR_STATE_CONNECTING && !s_wm.want_off) {
            esp_err_t err = esp_wifi_connect();
            ESP_LOGI(TAG, "STA start -> connect \"%s\" (%s)",
                     s_wm.nets[s_wm.cur].ssid, esp_err_to_name(err));
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *d =
            (const wifi_event_sta_disconnected_t *)data;
        s_wm.ip[0] = '\0';
        if (s_wm.want_off || s_wm.state == WIFI_MGR_STATE_OFF) {
            return;
        }
        ESP_LOGW(TAG, "mat ket noi \"%s\" (ly do %d), lan retry %d/%d",
                 s_wm.nets[s_wm.cur].ssid, d ? d->reason : -1,
                 s_wm.retries + 1, WIFI_MGR_MAX_RETRY);
        if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
            wifi_mgr_idle_cancel();
            wifi_mgr_set_state(WIFI_MGR_STATE_CONNECTING,
                               WIFI_MGR_OFF_MANUAL);
        }
        s_wm.retries++;
        if (s_wm.retries <= WIFI_MGR_MAX_RETRY) {
            esp_err_t err = esp_wifi_connect();
            if (err != ESP_OK) {
                ESP_LOGW(TAG, "reconnect loi %s", esp_err_to_name(err));
                wifi_mgr_next_network_or_fail();
            }
        } else {
            wifi_mgr_next_network_or_fail();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *e = (const ip_event_got_ip_t *)data;
        snprintf(s_wm.ip, sizeof(s_wm.ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_wm.retries = 0;
        s_wm.last_interaction_us = esp_timer_get_time();
        wifi_ap_record_t ap = {0};
        int rssi = 0;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            rssi = ap.rssi;
        }
        ESP_LOGI(TAG, "DA CO MANG: \"%s\" IP=%s RSSI=%d dBm",
                 s_wm.nets[s_wm.cur].ssid, s_wm.ip, rssi);
        wifi_mgr_set_state(WIFI_MGR_STATE_CONNECTED, WIFI_MGR_OFF_MANUAL);
        /* GĐ5-C: mang noi thanh cong -> dau danh sach da luu (mang
         * moi tu quet/file cung tu dong duoc luu tu day). */
        wifi_mgr_promote_connected();
        wifi_mgr_idle_arm();
    }
}

/* Khoi tao stack + driver mot lan (giu lai qua cac lan tat/bat). */
static esp_err_t wifi_mgr_radio_init_once(void)
{
    if (s_wm.radio_inited) {
        return ESP_OK;
    }
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    if (s_wm.netif == NULL) {
        s_wm.netif = esp_netif_create_default_wifi_sta();
        if (s_wm.netif == NULL) {
            return ESP_FAIL;
        }
    }
    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_LOGI(TAG, "heap truoc esp_wifi_init: noi free=%u largest=%u dma free=%u largest=%u | psram free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        return err;
    }
    /* Moc do RAM noi (lan RAM 30/11). */
    ESP_LOGI(TAG, "heap noi sau esp_wifi_init: free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL));
    err = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                              wifi_mgr_event_handler,
                                              NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_ASSIGNED_IP_TO_CLIENT,
                                              wifi_mgr_event_handler,
                                              NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                              wifi_mgr_event_handler,
                                              NULL, NULL);
    if (err != ESP_OK) {
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        return err;
    }
    s_wm.radio_inited = true;
    return ESP_OK;
}

static esp_err_t wifi_mgr_radio_start(void)
{
    esp_err_t err = wifi_mgr_radio_init_once();
    if (err != ESP_OK) {
        return err;
    }
    if (s_wm.radio_started) {
        return ESP_OK;
    }
    err = esp_wifi_start();
    if (err == ESP_OK) {
        s_wm.radio_started = true;
        /* Tat han power save cho ca phien STA (xem chu thich o
         * wifi_manager.h): mac dinh WIFI_PS_MIN_MODEM cua IDF lam
         * chet duong du lieu tren may that 28/11 (flood
         * "wifi: m f null", ping mat 50-100% du van CONNECTED).
         * Dat tai day de MOI duong bat STA (connect / power_on /
         * quet tam) deu duoc ap; duong SoftAP khong qua ham nay
         * nen khong bi anh huong. Loi set_ps chi log — radio van
         * chay, khong vi the ma that bai ca phien. */
        esp_err_t ps_err = esp_wifi_set_ps(WIFI_PS_NONE);
        wifi_ps_type_t ps_now = WIFI_PS_MIN_MODEM;
        (void)esp_wifi_get_ps(&ps_now);
        ESP_LOGI(TAG, "radio STA start: set_ps(WIFI_PS_NONE)=%s, "
                      "get_ps=%d (0=NONE, 1=MIN_MODEM, 2=MAX_MODEM)",
                 esp_err_to_name(ps_err), (int)ps_now);
        /* Moc do RAM noi (lan RAM 30/11). */
        ESP_LOGI(TAG, "heap noi sau esp_wifi_start: free=%u largest=%u",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL));
    }
    return err;
}

static void wifi_mgr_radio_stop(void)
{
    if (!s_wm.radio_started) {
        return;
    }
    (void)esp_wifi_disconnect();
    esp_err_t err = esp_wifi_stop();
    if (err == ESP_OK) {
        s_wm.radio_started = false;
    } else {
        ESP_LOGW(TAG, "esp_wifi_stop loi %s", esp_err_to_name(err));
    }
    s_wm.ip[0] = '\0';
}

/* ---------------- API ---------------- */

esp_err_t wifi_manager_init(const wifi_manager_config_t *cfg)
{
    memset(&s_wm, 0, sizeof(s_wm));
    s_wm.state = WIFI_MGR_STATE_OFF;
    s_wm.idle_timeout_ms = WIFI_MANAGER_DEFAULT_IDLE_MS;
    if (cfg != NULL) {
        if (cfg->idle_timeout_ms >= WIFI_MANAGER_IDLE_MIN_MS &&
            cfg->idle_timeout_ms <= WIFI_MANAGER_IDLE_MAX_MS) {
            s_wm.idle_timeout_ms = cfg->idle_timeout_ms;
        }
        s_wm.event_cb = cfg->event_cb;
    }

    /* NVS: danh sach mang DA LUU (GĐ5-C, blob "netlist"). Chua co
     * blob thi migrate tu cap khoa ssid/pass cu (GĐ5-A) thanh mang
     * da luu dau tien. File wifi.txt tren the chi la duong phu dev,
     * nap sau khi mount SD (wifi_manager_load_networks_file). */
    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        wifi_saved_blob_t blob;
        size_t blen = sizeof(blob);
        if (nvs_get_blob(h, "netlist", &blob, &blen) == ESP_OK &&
            blob.count <= WIFI_MANAGER_MAX_NETWORKS) {
            memcpy(s_wm.saved, blob.nets, sizeof(s_wm.saved));
            s_wm.saved_count = blob.count;
        } else {
            char ssid[WIFI_MANAGER_SSID_MAX_LEN + 1] = {0};
            char pass[WIFI_MANAGER_PASS_MAX_LEN + 1] = {0};
            size_t len = sizeof(ssid);
            (void)nvs_get_str(h, "ssid", ssid, &len);
            len = sizeof(pass);
            (void)nvs_get_str(h, "pass", pass, &len);
            if (ssid[0]) {
                strlcpy(s_wm.saved[0].ssid, ssid,
                        sizeof(s_wm.saved[0].ssid));
                strlcpy(s_wm.saved[0].password, pass,
                        sizeof(s_wm.saved[0].password));
                s_wm.saved_count = 1;
                ESP_LOGI(TAG, "migrate mang cu NVS ssid/pass -> danh "
                              "sach da luu");
            }
        }
        uint32_t idle = 0;
        if (nvs_get_u32(h, "idle_ms", &idle) == ESP_OK &&
            idle >= WIFI_MANAGER_IDLE_MIN_MS && idle <= WIFI_MANAGER_IDLE_MAX_MS) {
            s_wm.idle_timeout_ms = idle;
        }
        nvs_close(h);
    } else if (err != ESP_ERR_NVS_NOT_FOUND) {
        ESP_LOGW(TAG, "doc NVS that bai: %s", esp_err_to_name(err));
    }
    wifi_mgr_rebuild_try_list();

    const esp_timer_create_args_t targs = {
        .callback = wifi_mgr_idle_fired,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "wifi_idle",
        .skip_unhandled_events = true,
    };
    err = esp_timer_create(&targs, &s_wm.idle_timer);
    if (err != ESP_OK) {
        return err;
    }

    s_wm.ready = true;
    ESP_LOGI(TAG, "san sang: %d mang trong danh sach (dau tien: %s), "
                  "idle=%u ms",
             s_wm.net_count,
             s_wm.net_count ? s_wm.nets[0].ssid : "(chua co)",
             (unsigned)s_wm.idle_timeout_ms);
    return ESP_OK;
}

/* Cat khoang trang o hai dau + bo CRLF. */
static void wifi_mgr_trim(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == '\r' || s[n - 1] == '\n' ||
                     s[n - 1] == ' ' || s[n - 1] == '\t')) {
        s[--n] = '\0';
    }
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') {
        i++;
    }
    if (i > 0) {
        memmove(s, s + i, strlen(s + i) + 1);
    }
}

esp_err_t wifi_manager_load_networks_file(const char *path)
{
    if (!s_wm.ready || path == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    FILE *f = fopen(path, "r");
    if (f == NULL) {
        ESP_LOGI(TAG, "khong co file %s — giu danh sach hien tai", path);
        return ESP_ERR_NOT_FOUND;
    }
    char *buf = malloc(WIFI_FILE_MAX_BYTES + 1);
    if (buf == NULL) {
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    size_t rd = fread(buf, 1, WIFI_FILE_MAX_BYTES, f);
    fclose(f);
    buf[rd] = '\0';

    /* Tach dong: bo dong trong va dong '#'. */
    char *lines[2 * WIFI_MANAGER_MAX_NETWORKS + 1];
    int nlines = 0;
    char *save = NULL;
    for (char *tok = strtok_r(buf, "\n", &save); tok != NULL;
         tok = strtok_r(NULL, "\n", &save)) {
        wifi_mgr_trim(tok);
        if (tok[0] == '\0' || tok[0] == '#') {
            continue;
        }
        if (nlines < (int)(sizeof(lines) / sizeof(lines[0]))) {
            lines[nlines++] = tok;
        }
    }

    wifi_net_t parsed[WIFI_MANAGER_MAX_NETWORKS];
    int count = 0;
    for (int i = 0; i < nlines && count < WIFI_MANAGER_MAX_NETWORKS;
         i += 2) {
        strlcpy(parsed[count].ssid, lines[i], sizeof(parsed[count].ssid));
        if (i + 1 < nlines) {
            strlcpy(parsed[count].password, lines[i + 1],
                    sizeof(parsed[count].password));
        } else {
            parsed[count].password[0] = '\0'; /* SSID cuoi file, khong
                                                 dong mat khau = mang mo */
        }
        count++;
    }
    free(buf);

    if (count == 0) {
        ESP_LOGW(TAG, "file %s khong co mang nao hop le — giu danh "
                      "sach cu", path);
        return ESP_ERR_INVALID_ARG;
    }
    /* GĐ5-C: file chi la DUONG PHU dev — mang vao file_nets[], danh
     * sach thu ket noi dung lai = da luu truoc, file sau. Khong con
     * ghi de danh sach da luu nhu truoc. */
    memcpy(s_wm.file_nets, parsed, sizeof(parsed));
    s_wm.file_count = count;
    wifi_mgr_rebuild_try_list();
    ESP_LOGI(TAG, "nap %d mang phu (dev) tu %s:", count, path);
    for (int i = 0; i < count; i++) {
        /* CHI log SSID — mat khau khong bao gio ra serial. */
        ESP_LOGI(TAG, "  mang %d: \"%s\"%s", i + 1, s_wm.nets[i].ssid,
                 s_wm.nets[i].password[0] ? " (co mat khau)" : " (mo)");
    }
    return ESP_OK;
}

int wifi_manager_network_count(void)
{
    return s_wm.net_count;
}

const char *wifi_manager_network_ssid(int idx)
{
    if (idx < 0 || idx >= s_wm.net_count) {
        return NULL;
    }
    return s_wm.nets[idx].ssid;
}

esp_err_t wifi_manager_set_credentials(const char *ssid, const char *password)
{
    if (!s_wm.ready || ssid == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strlen(ssid) > WIFI_MANAGER_SSID_MAX_LEN ||
        (password != NULL && strlen(password) > WIFI_MANAGER_PASS_MAX_LEN)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Tuong thich nguoc: danh sach da luu thanh dung mang nay
     * (ssid rong = xoa het). */
    if (ssid[0]) {
        strlcpy(s_wm.saved[0].ssid, ssid, sizeof(s_wm.saved[0].ssid));
        strlcpy(s_wm.saved[0].password,
                password != NULL ? password : "",
                sizeof(s_wm.saved[0].password));
        s_wm.saved_count = 1;
    } else {
        s_wm.saved_count = 0;
    }
    wifi_mgr_persist_saved();
    wifi_mgr_rebuild_try_list();
    return ESP_OK;
}

bool wifi_manager_has_credentials(void)
{
    return s_wm.ready && s_wm.saved_count > 0;
}

void wifi_manager_get_ssid(char *out, size_t out_size)
{
    if (out != NULL && out_size > 0) {
        strlcpy(out, s_wm.saved_count ? s_wm.saved[0].ssid : "", out_size);
    }
}

/* ---------------- API danh sach da luu (GĐ5-C) ---------------- */

int wifi_manager_saved_count(void)
{
    return s_wm.saved_count;
}

const char *wifi_manager_saved_ssid(int idx)
{
    if (idx < 0 || idx >= s_wm.saved_count) {
        return NULL;
    }
    return s_wm.saved[idx].ssid;
}

bool wifi_manager_saved_has_password(int idx)
{
    if (idx < 0 || idx >= s_wm.saved_count) {
        return false;
    }
    return s_wm.saved[idx].password[0] != '\0';
}

esp_err_t wifi_manager_add_network(const char *ssid, const char *password)
{
    if (!s_wm.ready || ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(ssid) > WIFI_MANAGER_SSID_MAX_LEN ||
        (password != NULL && strlen(password) > WIFI_MANAGER_PASS_MAX_LEN)) {
        return ESP_ERR_INVALID_ARG;
    }
    /* Trung SSID: cap nhat mat khau + dua len dau (uu tien cao
     * nhat). Chua co: chen dau, day mang cuoi ra neu da day 8. */
    int found = -1;
    for (int i = 0; i < s_wm.saved_count; i++) {
        if (strcmp(s_wm.saved[i].ssid, ssid) == 0) {
            found = i;
            break;
        }
    }
    if (found > 0) {
        wifi_net_t tmp = s_wm.saved[found];
        memmove(&s_wm.saved[1], &s_wm.saved[0],
                (size_t)found * sizeof(wifi_net_t));
        s_wm.saved[0] = tmp;
    } else if (found < 0) {
        int shift = s_wm.saved_count;
        if (shift >= WIFI_MANAGER_MAX_NETWORKS) {
            shift = WIFI_MANAGER_MAX_NETWORKS - 1;
        }
        memmove(&s_wm.saved[1], &s_wm.saved[0],
                (size_t)shift * sizeof(wifi_net_t));
        memset(&s_wm.saved[0], 0, sizeof(s_wm.saved[0]));
        strlcpy(s_wm.saved[0].ssid, ssid, sizeof(s_wm.saved[0].ssid));
        if (s_wm.saved_count < WIFI_MANAGER_MAX_NETWORKS) {
            s_wm.saved_count++;
        }
    }
    strlcpy(s_wm.saved[0].password, password != NULL ? password : "",
            sizeof(s_wm.saved[0].password));
    wifi_mgr_persist_saved();
    wifi_mgr_rebuild_try_list();
    ESP_LOGI(TAG, "da luu mang \"%s\" (tong %d mang da luu)", ssid,
             s_wm.saved_count);
    return ESP_OK;
}

esp_err_t wifi_manager_remove_network(const char *ssid)
{
    if (!s_wm.ready || ssid == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int i = 0; i < s_wm.saved_count; i++) {
        if (strcmp(s_wm.saved[i].ssid, ssid) == 0) {
            memmove(&s_wm.saved[i], &s_wm.saved[i + 1],
                    (size_t)(s_wm.saved_count - i - 1) *
                        sizeof(wifi_net_t));
            s_wm.saved_count--;
            wifi_mgr_persist_saved();
            wifi_mgr_rebuild_try_list();
            ESP_LOGI(TAG, "da quen mang \"%s\" (con %d mang da luu)",
                     ssid, s_wm.saved_count);
            return ESP_OK;
        }
    }
    return ESP_ERR_NOT_FOUND;
}

/* Bat dau phien ket noi tren danh sach thu nets[] hien tai.
 * Dang CONNECTED -> ngat phien cu truoc (radio dung roi khoi dong
 * lai); dang CONNECTING -> ESP_ERR_INVALID_STATE. */
static esp_err_t wifi_mgr_start_connect(void)
{
    if (s_wm.ap_on) {
        ESP_LOGW(TAG, "SoftAP dang chay — khong noi STA dong thoi");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.net_count == 0) {
        ESP_LOGW(TAG, "danh sach thu ket noi rong — chua co mang nao");
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTING) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
        (void)wifi_mgr_disconnect_internal(WIFI_MGR_OFF_MANUAL);
    }
    s_wm.want_off = false;
    s_wm.cur = 0;
    s_wm.retries = 0;
    wifi_mgr_set_state(WIFI_MGR_STATE_CONNECTING, WIFI_MGR_OFF_MANUAL);
    esp_err_t err = wifi_mgr_radio_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "bat radio loi %s", esp_err_to_name(err));
        wifi_mgr_set_state(WIFI_MGR_STATE_OFF, WIFI_MGR_OFF_FAILED);
        return err;
    }
    wifi_mgr_apply_config(s_wm.cur);
    /* Neu STA_START da qua (radio dang chay san) thi phai connect
     * truc tiep; neu radio vua start, STA_START se goi connect. Ca
     * hai duong deu an toan vi esp_wifi_connect khi dang connect chi
     * tra loi nhe va ta da co retry. */
    err = esp_wifi_connect();
    if (err != ESP_OK && err != ESP_ERR_WIFI_STATE) {
        ESP_LOGW(TAG, "esp_wifi_connect loi %s (STA_START se thu lai "
                      "neu radio vua khoi dong)", esp_err_to_name(err));
    }
    ESP_LOGI(TAG, "dang ket noi mang 1/%d: \"%s\"", s_wm.net_count,
             s_wm.nets[0].ssid);
    return ESP_OK;
}

esp_err_t wifi_manager_connect(void)
{
    if (!s_wm.ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
        wifi_manager_notify_interaction();
        return ESP_OK;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTING) {
        return ESP_OK;
    }
    /* Thu tu uu tien: mang da luu (noi thanh cong gan nhat truoc)
     * roi den mang phu tu wifi.txt. */
    wifi_mgr_rebuild_try_list();
    return wifi_mgr_start_connect();
}

esp_err_t wifi_manager_connect_saved(int idx)
{
    if (!s_wm.ready || idx < 0 || idx >= s_wm.saved_count) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTING) {
        return ESP_ERR_INVALID_STATE;
    }
    s_wm.nets[0] = s_wm.saved[idx];
    s_wm.net_count = 1;
    ESP_LOGI(TAG, "noi ngay mang da luu \"%s\"", s_wm.nets[0].ssid);
    return wifi_mgr_start_connect();
}

esp_err_t wifi_manager_connect_new(const char *ssid, const char *password)
{
    if (!s_wm.ready || ssid == NULL || ssid[0] == '\0') {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(ssid) > WIFI_MANAGER_SSID_MAX_LEN ||
        (password != NULL && strlen(password) > WIFI_MANAGER_PASS_MAX_LEN)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_wm.state == WIFI_MGR_STATE_CONNECTING) {
        return ESP_ERR_INVALID_STATE;
    }
    memset(&s_wm.nets[0], 0, sizeof(s_wm.nets[0]));
    strlcpy(s_wm.nets[0].ssid, ssid, sizeof(s_wm.nets[0].ssid));
    strlcpy(s_wm.nets[0].password, password != NULL ? password : "",
            sizeof(s_wm.nets[0].password));
    s_wm.net_count = 1;
    ESP_LOGI(TAG, "noi thu mang moi \"%s\" (chua luu — chi luu khi "
                  "noi thanh cong)", ssid);
    return wifi_mgr_start_connect();
}

static esp_err_t wifi_mgr_disconnect_internal(wifi_mgr_off_reason_t reason)
{
    if (!s_wm.ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.ap_on) {
        /* SoftAP dang phat: radio dang phuc vu AP — khong cho
         * duong tat STA dung vao (radio_started dang true cho AP,
         * radio_stop o day se giet ca phien AP). Tat AP phai qua
         * wifi_manager_ap_stop(). */
        ESP_LOGW(TAG, "bo qua disconnect STA: SoftAP dang chay");
        return ESP_ERR_INVALID_STATE;
    }
    s_wm.want_off = true;
    wifi_mgr_idle_cancel();
    if (s_wm.state != WIFI_MGR_STATE_OFF || s_wm.radio_started) {
        wifi_mgr_radio_stop();
        wifi_mgr_set_state(WIFI_MGR_STATE_OFF, reason);
    }
    return ESP_OK;
}

esp_err_t wifi_manager_disconnect(void)
{
    return wifi_mgr_disconnect_internal(WIFI_MGR_OFF_MANUAL);
}

esp_err_t wifi_manager_power_on(void)
{
    if (!s_wm.ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.ap_on) {
        /* SoftAP dang giu radio — khong bat STA song song. */
        return ESP_ERR_INVALID_STATE;
    }
    if (s_wm.state != WIFI_MGR_STATE_OFF) {
        return ESP_OK; /* da bat (ON / CONNECTING / CONNECTED) */
    }
    esp_err_t err = wifi_mgr_radio_start();
    if (err != ESP_OK) {
        return err;
    }
    s_wm.want_off = false;
    wifi_mgr_set_state(WIFI_MGR_STATE_ON, WIFI_MGR_OFF_MANUAL);
    ESP_LOGI(TAG, "da bat WiFi (radio chay, chua noi mang)");
    return ESP_OK;
}

void wifi_manager_notify_interaction(void)
{
    if (!s_wm.ready) {
        return;
    }
    s_wm.last_interaction_us = esp_timer_get_time();
    if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
        wifi_mgr_idle_arm();
    }
}

void wifi_manager_set_idle_hold(bool hold)
{
    if (!s_wm.ready || s_wm.idle_hold == hold) {
        return;
    }
    s_wm.idle_hold = hold;
    if (hold) {
        s_wm.hold_logged = false;
        /* arm() o che do giu = huy timer pending (xem idle_arm). */
        wifi_mgr_idle_arm();
        ESP_LOGI(TAG, "idle: GIU boi dich vu mang — timer tu tat "
                      "da treo (radio khong bi ngat giua phien)");
    } else {
        /* Tha giu = dem lai tu dau nhu mot tuong tac moi: neu giu
         * nguyen last_interaction cu, timer se ban gan nhu ngay
         * lap tuc sau mot phien truyen dai. */
        s_wm.last_interaction_us = esp_timer_get_time();
        if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
            wifi_mgr_idle_arm();
        }
        ESP_LOGI(TAG, "idle: THA GIU — dem lai %u ms tu dau",
                 (unsigned)s_wm.idle_timeout_ms);
    }
}

esp_err_t wifi_manager_set_idle_timeout_ms(uint32_t ms)
{
    if (!s_wm.ready || ms < WIFI_MANAGER_IDLE_MIN_MS || ms > WIFI_MANAGER_IDLE_MAX_MS) {
        return ESP_ERR_INVALID_ARG;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(WIFI_NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u32(h, "idle_ms", ms);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        s_wm.idle_timeout_ms = ms;
        if (s_wm.state == WIFI_MGR_STATE_CONNECTED) {
            wifi_mgr_idle_arm();
        }
    }
    return err;
}

uint32_t wifi_manager_get_idle_timeout_ms(void)
{
    return s_wm.idle_timeout_ms;
}

wifi_mgr_state_t wifi_manager_get_state(void)
{
    return s_wm.state;
}

uint32_t wifi_manager_idle_remaining_ms(void)
{
    if (!s_wm.ready || s_wm.state != WIFI_MGR_STATE_CONNECTED) {
        return 0;
    }
    if (s_wm.idle_hold) {
        /* Dang giu boi dich vu: dem nguoc dung yen o moc day —
         * trang WiFi khong con hien mot han chet khong co that. */
        return s_wm.idle_timeout_ms;
    }
    int64_t idle_us = esp_timer_get_time() - s_wm.last_interaction_us;
    int64_t remain_us = (int64_t)s_wm.idle_timeout_ms * 1000 - idle_us;
    if (remain_us < 0) {
        remain_us = 0;
    }
    return (uint32_t)(remain_us / 1000);
}

bool wifi_manager_get_ip(char *out, size_t out_size)
{
    if (out == NULL || out_size == 0 || s_wm.ip[0] == '\0') {
        return false;
    }
    strlcpy(out, s_wm.ip, out_size);
    return true;
}

int wifi_manager_get_rssi(void)
{
    if (s_wm.state != WIFI_MGR_STATE_CONNECTED) {
        return 0;
    }
    wifi_ap_record_t ap = {0};
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0;
    }
    return ap.rssi;
}

const char *wifi_manager_connected_ssid(void)
{
    if (s_wm.state != WIFI_MGR_STATE_CONNECTED) {
        return "";
    }
    return s_wm.nets[s_wm.cur].ssid;
}

esp_err_t wifi_manager_scan(wifi_mgr_ap_t *out, size_t max, size_t *found)
{
    if (!s_wm.ready || out == NULL || found == NULL || max == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    *found = 0;
    if (s_wm.state == WIFI_MGR_STATE_CONNECTING || s_wm.ap_on) {
        return ESP_ERR_INVALID_STATE;
    }
    bool started_here = false;
    if (!s_wm.radio_started) {
        esp_err_t err = wifi_mgr_radio_start();
        if (err != ESP_OK) {
            return err;
        }
        started_here = true;
    }
    ESP_LOGI(TAG, "quet mang xung quanh...");
    esp_err_t err = esp_wifi_scan_start(NULL, true);
    if (err == ESP_OK) {
        uint16_t num = 0;
        err = esp_wifi_scan_get_ap_num(&num);
        if (err == ESP_OK) {
            uint16_t take = num;
            if (take > WIFI_MANAGER_MAX_SCAN) {
                take = WIFI_MANAGER_MAX_SCAN;
            }
            if (take > max) {
                take = (uint16_t)max;
            }
            wifi_ap_record_t *recs = calloc(take ? take : 1,
                                            sizeof(wifi_ap_record_t));
            if (recs == NULL) {
                err = ESP_ERR_NO_MEM;
            } else {
                err = esp_wifi_scan_get_ap_records(&take, recs);
                if (err == ESP_OK) {
                    for (uint16_t i = 0; i < take; i++) {
                        strlcpy(out[i].ssid, (const char *)recs[i].ssid,
                                sizeof(out[i].ssid));
                        out[i].rssi = recs[i].rssi;
                        out[i].open = recs[i].authmode == WIFI_AUTH_OPEN;
                    }
                    *found = take;
                    ESP_LOGI(TAG, "quet xong: %u mang (hien %u)",
                             (unsigned)num, (unsigned)take);
                }
                free(recs);
            }
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "quet mang loi %s", esp_err_to_name(err));
    }
    if (started_here) {
        wifi_mgr_radio_stop();
    }
    return err;
}

/* ---------------- SoftAP (GD 6.18) ---------------- */

esp_err_t wifi_manager_ap_start(const char *ssid, const char *password)
{
    if (!s_wm.ready || ssid == NULL || ssid[0] == '\0' ||
        strlen(ssid) > WIFI_MANAGER_SSID_MAX_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (password != NULL && password[0] != '\0' &&
        (strlen(password) < 8 ||
         strlen(password) > WIFI_MANAGER_PASS_MAX_LEN)) {
        return ESP_ERR_INVALID_ARG; /* WPA2 yeu cau 8..63 ky tu */
    }
    if (s_wm.ap_on) {
        return ESP_ERR_INVALID_STATE;
    }
    /* Ha phien STA dang chay (neu co) TRUOC — AP/STA khong chay
     * cung luc. Callback OFF chay dong bo trong disconnect (cung
     * ngu canh goi): webfile STA da duoc phonelink dung truoc do,
     * nen callback khong dung vao may chu nao. Sau buoc nay moi
     * danh dau ap_on (disconnect_internal tu choi chay khi AP bat
     * — xem chut chan o do). */
    if (s_wm.state != WIFI_MGR_STATE_OFF || s_wm.radio_started) {
        ESP_LOGI(TAG, "SoftAP: tat phien STA truoc khi phat AP");
        (void)wifi_mgr_disconnect_internal(WIFI_MGR_OFF_MANUAL);
    }
    s_wm.ap_on = true;
    strlcpy(s_wm.ap_ssid, ssid, sizeof(s_wm.ap_ssid));
    s_wm.ap_stations = 0;

    esp_err_t err = wifi_mgr_radio_init_once();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SoftAP: init radio loi %s", esp_err_to_name(err));
        s_wm.ap_on = false;
        return err;
    }
    if (s_wm.ap_netif == NULL) {
        s_wm.ap_netif = esp_netif_create_default_wifi_ap();
        if (s_wm.ap_netif == NULL) {
            s_wm.ap_on = false;
            return ESP_FAIL;
        }
    }
    err = esp_wifi_set_mode(WIFI_MODE_AP);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SoftAP: set_mode AP loi %s", esp_err_to_name(err));
        s_wm.ap_on = false;
        return err;
    }
    wifi_config_t wc = {0};
    strlcpy((char *)wc.ap.ssid, ssid, sizeof(wc.ap.ssid));
    wc.ap.ssid_len = (uint8_t)strlen(ssid);
    if (password != NULL && password[0] != '\0') {
        strlcpy((char *)wc.ap.password, password, sizeof(wc.ap.password));
        wc.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        wc.ap.authmode = WIFI_AUTH_OPEN;
    }
    wc.ap.max_connection = 4;
    wc.ap.channel = 1;
    /* Ho so radio S31 cua hang (CloudZao/Metalio-E-INK4-Plus
     * docs/ap-file-transfer.md, MIT): AP chi b/g/n, tat PS, TX toi da
     * 12 dBm. Mike 01/12: thieu ho so nay iPhone vao duoc AP nhung
     * khong bao gio nhan IP (tu dat 169.254.x) — driver nhan 248 goi
     * data tu iPhone ma DHCP khong thanh. */
    (void)esp_wifi_set_protocol(WIFI_IF_AP, WIFI_PROTOCOL_11B |
                                WIFI_PROTOCOL_11G | WIFI_PROTOCOL_11N);
    err = esp_wifi_set_config(WIFI_IF_AP, &wc);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SoftAP: set_config loi %s", esp_err_to_name(err));
        s_wm.ap_on = false;
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SoftAP: esp_wifi_start loi %s",
                 esp_err_to_name(err));
        s_wm.ap_on = false;
        return err;
    }
    s_wm.radio_started = true;
    /* Mike 01/12: iPhone vao duoc AP (log "station join") nhung KHONG
     * xin duoc IP (khong co dong "DHCP server assigned"), Safari treo.
     * Giong benh STA 28/11: PS mac dinh MIN_MODEM lam chet duong du
     * lieu tren chip nay — duong STA da tat PS o radio_start, duong AP
     * khong qua do nen chua duoc tat. */
    esp_err_t ps_err = esp_wifi_set_ps(WIFI_PS_NONE);
    esp_err_t pw_err = esp_wifi_set_max_tx_power(48); /* 0,25 dBm/don vi = 12 dBm */
    ESP_LOGI(TAG, "SoftAP: set_ps(NONE)=%s, tx 12 dBm=%s",
             esp_err_to_name(ps_err), esp_err_to_name(pw_err));
    char ip[16] = "?";
    wifi_manager_ap_get_ip(ip, sizeof(ip));
    ESP_LOGI(TAG, "SoftAP DANG PHAT: \"%s\" IP=%s (WPA2=%d) — dien "
                  "thoai noi vao mang nay roi mo trang webfile",
             s_wm.ap_ssid, ip,
             (password != NULL && password[0] != '\0') ? 1 : 0);
    return ESP_OK;
}

esp_err_t wifi_manager_ap_stop(void)
{
    if (!s_wm.ap_on) {
        return ESP_OK;
    }
    esp_err_t err = esp_wifi_stop();
    /* Tra radio ve mode STA: radio_init_once chi set STA MOT lan, nen
     * thieu dong nay thi lan bat WiFi nha sau do lai khoi dong thanh
     * SoftAP (log "mode : softAP", khong bao gio noi) — Mike 01/12. */
    esp_err_t merr = esp_wifi_set_mode(WIFI_MODE_STA);
    if (merr != ESP_OK) {
        ESP_LOGW(TAG, "tra mode STA loi %s", esp_err_to_name(merr));
    }
    s_wm.radio_started = false;
    s_wm.ap_on = false;
    s_wm.ap_stations = 0;
    s_wm.ap_ssid[0] = '\0';
    /* WiFi quay ve trang thai TAT: khong tu noi lai STA — nguoi
     * dung tu bat o tile WiFi neu muon (hanh vi da chot 6.18). */
    ESP_LOGI(TAG, "SoftAP da tat (%s) — WiFi ve trang thai tat",
             esp_err_to_name(err));
    return err;
}

bool wifi_manager_ap_is_on(void)
{
    return s_wm.ap_on;
}

const char *wifi_manager_ap_ssid(void)
{
    return s_wm.ap_on ? s_wm.ap_ssid : "";
}

bool wifi_manager_ap_get_ip(char *out, size_t out_size)
{
    if (out == NULL || out_size == 0 || !s_wm.ap_on ||
        s_wm.ap_netif == NULL) {
        return false;
    }
    esp_netif_ip_info_t info;
    if (esp_netif_get_ip_info(s_wm.ap_netif, &info) != ESP_OK) {
        /* Netif chua kip co IP (vua start): IP mac dinh cua AP
         * esp_netif la 192.168.4.1. */
        strlcpy(out, "192.168.4.1", out_size);
        return true;
    }
    snprintf(out, out_size, IPSTR, IP2STR(&info.ip));
    return true;
}

int wifi_manager_ap_station_count(void)
{
    return s_wm.ap_on ? s_wm.ap_stations : 0;
}
