// btui.c — xem btui.h. NimBLE central: quet / ket noi / bonding.
#include "btui.h"
#include "bt_hid.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "epub.h"
#include "fonts.h"
#include "keyboard.h"
#include "nvs.h"
#include "powerman.h"
#include "reader.h"
#include "store.h"
#include "text.h"
#include "ui.h"
#include "webfile.h"

#include "host/ble_gap.h"
#include "host/ble_hs.h"
#include "host/ble_sm.h"
#include "host/ble_store.h"
#include "host/util/util.h" /* ble_hs_util_ensure_addr */
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"

/* Khai bao trong thu vien NimBLE (khong co header cong khai rieng
 * trong ban IDF nay — mau tu examples/bluetooth/nimble cua IDF). */
void ble_store_config_init(void);

static const char *TAG = "btui";

#define BT_NVS_NS "btui"
#define BT_DEV_NAME "Metalio 4 Plus"
#define BT_MAX_SCAN 16
#define BT_MAX_BONDS 8
#define BT_PASSKEY_TIMEOUT_MS 60000

typedef struct {
    ble_addr_t addr;
    char name[28];
    int rssi;
} bt_scan_dev_t;

typedef struct {
    ble_addr_t id_addr; /* dia chi dinh danh (identity) cua peer */
    char name[28];
} bt_bond_dev_t;

typedef struct {
    uint8_t count;
    bt_bond_dev_t devs[BT_MAX_BONDS];
} bt_bond_blob_t;

#define BTN_X UI_MARGIN
#define BTN_W UI_CONTENT_W
#define TOGGLE_Y 158
#define TOGGLE_H 92
#define NOTE_LINE_H 34
#define BTN_H 88
#define HDR_H 34
#define SCAN_ROW_H 88
#define SCAN_STEP 96
#define SCAN_MAX_SHOW 4
#define BOND_ROW_H 88
#define BOND_STEP 96
#define BOND_MAX_SHOW 3
#define FORGET_W 96
#define FORGET_H 48

typedef struct {
    int toggle_y;
    int note_y;
    int scan_btn_y;
    int scan_hdr_y;
    int scan_y;
    int scan_show;
    int bond_hdr_y;
    int bond_y;
    int bond_show;
} bt_layout_t;

static bt_layout_t s_bt_layout;
static bool s_bt_layout_valid;

static struct {
    bool on;            /* nguoi dung da bat (UI) */
    bool host_started;  /* nimble_port_init + host task dang chay */
    bool synced;        /* host da sync (san sang quet/noi) */
    bool scanning;
    uint8_t own_addr_type;
    SemaphoreHandle_t lock;
    bt_scan_dev_t scan[BT_MAX_SCAN];
    int scan_count;
    uint16_t conn_handle; /* BLE_HS_CONN_HANDLE_NONE neu chua noi */
    ble_addr_t conn_id_addr;
    char conn_name[28];
    bool conn_bonded;
    /* Ghep doi dang cho nguoi dung (main loop xu ly): */
    bool passkey_pending;
    int64_t passkey_since_ms;
    bool numcmp_pending;
    uint32_t numcmp_value;
    bool disp_pending;
    uint32_t disp_value;
    /* Mirror da bond (NVS) — chi main task doc/ghi. */
    bt_bond_dev_t bonds[BT_MAX_BONDS];
    int bond_count;
    int auto_off_min;
    /* Tự nối lại thiết bị đã ghép (02/12): quét nền thưa khi đang bật
     * mà chưa nối; thấy đúng địa chỉ đã bond thì nối luôn. Danh sách
     * chép từ mirror bonds lúc bắt đầu quét để host task đọc được. */
    bool bg_scan;
    bool connecting;
    int64_t bg_last_ms;
    ble_addr_t bg_addr[BT_MAX_BONDS];
    char bg_name[BT_MAX_BONDS][28];
    int bg_n;
    char note[128];
    volatile bool dirty;
} s_bt;

static void bt_lock(void) {
    if (s_bt.lock) xSemaphoreTake(s_bt.lock, portMAX_DELAY);
}
static void bt_unlock(void) {
    if (s_bt.lock) xSemaphoreGive(s_bt.lock);
}

static void bt_addr_str(const ble_addr_t *a, char *out, size_t sz) {
    snprintf(out, sz, "%02X:%02X:%02X:%02X:%02X:%02X",
             a->val[5], a->val[4], a->val[3], a->val[2], a->val[1],
             a->val[0]);
}

static int64_t bt_now_ms(void) {
    return (int64_t)(xTaskGetTickCount() * portTICK_PERIOD_MS);
}

/* ---------------- Mirror da bond (NVS "btui") ---------------- */

static void bt_bonds_save(void) {
    bt_bond_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    blob.count = (uint8_t)s_bt.bond_count;
    memcpy(blob.devs, s_bt.bonds, sizeof(blob.devs));
    nvs_handle_t h;
    if (nvs_open(BT_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_blob(h, "devs", &blob, sizeof(blob));
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static void bt_bonds_load(void) {
    s_bt.bond_count = 0;
    nvs_handle_t h;
    if (nvs_open(BT_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        bt_bond_blob_t blob;
        size_t len = sizeof(blob);
        if (nvs_get_blob(h, "devs", &blob, &len) == ESP_OK &&
            blob.count <= BT_MAX_BONDS) {
            memcpy(s_bt.bonds, blob.devs, sizeof(s_bt.bonds));
            s_bt.bond_count = blob.count;
        }
        nvs_close(h);
    }
}

/* Them/cap nhat mirror khi ENC_CHANGE bao da bond. Goi tu host task
 * nen chi ghi RAM + co dirty; NVS ghi o main loop (btui_poll). */
static bool s_bonds_dirty;
static void bt_bonds_remember(const ble_addr_t *id_addr,
                              const char *name) {
    bt_lock();
    for (int i = 0; i < s_bt.bond_count; i++) {
        if (ble_addr_cmp(&s_bt.bonds[i].id_addr, id_addr) == 0) {
            if (name && name[0]) {
                snprintf(s_bt.bonds[i].name,
                         sizeof(s_bt.bonds[i].name), "%s", name);
            }
            bt_unlock();
            s_bonds_dirty = true;
            return;
        }
    }
    if (s_bt.bond_count < BT_MAX_BONDS) {
        bt_bond_dev_t *d = &s_bt.bonds[s_bt.bond_count++];
        d->id_addr = *id_addr;
        snprintf(d->name, sizeof(d->name), "%s",
                 name && name[0] ? name : "(không tên)");
    }
    bt_unlock();
    s_bonds_dirty = true;
}

/* Xoa khoa bao mat cua mot peer khoi NimBLE store. */
static void bt_store_delete(const ble_addr_t *id_addr) {
    struct ble_store_key_sec key;
    memset(&key, 0, sizeof(key));
    key.peer_addr = *id_addr;
    (void)ble_store_delete_peer_sec(&key);
    (void)ble_store_delete_our_sec(&key);
}

/* ---------------- NimBLE host ---------------- */

static int bt_gap_event(struct ble_gap_event *event, void *arg);

static void bt_on_sync(void) {
    ble_hs_util_ensure_addr(0);
    uint8_t at = 0;
    int rc = ble_hs_id_infer_auto(0, &at);
    if (rc == 0) {
        s_bt.own_addr_type = at;
    }
    bt_lock();
    s_bt.synced = true;
    s_bt.dirty = true;
    bt_unlock();
    ESP_LOGI(TAG, "NimBLE host da sync (own_addr_type=%d)", rc == 0 ? at : -1);
}

static void bt_on_reset(int reason) {
    ESP_LOGW(TAG, "NimBLE host reset: ly do %d", reason);
    bt_lock();
    s_bt.synced = false;
    s_bt.scanning = false;
    s_bt.bg_scan = false;
    s_bt.connecting = false;
    s_bt.dirty = true;
    bt_unlock();
}

static int bt_store_status(struct ble_store_status_event *event,
                           void *arg) {
    (void)arg;
    /* Het cho trong store: ghi log, khong tu xoa (toi da 8 bond —
     * nguoi dung Quen thu cong o trang BT). */
    ESP_LOGW(TAG, "NimBLE store status: event=%d", event->event_code);
    return 0;
}

static void bt_host_task(void *param) {
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

/* Lane BLE-fix: controller init tung chet ESP_ERR_NO_MEM — ghi lai
 * tinh trang heap noi ngay truoc/sau init de lan test tren may that
 * xac nhan duoc nhu cau RAM cua controller so voi RAM con trong. */
static void bt_log_heap(const char *when) {
    ESP_LOGI(TAG,
             "heap %s: noi free=%u largest=%u | psram free=%u",
             when,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(
                 MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
}

/* Lane BLE2 (30/11): trang thai giai phong RAM cho lan init vua qua
 * — bt_enable doc de bao nguoi dung tren UI dieu gi da dong/dung. */
static bool s_freed_book;
static bool s_freed_webfile;

/* Luu vi tri doc hien tai vao store (cung du lieu save_position_now
 * cua main dung) truoc khi dong sach de giai phong RAM noi. Vi tri
 * von da duoc main luu sau MOI lan lat trang, day chi la luu chot
 * truoc khi dong. */
static void bt_save_position(void) {
    if (!reader_is_open()) return;
    store_position_t pos = {
        .valid = true,
        .chap = epub_is_open() ? epub_current_chapter() : -1,
        .offset = reader_page_offset(),
        .font_idx = reader_font_index(),
        .page = reader_page_index() + 1,
        .total = reader_total_pages(),
        .pct = reader_percent(),
    };
    snprintf(pos.path, sizeof(pos.path), "%s", reader_path());
    esp_err_t err = store_save_position(&pos);
    ESP_LOGI(TAG, "BLE: luu vi tri truoc khi dong sach: %s",
             esp_err_to_name(err));
}

/* Giai phong RAM noi theo nac (mau SoftAP/USB-MSC da chung minh):
 * nac 1 = dong sach dang mo (epub giu cau truc RAM noi; vi tri da
 * luu, mo lai bang Doc tiep ve dung trang); nac 2 = dung may chu
 * webfile neu dang chay (httpd + socket an RAM noi — WiFi STA van
 * giu nguyen, chi tat may chu chep sach). Tra true neu co dong/dung
 * gi do o nac nay. */
static bool bt_free_internal_ram(int step) {
    if (step == 1) {
        if (!reader_is_open()) return false;
        ESP_LOGI(TAG, "BLE: dong sach dang mo de giai phong RAM noi "
                      "cho controller (vi tri da luu, mo lai bang "
                      "Doc tiep)");
        bt_save_position();
        epub_close();
        reader_close();
        s_freed_book = true;
        bt_log_heap("sau khi dong sach");
        return true;
    }
    if (step == 2) {
        if (!webfile_active()) return false;
        ESP_LOGI(TAG, "BLE: dung may chu webfile de giai phong RAM "
                      "noi cho controller (WiFi STA van chay)");
        (void)webfile_stop();
        s_freed_webfile = true;
        bt_log_heap("sau khi dung webfile");
        return true;
    }
    return false;
}

static esp_err_t bt_start_host(void) {
    if (s_bt.host_started) return ESP_OK;
    s_freed_book = false;
    s_freed_webfile = false;
    bt_log_heap("truoc nimble_port_init");
    esp_err_t err = nimble_port_init();
    /* Lane BLE2: phien nang (WiFi + webfile + sach mo) lam heap noi
     * con free=35303/largest=21504 -> controller init chet
     * ESP_ERR_NO_MEM (257), trong khi boot sach largest=31744 thi
     * OK (may that 30/11). Giam tiep pool LL khong du: vong 1 da
     * giam conn 3->2, ACL 24->12, EVT 30->20 ma van fail o
     * largest=21504 — khoang thieu cua khoi lien lon nhat la ~10 KB,
     * giam ACL 12->8 chi tiet kiem ~1 KB. Thay vao do: khi init
     * fail NO_MEM thi giai phong RAM theo nac roi thu lai, dua heap
     * ve gan trang thai boot sach noi da chung minh init duoc.
     * Phien nhe khong bi dung cham gi (init dau tien OK la xong). */
    for (int step = 1; err == ESP_ERR_NO_MEM && step <= 2; step++) {
        if (!bt_free_internal_ram(step)) continue;
        ESP_LOGI(TAG, "BLE: thu lai nimble_port_init sau giai phong "
                      "nac %d", step);
        bt_log_heap("truoc nimble_port_init (thu lai)");
        err = nimble_port_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init loi %s", esp_err_to_name(err));
        bt_log_heap("sau nimble_port_init LOI");
        return err;
    }
    bt_log_heap("sau nimble_port_init OK");
    ble_hs_cfg.sync_cb = bt_on_sync;
    ble_hs_cfg.reset_cb = bt_on_reset;
    ble_hs_cfg.store_status_cb = bt_store_status;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_KEYBOARD_DISPLAY;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_mitm = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist =
        BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist =
        BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_svc_gap_init();
    (void)ble_svc_gap_device_name_set(BT_DEV_NAME);
    ble_store_config_init();
    nimble_port_freertos_init(bt_host_task);
    s_bt.host_started = true;
    ESP_LOGI(TAG, "NimBLE host da khoi dong (central, bonding+SC, "
                  "io_cap=KeyboardDisplay)");
    return ESP_OK;
}

static void bt_stop_host(void) {
    if (!s_bt.host_started) return;
    if (s_bt.scanning || s_bt.bg_scan) {
        (void)ble_gap_disc_cancel();
        s_bt.scanning = false;
        s_bt.bg_scan = false;
    }
    s_bt.connecting = false;
    bt_hid_reset();
    if (s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(s_bt.conn_handle,
                                BLE_ERR_REM_USER_CONN_TERM);
    }
    int rc = nimble_port_stop();
    if (rc == 0) {
        (void)nimble_port_deinit();
    } else {
        ESP_LOGW(TAG, "nimble_port_stop tra %d — bo qua deinit", rc);
    }
    s_bt.host_started = false;
    s_bt.synced = false;
    s_bt.conn_handle = BLE_HS_CONN_HANDLE_NONE;
    s_bt.conn_bonded = false;
    s_bt.passkey_pending = false;
    s_bt.numcmp_pending = false;
    s_bt.disp_pending = false;
    ESP_LOGI(TAG, "NimBLE host da dung");
}

/* ---------------- GAP events (host task) ---------------- */

/* Quét nền: thấy thiết bị đã ghép đang quảng bá thì nối ngay (chạy
 * trong host task — mẫu blecent của NimBLE: huỷ quét rồi connect). */
static void bt_bg_disc(const struct ble_gap_event *event) {
    if (event->disc.event_type != BLE_HCI_ADV_RPT_EVTYPE_ADV_IND &&
        event->disc.event_type != BLE_HCI_ADV_RPT_EVTYPE_DIR_IND) {
        return;
    }
    for (int i = 0; i < s_bt.bg_n; i++) {
        if (ble_addr_cmp(&s_bt.bg_addr[i], &event->disc.addr) != 0) {
            continue;
        }
        (void)ble_gap_disc_cancel();
        s_bt.bg_scan = false;
        snprintf(s_bt.conn_name, sizeof(s_bt.conn_name), "%s",
                 s_bt.bg_name[i]);
        int rc = ble_gap_connect(s_bt.own_addr_type, &event->disc.addr,
                                 10000, NULL, bt_gap_event, NULL);
        ESP_LOGI(TAG, "BLE: thay thiet bi da ghep \"%s\" — tu noi lai "
                      "(rc=%d)", s_bt.bg_name[i], rc);
        if (rc == 0) s_bt.connecting = true;
        s_bt.bg_last_ms = bt_now_ms();
        return;
    }
}

static void bt_on_disc(const struct ble_gap_event *event) {
    if (s_bt.bg_scan) {
        bt_bg_disc(event);
        return;
    }
    struct ble_hs_adv_fields fields;
    if (ble_hs_adv_parse_fields(&fields, event->disc.data,
                                event->disc.length_data) != 0) {
        return;
    }
    char name[28] = "";
    if (fields.name != NULL && fields.name_len > 0) {
        size_t n = fields.name_len;
        if (n >= sizeof(name)) n = sizeof(name) - 1;
        memcpy(name, fields.name, n);
        name[n] = '\0';
    }
    bt_lock();
    int idx = -1;
    for (int i = 0; i < s_bt.scan_count; i++) {
        if (ble_addr_cmp(&s_bt.scan[i].addr, &event->disc.addr) == 0) {
            idx = i;
            break;
        }
    }
    if (idx < 0 && s_bt.scan_count < BT_MAX_SCAN) {
        idx = s_bt.scan_count++;
        s_bt.scan[idx].addr = event->disc.addr;
        s_bt.scan[idx].name[0] = '\0';
    }
    if (idx >= 0) {
        s_bt.scan[idx].rssi = event->disc.rssi;
        if (name[0]) {
            snprintf(s_bt.scan[idx].name, sizeof(s_bt.scan[idx].name),
                     "%s", name);
        }
        s_bt.dirty = true;
    }
    bt_unlock();
    char ab[24];
    bt_addr_str(&event->disc.addr, ab, sizeof(ab));
    ESP_LOGI(TAG, "BLE quet: %s \"%s\" RSSI=%d", ab, name,
             event->disc.rssi);
}

static int bt_gap_event(struct ble_gap_event *event, void *arg) {
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_DISC:
            bt_on_disc(event);
            return 0;
        case BLE_GAP_EVENT_DISC_COMPLETE:
            bt_lock();
            s_bt.scanning = false;
            s_bt.dirty = true;
            bt_unlock();
            ESP_LOGI(TAG, "BLE quet: xong (%d thiet bi)",
                     s_bt.scan_count);
            return 0;
        case BLE_GAP_EVENT_CONNECT: {
            bt_lock();
            s_bt.connecting = false;
            s_bt.bg_last_ms = bt_now_ms();
            if (event->connect.status == 0) {
                s_bt.conn_handle = event->connect.conn_handle;
                struct ble_gap_conn_desc desc;
                if (ble_gap_conn_find(event->connect.conn_handle,
                                      &desc) == 0) {
                    s_bt.conn_id_addr = desc.peer_id_addr;
                }
                ESP_LOGI(TAG, "BLE: da ket noi handle=%u — bat dau "
                              "ghep doi (security_initiate)",
                         event->connect.conn_handle);
                int rc = ble_gap_security_initiate(
                    event->connect.conn_handle);
                if (rc != 0) {
                    ESP_LOGW(TAG, "security_initiate tra %d (co the "
                                  "peer da bond san)", rc);
                }
            } else {
                ESP_LOGW(TAG, "BLE: ket noi that bai status=%d",
                         event->connect.status);
                snprintf(s_bt.note, sizeof(s_bt.note),
                         "Kết nối thất bại (mã %d)", event->connect.status);
            }
            s_bt.dirty = true;
            bt_unlock();
            return 0;
        }
        case BLE_GAP_EVENT_DISCONNECT: {
            char ab[24];
            bt_addr_str(&event->disconnect.conn.peer_id_addr, ab,
                        sizeof(ab));
            ESP_LOGI(TAG, "BLE: ngat ket noi %s ly do=%d", ab,
                     event->disconnect.reason);
            bt_lock();
            s_bt.conn_handle = BLE_HS_CONN_HANDLE_NONE;
            s_bt.conn_bonded = false;
            s_bt.connecting = false;
            s_bt.bg_last_ms = bt_now_ms();
            bt_hid_reset();
            s_bt.conn_name[0] = '\0';
            s_bt.passkey_pending = false;
            s_bt.numcmp_pending = false;
            s_bt.disp_pending = false;
            s_bt.dirty = true;
            bt_unlock();
            return 0;
        }
        case BLE_GAP_EVENT_ENC_CHANGE: {
            bt_lock();
            if (event->enc_change.status == 0) {
                struct ble_gap_conn_desc desc = {0};
                bool bonded = false;
                if (ble_gap_conn_find(event->enc_change.conn_handle,
                                      &desc) == 0) {
                    bonded = desc.sec_state.bonded != 0;
                    s_bt.conn_id_addr = desc.peer_id_addr;
                }
                s_bt.conn_bonded = bonded;
                ESP_LOGI(TAG, "BLE: ma hoa OK (bonded=%d, auth=%d, "
                              "key_size=%d)",
                         bonded,
                         desc.sec_state.authenticated,
                         desc.sec_state.key_size);
                if (bonded) {
                    char nm[28];
                    snprintf(nm, sizeof(nm), "%s", s_bt.conn_name);
                    ble_addr_t id = s_bt.conn_id_addr;
                    bt_unlock();
                    bt_bonds_remember(&id, nm);
                    bt_lock();
                }
                /* Mã hoá xong mới dò HID: báo cáo HID đòi mã hoá. */
                bt_hid_start(event->enc_change.conn_handle);
            } else {
                ESP_LOGW(TAG, "BLE: ghep doi/ma hoa loi status=%d",
                         event->enc_change.status);
                snprintf(s_bt.note, sizeof(s_bt.note),
                         "Ghép đôi thất bại (mã %d)",
                         event->enc_change.status);
            }
            s_bt.dirty = true;
            bt_unlock();
            return 0;
        }
        case BLE_GAP_EVENT_PASSKEY_ACTION: {
            bt_lock();
            uint8_t act = event->passkey.params.action;
            ESP_LOGI(TAG, "BLE: passkey action=%d handle=%u", act,
                     event->passkey.conn_handle);
            if (act == BLE_SM_IOACT_INPUT) {
                s_bt.passkey_pending = true;
                s_bt.passkey_since_ms = bt_now_ms();
            } else if (act == BLE_SM_IOACT_NUMCMP) {
                s_bt.numcmp_pending = true;
                s_bt.numcmp_value = event->passkey.params.numcmp;
            } else if (act == BLE_SM_IOACT_DISP) {
                s_bt.disp_pending = true;
                s_bt.disp_value = event->passkey.params.numcmp;
            }
            s_bt.dirty = true;
            bt_unlock();
            return 0;
        }
        case BLE_GAP_EVENT_REPEAT_PAIRING: {
            /* Peer xin ghep lai khi da co bond cu: xoa khoa cu roi
             * cho thu lai (mau chuan cua NimBLE). */
            struct ble_gap_conn_desc desc;
            if (ble_gap_conn_find(event->repeat_pairing.conn_handle,
                                  &desc) == 0) {
                bt_store_delete(&desc.peer_id_addr);
                ESP_LOGI(TAG, "BLE: repeat pairing — da xoa bond cu, "
                              "cho phep ghep lai");
            }
            return BLE_GAP_REPEAT_PAIRING_RETRY;
        }
        case BLE_GAP_EVENT_NOTIFY_RX:
            bt_hid_on_notify(event);
            return 0;
        default:
            return 0;
    }
}

/* ---------------- Bat / tat / quet / noi ---------------- */

static esp_err_t bt_enable(void) {
    if (s_bt.lock == NULL) {
        s_bt.lock = xSemaphoreCreateMutex();
        s_bt.conn_handle = BLE_HS_CONN_HANDLE_NONE;
    }
    esp_err_t err = bt_start_host();
    if (err == ESP_OK) {
        s_bt.on = true;
        ESP_LOGI(TAG, "Bluetooth: BAT (BLE central)");
        s_bt.note[0] = '\0';
        /* Lane BLE2: neu vua phai giai phong RAM moi init duoc, bao
         * nguoi dung ngay tren trang BT (mau ghi chu cua phonelink):
         * sach da dong thi mo lai ve dung trang da luu; webfile da
         * dung thi vao trang Truyen qua WiFi bat lai. */
        if (s_freed_book && s_freed_webfile) {
            snprintf(s_bt.note, sizeof(s_bt.note),
                     "Đã đóng sách và tắt máy chủ chép sách để lấy "
                     "bộ nhớ cho Bluetooth");
        } else if (s_freed_book) {
            snprintf(s_bt.note, sizeof(s_bt.note),
                     "Đã đóng sách đang đọc để lấy bộ nhớ — mở lại "
                     "sách sẽ về đúng trang đã lưu");
        } else if (s_freed_webfile) {
            snprintf(s_bt.note, sizeof(s_bt.note),
                     "Đã tắt máy chủ chép sách để lấy bộ nhớ cho "
                     "Bluetooth — bật lại ở trang Truyền file");
        }
    }
    return err;
}

static void bt_disable(const char *why) {
    bt_stop_host();
    s_bt.on = false;
    ESP_LOGI(TAG, "Bluetooth: TAT (%s)", why);
}

static void bt_start_scan(void) {
    if (!s_bt.synced) {
        snprintf(s_bt.note, sizeof(s_bt.note),
                 "Đang khởi động Bluetooth — chờ một lát rồi quét lại");
        return;
    }
    if (s_bt.bg_scan) {
        (void)ble_gap_disc_cancel();
        s_bt.bg_scan = false;
    }
    bt_lock();
    s_bt.scan_count = 0;
    bt_unlock();
    struct ble_gap_disc_params params;
    memset(&params, 0, sizeof(params));
    params.passive = 0;
    params.filter_duplicates = 0;
    int rc = ble_gap_disc(s_bt.own_addr_type, 30000, &params,
                          bt_gap_event, NULL);
    if (rc == 0) {
        s_bt.scanning = true;
        s_bt.note[0] = '\0';
        ESP_LOGI(TAG, "BLE: bat dau quet 30 giay");
    } else {
        snprintf(s_bt.note, sizeof(s_bt.note), "Quét lỗi (mã %d)", rc);
        ESP_LOGW(TAG, "ble_gap_disc tra %d", rc);
    }
}

static void bt_connect_dev(int idx) {
    bt_lock();
    if (idx < 0 || idx >= s_bt.scan_count) {
        bt_unlock();
        return;
    }
    ble_addr_t addr = s_bt.scan[idx].addr;
    char name[28];
    snprintf(name, sizeof(name), "%s", s_bt.scan[idx].name);
    bt_unlock();
    if (s_bt.scanning || s_bt.bg_scan) {
        (void)ble_gap_disc_cancel();
        s_bt.scanning = false;
        s_bt.bg_scan = false;
    }
    snprintf(s_bt.conn_name, sizeof(s_bt.conn_name), "%s", name);
    char ab[24];
    bt_addr_str(&addr, ab, sizeof(ab));
    ESP_LOGI(TAG, "BLE: dang ket noi %s \"%s\"...", ab, name);
    int rc = ble_gap_connect(s_bt.own_addr_type, &addr, 30000, NULL,
                             bt_gap_event, NULL);
    if (rc == 0) s_bt.connecting = true;
    if (rc != 0) {
        snprintf(s_bt.note, sizeof(s_bt.note),
                 "Không bắt đầu kết nối được (mã %d)", rc);
        ESP_LOGW(TAG, "ble_gap_connect tra %d", rc);
    } else {
        snprintf(s_bt.note, sizeof(s_bt.note), "Đang kết nối \"%s\"...",
                 name[0] ? name : ab);
    }
}

/* ---------------- Ban phim passkey ---------------- */

static void bt_passkey_kb_cb(bool ok, const char *text, void *ctx) {
    (void)ctx;
    bt_lock();
    bool pending = s_bt.passkey_pending;
    uint16_t handle = s_bt.conn_handle;
    s_bt.passkey_pending = false;
    bt_unlock();
    if (!pending || handle == BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    if (!ok || text == NULL || text[0] == '\0') {
        ESP_LOGI(TAG, "BLE: nguoi dung huy nhap passkey — ngat ket noi");
        (void)ble_gap_terminate(handle, BLE_ERR_REM_USER_CONN_TERM);
        snprintf(s_bt.note, sizeof(s_bt.note), "Đã hủy ghép đôi");
        return;
    }
    /* Chi ghi so chu so, toi da 6; KHONG log gia tri passkey. */
    uint32_t val = 0;
    int digits = 0;
    for (const char *p = text; *p && digits < 6; p++) {
        if (*p >= '0' && *p <= '9') {
            val = val * 10 + (uint32_t)(*p - '0');
            digits++;
        }
    }
    struct ble_sm_io io;
    memset(&io, 0, sizeof(io));
    io.action = BLE_SM_IOACT_INPUT;
    io.passkey = val;
    int rc = ble_sm_inject_io(handle, &io);
    ESP_LOGI(TAG, "BLE: da nhap passkey (%d chu so) — inject tra %d",
             digits, rc);
    snprintf(s_bt.note, sizeof(s_bt.note), "Đã nhập mã — chờ xác thực...");
}

bool btui_passkey_pending(void) { return s_bt.passkey_pending; }

btui_action_t btui_open_passkey_keyboard(void) {
    if (!s_bt.passkey_pending) return BTUI_ACT_NONE;
    keyboard_open("Mã ghép đôi Bluetooth", "", KB_FIELD_NUMERIC,
                  PAGE_BLUETOOTH, bt_passkey_kb_cb, NULL);
    ESP_LOGI(TAG, "BLE: mo ban phim so nhap passkey");
    return BTUI_ACT_OPEN_KB;
}

/* ---------------- Vao trang / poll ---------------- */

void btui_enter(void) {
    bt_bonds_load();
    s_bt.note[0] = '\0';
    s_bt_layout_valid = false;
    ESP_LOGI(TAG, "vao trang Bluetooth: on=%d, %d thiet bi da ghep",
             (int)s_bt.on, s_bt.bond_count);
}

bool btui_is_on(void) { return s_bt.on; }

esp_err_t btui_set_enabled(bool enable) {
    if (enable == s_bt.on) {
        return ESP_OK;
    }
    if (enable) {
        return bt_enable();
    }
    bt_disable("tile Bluetooth");
    s_bt.note[0] = '\0';
    return ESP_OK;
}

bool btui_take_dirty(void) {
    bool d = s_bt.dirty;
    s_bt.dirty = false;
    return d;
}

void btui_set_auto_off_min(int minutes) { s_bt.auto_off_min = minutes; }

void btui_status_line(char *out, size_t sz) {
    if (!out || sz == 0) return;
    if (!s_bt.on) {
        snprintf(out, sz, "Đang tắt");
    } else if (s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        snprintf(out, sz, "Đã nối: %s%s",
                 s_bt.conn_name[0] ? s_bt.conn_name : "(không tên)",
                 bt_hid_report_count() > 0 ? " · nhận phím" : "");
    } else if (s_bt.scanning) {
        snprintf(out, sz, "Đang quét thiết bị…");
    } else {
        snprintf(out, sz, "Đang bật · chưa kết nối");
    }
}

/* Quét nền thưa (30 ms mỗi 1,28 s, thụ động) khi BT bật, chưa nối, có
 * thiết bị đã ghép, người dùng không đang quét; thử lại sau 5 s. */
static void bt_bg_scan_tick(void) {
    if (!s_bt.on || !s_bt.synced || s_bt.scanning || s_bt.bg_scan ||
        s_bt.connecting || s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        return;
    }
    if (bt_now_ms() - s_bt.bg_last_ms < 5000) return;
    s_bt.bg_last_ms = bt_now_ms();
    static bool loaded; /* mirror chỉ nạp NVS một lần */
    if (!loaded) {
        bt_bonds_load();
        loaded = true;
    }
    if (s_bt.bond_count == 0) return;
    bt_lock();
    s_bt.bg_n = s_bt.bond_count;
    for (int i = 0; i < s_bt.bg_n; i++) {
        s_bt.bg_addr[i] = s_bt.bonds[i].id_addr;
        snprintf(s_bt.bg_name[i], sizeof(s_bt.bg_name[i]), "%s",
                 s_bt.bonds[i].name);
    }
    bt_unlock();
    struct ble_gap_disc_params params;
    memset(&params, 0, sizeof(params));
    params.passive = 1;
    params.itvl = 0x0800;
    params.window = 0x0030;
    s_bt.bg_scan = true;
    int rc = ble_gap_disc(s_bt.own_addr_type, BLE_HS_FOREVER, &params,
                          bt_gap_event, NULL);
    if (rc != 0) {
        s_bt.bg_scan = false;
        ESP_LOGW(TAG, "BLE: quet nen tra %d", rc);
    } else {
        ESP_LOGI(TAG, "BLE: quet nen tim %d thiet bi da ghep", s_bt.bg_n);
    }
}

bool btui_poll(void) {
    bool changed = false;
    if (s_bonds_dirty) {
        s_bonds_dirty = false;
        bt_bonds_save();
        changed = true;
    }
    if (s_bt.on && s_bt.auto_off_min > 0 &&
        powerman_idle_seconds() >= (uint32_t)s_bt.auto_off_min * 60u) {
        bt_disable("tu tat theo thang idle powerman");
        changed = true;
    }
    if (s_bt.passkey_pending &&
        bt_now_ms() - s_bt.passkey_since_ms > BT_PASSKEY_TIMEOUT_MS) {
        uint16_t handle = s_bt.conn_handle;
        s_bt.passkey_pending = false;
        if (handle != BLE_HS_CONN_HANDLE_NONE) {
            (void)ble_gap_terminate(handle,
                                    BLE_ERR_REM_USER_CONN_TERM);
        }
        snprintf(s_bt.note, sizeof(s_bt.note),
                 "Hết thời gian chờ nhập mã ghép đôi");
        ESP_LOGW(TAG, "BLE: passkey het han 60s — ngat ket noi");
        changed = true;
    }
    bt_bg_scan_tick();
    if (btui_take_dirty()) {
        changed = true;
    }
    return changed;
}

/* ---------------- Ve ---------------- */

static ui_rect_t btn_rect(int y, int h) {
    ui_rect_t r = {BTN_X, y, BTN_W, h};
    return r;
}

static ui_rect_t scan_row_rect(int scan_y, int i) {
    ui_rect_t r = {BTN_X, scan_y + i * SCAN_STEP, BTN_W, SCAN_ROW_H};
    return r;
}

static ui_rect_t bond_row_rect(int bond_y, int i) {
    ui_rect_t r = {BTN_X, bond_y + i * BOND_STEP, BTN_W, BOND_ROW_H};
    return r;
}

static ui_rect_t forget_rect(int bond_y, int i) {
    ui_rect_t r = {FB_W - BTN_X - 18 - FORGET_W,
                   bond_y + i * BOND_STEP + (BOND_ROW_H - FORGET_H) / 2,
                   FORGET_W, FORGET_H};
    return r;
}

static bt_layout_t bt_compute_layout(void) {
    bt_layout_t l;
    l.toggle_y = TOGGLE_Y;
    int y = l.toggle_y + TOGGLE_H + 8;
    l.note_y = y;
    if (s_bt.note[0]) {
        y = text_draw_wrapped(NULL, &vi_regular_14, BTN_X, y, BTN_W,
                              NOTE_LINE_H, 2, s_bt.note, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
        y += 6;
    }
    l.scan_btn_y = y + 2;
    l.scan_hdr_y = l.scan_btn_y + BTN_H + 16;
    l.scan_y = l.scan_hdr_y + HDR_H;

    bt_lock();
    int sc = s_bt.scan_count;
    bt_unlock();
    int bc = s_bt.bond_count;
    int max_sc = (bc >= 3) ? 3 : SCAN_MAX_SHOW;
    l.scan_show = sc < max_sc ? sc : max_sc;

    int scan_end = l.scan_y + (l.scan_show > 0
                                   ? (l.scan_show * SCAN_STEP - 8)
                                   : SCAN_ROW_H);
    l.bond_hdr_y = scan_end + 16;
    l.bond_y = l.bond_hdr_y + HDR_H;

    int avail_b = (FB_H - 16 - l.bond_y + 8) / BOND_STEP;
    if (avail_b < 0) avail_b = 0;
    if (avail_b > BOND_MAX_SHOW) avail_b = BOND_MAX_SHOW;
    l.bond_show = bc < avail_b ? bc : avail_b;
    return l;
}

void btui_render(fb_t *fb) {
    ui_draw_header(fb, "Bluetooth", s_bt.on ? "Đang bật" : "Đang tắt");
    bt_layout_t l = bt_compute_layout();

    ui_draw_section(fb, BTN_X, 124, BTN_W, "KẾT NỐI", NULL);
    char sub[128];
    if (!s_bt.on) {
        snprintf(sub, sizeof(sub), "Đang tắt (%d thiết bị đã ghép)",
                 s_bt.bond_count);
    } else if (s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
        snprintf(sub, sizeof(sub), "Đã nối \"%s\"%s",
                 s_bt.conn_name[0] ? s_bt.conn_name : "(không tên)",
                 s_bt.conn_bonded ? " (đã ghép đôi)" : " (đang ghép đôi…)");
    } else if (!s_bt.synced) {
        snprintf(sub, sizeof(sub), "Đang khởi động Bluetooth…");
    } else if (s_bt.scanning) {
        snprintf(sub, sizeof(sub), "Đang quét thiết bị BLE…");
    } else {
        snprintf(sub, sizeof(sub), "Đang bật · chưa kết nối");
    }
    ui_draw_toggle_row(fb, btn_rect(l.toggle_y, TOGGLE_H), "Bluetooth", sub,
                       s_bt.on, false);

    if (s_bt.note[0]) {
        text_draw_wrapped(fb, &vi_regular_14, BTN_X, l.note_y, BTN_W,
                          NOTE_LINE_H, 2, s_bt.note, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);
    }

    ui_draw_pill(fb, btn_rect(l.scan_btn_y, BTN_H), "Quét thiết bị xung quanh",
                 true, !s_bt.on || s_bt.scanning);

    ui_draw_section(fb, BTN_X, l.scan_hdr_y, BTN_W, "THIẾT BỊ TÌM THẤY",
                    l.scan_show > 0 ? "Chạm để nối" : NULL);
    bt_lock();
    int show = l.scan_show < s_bt.scan_count ? l.scan_show : s_bt.scan_count;
    for (int i = 0; i < show; i++) {
        ui_rect_t row = scan_row_rect(l.scan_y, i);
        bool is_conn = s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE &&
                       ble_addr_cmp(&s_bt.scan[i].addr,
                                    &s_bt.conn_id_addr) == 0;
        char ab[24], dsub[64], rssi[20];
        bt_addr_str(&s_bt.scan[i].addr, ab, sizeof(ab));
        snprintf(dsub, sizeof(dsub), "%s%s", ab,
                 is_conn ? " · Đang nối" : "");
        snprintf(rssi, sizeof(rssi), "%d dBm", s_bt.scan[i].rssi);
        ui_draw_row(fb, row,
                    s_bt.scan[i].name[0] ? s_bt.scan[i].name : "(không tên)",
                    dsub, rssi, false, false);
    }
    bt_unlock();
    if (show == 0) {
        ui_draw_row(fb, btn_rect(l.scan_y, SCAN_ROW_H),
                    s_bt.on ? (s_bt.scanning ? "Đang tìm thiết bị…"
                                             : "Chưa thấy thiết bị nào")
                            : "Bluetooth đang tắt",
                    s_bt.on ? "Bấm Quét thiết bị để tìm thiết bị BLE"
                            : "Bật Bluetooth để bắt đầu quét",
                    NULL, false, false);
    }

    ui_draw_section(fb, BTN_X, l.bond_hdr_y, BTN_W, "ĐÃ GHÉP ĐÔI",
                    l.bond_show > 0 ? "Chạm để nối lại" : NULL);
    if (l.bond_show == 0) {
        ui_draw_row(fb, btn_rect(l.bond_y, BOND_ROW_H),
                    "Chưa ghép đôi thiết bị nào",
                    "Chạm thiết bị tìm thấy ở trên để ghép đôi (tối đa 8)",
                    NULL, false, false);
    }
    for (int i = 0; i < l.bond_show; i++) {
        ui_rect_t row = bond_row_rect(l.bond_y, i);
        ui_draw_card_box(fb, row, false, false);
        ui_rect_t fr = forget_rect(l.bond_y, i);
        int max_lbl = fr.x - row.x - 32;
        char out[48];
        text_truncate(&vi_bold_17, s_bt.bonds[i].name, out, sizeof(out),
                      max_lbl);
        text_draw_top(fb, &vi_bold_17, row.x + 20, row.y + 8, out,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        text_draw_top(fb, &vi_regular_14, row.x + 20, row.y + 48,
                      "Đã ghép · chạm để nối lại", FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        ui_draw_pill(fb, fr, "Quên", false, false);
    }

    /* Lop phu xac nhan so / hien ma (NUMCMP / DISP). */
    if (s_bt.numcmp_pending || s_bt.disp_pending) {
        ui_rect_t dlg = {36, 360, FB_W - 72, 340};
        ui_draw_card_box(fb, dlg, false, false);
        text_draw_wrapped(
            fb, &vi_bold_17, 56, dlg.y + 24, dlg.w - 40, vi_bold_17.advance_y,
            2,
            s_bt.numcmp_pending
                ? "Số trên thiết bị kia có khớp không?"
                : "Mã ghép đôi — nhập số này ở thiết bị kia",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        char num[16];
        snprintf(num, sizeof(num), "%06lu",
                 (unsigned long)(s_bt.numcmp_pending ? s_bt.numcmp_value
                                                     : s_bt.disp_value));
        text_draw_centered(fb, &vi_bold_21, FB_W / 2, dlg.y + 124, num,
                           FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        if (s_bt.numcmp_pending) {
            ui_rect_t yes = {60, dlg.y + dlg.h - 108, 260, 88};
            ui_rect_t no = {FB_W - 60 - 260, dlg.y + dlg.h - 108, 260, 88};
            ui_draw_pill(fb, yes, "Đồng ý", true, false);
            ui_draw_pill(fb, no, "Không", false, false);
        } else {
            ui_rect_t ok = {FB_W / 2 - 130, dlg.y + dlg.h - 108, 260, 88};
            ui_draw_pill(fb, ok, "Đóng", true, false);
        }
    }

    s_bt_layout = l;
    s_bt_layout_valid = true;
}

/* ---------------- Xu ly cham ---------------- */

btui_action_t btui_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return BTUI_ACT_BACK;
    }

    /* Lop phu NUMCMP / DISP uu tien truoc moi cham khac. */
    if (s_bt.numcmp_pending || s_bt.disp_pending) {
        int py = 360, ph = 340;
        if (s_bt.numcmp_pending) {
            ui_rect_t yes = {60, py + ph - 108, 260, 88};
            ui_rect_t no = {FB_W - 60 - 260, py + ph - 108, 260, 88};
            if (ui_rect_contains(yes, x, y) ||
                ui_rect_contains(no, x, y)) {
                bool accept = ui_rect_contains(yes, x, y);
                struct ble_sm_io io;
                memset(&io, 0, sizeof(io));
                io.action = BLE_SM_IOACT_NUMCMP;
                io.numcmp_accept = accept ? 1 : 0;
                uint16_t handle = s_bt.conn_handle;
                s_bt.numcmp_pending = false;
                if (handle != BLE_HS_CONN_HANDLE_NONE) {
                    int rc = ble_sm_inject_io(handle, &io);
                    ESP_LOGI(TAG, "BLE: NUMCMP %s — inject tra %d",
                             accept ? "DONG Y" : "TU CHOI", rc);
                }
                return BTUI_ACT_CHANGED;
            }
        } else {
            ui_rect_t ok = {FB_W / 2 - 130, py + ph - 108, 260, 88};
            if (ui_rect_contains(ok, x, y)) {
                s_bt.disp_pending = false;
                return BTUI_ACT_CHANGED;
            }
        }
        return BTUI_ACT_NONE;
    }

    bt_layout_t l = s_bt_layout_valid ? s_bt_layout : bt_compute_layout();

    if (ui_rect_contains(btn_rect(l.toggle_y, TOGGLE_H), x, y)) {
        if (!s_bt.on) {
            esp_err_t err = bt_enable();
            if (err != ESP_OK) {
                snprintf(s_bt.note, sizeof(s_bt.note),
                         "Bật Bluetooth lỗi: %s", esp_err_to_name(err));
            }
            /* Khi OK: bt_enable da tu dat note (rong, hoac ghi chu
             * Lane BLE2 neu vua giai phong RAM). */
        } else {
            bt_disable("nguoi dung tat");
            s_bt.note[0] = '\0';
        }
        return BTUI_ACT_CHANGED;
    }

    if (ui_rect_contains(btn_rect(l.scan_btn_y, BTN_H), x, y)) {
        if (s_bt.on && !s_bt.scanning) {
            bt_start_scan();
        }
        return BTUI_ACT_CHANGED;
    }

    /* Hang quet: cham = noi (dang noi dung thiet bi do = ngat). */
    bt_lock();
    int show = l.scan_show < s_bt.scan_count ? l.scan_show : s_bt.scan_count;
    bt_unlock();
    for (int i = 0; i < show; i++) {
        if (!ui_rect_contains(scan_row_rect(l.scan_y, i), x, y)) continue;
        if (!s_bt.on) return BTUI_ACT_NONE;
        bt_lock();
        bool is_conn = s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE &&
                       i < s_bt.scan_count &&
                       ble_addr_cmp(&s_bt.scan[i].addr,
                                    &s_bt.conn_id_addr) == 0;
        uint16_t handle = s_bt.conn_handle;
        bt_unlock();
        if (is_conn) {
            (void)ble_gap_terminate(handle,
                                    BLE_ERR_REM_USER_CONN_TERM);
            snprintf(s_bt.note, sizeof(s_bt.note), "Đã ngắt kết nối");
            return BTUI_ACT_CHANGED;
        }
        if (s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            snprintf(s_bt.note, sizeof(s_bt.note),
                     "Đang nối thiết bị khác — ngắt trước đã");
            return BTUI_ACT_CHANGED;
        }
        bt_connect_dev(i);
        return BTUI_ACT_CHANGED;
    }

    /* Hang da ghep: Quen. */
    int bshow = l.bond_show < s_bt.bond_count ? l.bond_show : s_bt.bond_count;
    for (int i = 0; i < bshow; i++) {
        if (ui_rect_contains(forget_rect(l.bond_y, i), x, y)) {
            ble_addr_t id = s_bt.bonds[i].id_addr;
            char name[28];
            snprintf(name, sizeof(name), "%s", s_bt.bonds[i].name);
            if (s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE &&
                ble_addr_cmp(&id, &s_bt.conn_id_addr) == 0) {
                (void)ble_gap_terminate(s_bt.conn_handle,
                                        BLE_ERR_REM_USER_CONN_TERM);
            }
            if (s_bt.host_started) {
                bt_store_delete(&id);
            }
            memmove(&s_bt.bonds[i], &s_bt.bonds[i + 1],
                    (size_t)(s_bt.bond_count - i - 1) *
                        sizeof(bt_bond_dev_t));
            s_bt.bond_count--;
            bt_bonds_save();
            snprintf(s_bt.note, sizeof(s_bt.note),
                     "Đã quên \"%s\"", name);
            ESP_LOGI(TAG, "BLE: da quen thiet bi \"%s\"", name);
            return BTUI_ACT_CHANGED;
        }
        if (ui_rect_contains(bond_row_rect(l.bond_y, i), x, y)) {
            /* Cham hang da ghep: thu ket noi lai theo dia chi dinh
             * danh (chi duoc khi dia chi la public/random-static —
             * thiet bi dung RPA se khong noi lai duoc tu dia chi
             * nay; khi do quet lai la duong chac chan). */
            if (!s_bt.on || s_bt.conn_handle != BLE_HS_CONN_HANDLE_NONE) {
                return BTUI_ACT_NONE;
            }
            ble_addr_t addr = s_bt.bonds[i].id_addr;
            snprintf(s_bt.conn_name, sizeof(s_bt.conn_name), "%s",
                     s_bt.bonds[i].name);
            int rc = ble_gap_connect(s_bt.own_addr_type, &addr, 30000,
                                     NULL, bt_gap_event, NULL);
            snprintf(s_bt.note, sizeof(s_bt.note),
                     rc == 0 ? "Đang nối lại..." : "Không nối lại được — hãy Quét");
            return BTUI_ACT_CHANGED;
        }
    }
    return BTUI_ACT_NONE;
}
