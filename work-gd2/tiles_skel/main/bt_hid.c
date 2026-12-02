// bt_hid.c — xem bt_hid.h.
#include "bt_hid.h"

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "host/ble_gatt.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "os/os_mbuf.h"

static const char *TAG = "bt_hid";

#define UUID_HID_SVC 0x1812
#define UUID_REPORT 0x2A4D
#define UUID_CCCD 0x2902
#define MAX_REPORTS 8
#define REPORT_MAX 16

typedef struct {
    uint16_t def_handle;
    uint16_t val_handle;
    uint16_t cccd;
    bool notify;
    uint8_t last[REPORT_MAX]; /* report trước — để bắt cạnh nhấn */
    uint8_t last_len;
} hid_report_t;

static struct {
    uint16_t conn;
    uint16_t svc_start, svc_end;
    bool svc_found;
    hid_report_t rep[MAX_REPORTS];
    int count;      /* số Report 0x2A4D tìm thấy */
    int cur;        /* report đang dò CCCD/ghi */
    int subscribed; /* số report đã ghi CCCD OK */
} s_hid = {.conn = BLE_HS_CONN_HANDLE_NONE};

static QueueHandle_t s_keyq;

static void push_key(int k, const char *why) {
    if (!s_keyq) return;
    uint8_t v = (uint8_t)k;
    (void)xQueueSend(s_keyq, &v, 0);
    ESP_LOGI(TAG, "phim -> %s (%s)", k == BT_KEY_NEXT ? "TRANG SAU" :
             "TRANG TRUOC", why);
}

int bt_hid_take_key(void) {
    uint8_t v;
    if (s_keyq && xQueueReceive(s_keyq, &v, 0) == pdTRUE) return v;
    return BT_KEY_NONE;
}

int bt_hid_report_count(void) { return s_hid.subscribed; }

void bt_hid_reset(void) {
    memset(&s_hid, 0, sizeof(s_hid));
    s_hid.conn = BLE_HS_CONN_HANDLE_NONE;
}

/* ---------------- Bảng phím ----------------
 * Mã phím HID (Keyboard page 0x07) và usage Consumer (page 0x0C) mà
 * remote lật trang hay gửi. Remote kiểu "nút chụp ảnh" gửi Vol+/Vol−. */
static int map_keyboard(uint8_t k) {
    switch (k) {
        case 0x4F: /* → */
        case 0x51: /* ↓ */
        case 0x4E: /* Page Down */
        case 0x2C: /* Space */
        case 0x28: /* Enter */
            return BT_KEY_NEXT;
        case 0x50: /* ← */
        case 0x52: /* ↑ */
        case 0x4B: /* Page Up */
        case 0x2A: /* Backspace */
            return BT_KEY_PREV;
        default:
            return BT_KEY_NONE;
    }
}

static int map_consumer(uint16_t u) {
    switch (u) {
        case 0x00E9: /* Volume + */
        case 0x00B5: /* Next track */
        case 0x00CD: /* Play/Pause — remote 1 nút */
            return BT_KEY_NEXT;
        case 0x00EA: /* Volume − */
        case 0x00B6: /* Previous track */
            return BT_KEY_PREV;
        default:
            return BT_KEY_NONE;
    }
}

static bool key_in(const uint8_t *keys, int n, uint8_t k) {
    for (int i = 0; i < n; i++) {
        if (keys[i] == k) return true;
    }
    return false;
}

void bt_hid_on_notify(const struct ble_gap_event *event) {
    if (event->notify_rx.conn_handle != s_hid.conn) return;
    hid_report_t *r = NULL;
    for (int i = 0; i < s_hid.count; i++) {
        if (s_hid.rep[i].val_handle == event->notify_rx.attr_handle) {
            r = &s_hid.rep[i];
            break;
        }
    }
    uint8_t buf[REPORT_MAX] = {0};
    int len = OS_MBUF_PKTLEN(event->notify_rx.om);
    if (len > REPORT_MAX) len = REPORT_MAX;
    if (len > 0) os_mbuf_copydata(event->notify_rx.om, 0, len, buf);
    char hex[3 * REPORT_MAX + 1] = "";
    for (int i = 0; i < len; i++) {
        snprintf(hex + 3 * i, 4, "%02x ", buf[i]);
    }
    ESP_LOGI(TAG, "report handle=%u len=%d: %s",
             event->notify_rx.attr_handle, len, hex);
    if (!r) return;

    if (len >= 8) {
        /* Bàn phím: phím ở byte 2..7; phím nào chưa có ở report
         * trước là vừa nhấn. */
        for (int i = 2; i < 8; i++) {
            uint8_t k = buf[i];
            if (k == 0 || (r->last_len >= 8 && key_in(r->last + 2, 6, k)))
                continue;
            int act = map_keyboard(k);
            if (act) {
                char why[24];
                snprintf(why, sizeof(why), "ban phim 0x%02x", k);
                push_key(act, why);
            }
        }
    } else if (len >= 1) {
        uint16_t u = buf[0] | (len >= 2 ? (uint16_t)buf[1] << 8 : 0);
        uint16_t prev = 0;
        if (r->last_len >= 1) {
            prev = r->last[0] | (r->last_len >= 2 ? (uint16_t)r->last[1] << 8 : 0);
        }
        if (u != 0 && u != prev) {
            int act = map_consumer(u);
            if (act) {
                char why[24];
                snprintf(why, sizeof(why), "consumer 0x%04x", u);
                push_key(act, why);
            }
        }
    }
    memcpy(r->last, buf, len);
    r->last_len = (uint8_t)len;
}

/* ---------------- Dò GATT (chuỗi tuần tự) ---------------- */

static void subscribe_next(void);

static int on_cccd_written(uint16_t conn, const struct ble_gatt_error *err,
                           struct ble_gatt_attr *attr, void *arg) {
    (void)attr;
    (void)arg;
    if (conn != s_hid.conn) return 0;
    hid_report_t *r = &s_hid.rep[s_hid.cur];
    if (err->status == 0) {
        s_hid.subscribed++;
        ESP_LOGI(TAG, "da dang ky report val=%u (cccd=%u)", r->val_handle,
                 r->cccd);
    } else {
        ESP_LOGW(TAG, "ghi CCCD %u loi status=%d", r->cccd, err->status);
    }
    s_hid.cur++;
    subscribe_next();
    return 0;
}

static int on_dsc(uint16_t conn, const struct ble_gatt_error *err,
                  uint16_t chr_val_handle, const struct ble_gatt_dsc *dsc,
                  void *arg) {
    (void)chr_val_handle;
    (void)arg;
    if (conn != s_hid.conn) return 0;
    hid_report_t *r = &s_hid.rep[s_hid.cur];
    if (err->status == 0) {
        if (ble_uuid_u16(&dsc->uuid.u) == UUID_CCCD && r->cccd == 0) {
            r->cccd = dsc->handle;
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "do descriptor loi status=%d", err->status);
    }
    if (r->cccd) {
        static const uint8_t on[2] = {1, 0};
        int rc = ble_gattc_write_flat(conn, r->cccd, on, sizeof(on),
                                      on_cccd_written, NULL);
        if (rc == 0) return 0;
        ESP_LOGW(TAG, "write_flat CCCD tra %d", rc);
    }
    s_hid.cur++;
    subscribe_next();
    return 0;
}

/* Lần lượt từng report có NOTIFY: dò descriptor trong khoảng
 * (val_handle, def_handle của đặc tính kế) để tìm CCCD, ghi 0x0001. */
static void subscribe_next(void) {
    while (s_hid.cur < s_hid.count && !s_hid.rep[s_hid.cur].notify) {
        s_hid.cur++;
    }
    if (s_hid.cur >= s_hid.count) {
        ESP_LOGI(TAG, "HID san sang: %d/%d report da dang ky",
                 s_hid.subscribed, s_hid.count);
        return;
    }
    hid_report_t *r = &s_hid.rep[s_hid.cur];
    uint16_t end = s_hid.svc_end;
    if (s_hid.cur + 1 < s_hid.count) {
        end = s_hid.rep[s_hid.cur + 1].def_handle - 1;
    }
    if (end <= r->val_handle) {
        /* Không có chỗ cho descriptor — bỏ qua report này. */
        s_hid.cur++;
        subscribe_next();
        return;
    }
    int rc = ble_gattc_disc_all_dscs(s_hid.conn, r->val_handle, end, on_dsc,
                                     NULL);
    if (rc != 0) {
        ESP_LOGW(TAG, "disc_all_dscs tra %d", rc);
        s_hid.cur++;
        subscribe_next();
    }
}

static int on_chr(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_chr *chr, void *arg) {
    (void)arg;
    if (conn != s_hid.conn) return 0;
    if (err->status == 0) {
        /* Giữ MỌI đặc tính (để tính khoảng descriptor đúng), nhưng
         * chỉ Report có NOTIFY mới được đăng ký. */
        if (s_hid.count < MAX_REPORTS) {
            hid_report_t *r = &s_hid.rep[s_hid.count++];
            r->def_handle = chr->def_handle;
            r->val_handle = chr->val_handle;
            r->notify = ble_uuid_u16(&chr->uuid.u) == UUID_REPORT &&
                        (chr->properties & BLE_GATT_CHR_PROP_NOTIFY);
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE) {
        ESP_LOGW(TAG, "do dac tinh loi status=%d", err->status);
        return 0;
    }
    ESP_LOGI(TAG, "dich vu HID co %d dac tinh", s_hid.count);
    s_hid.cur = 0;
    subscribe_next();
    return 0;
}

static int on_svc(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_svc *svc, void *arg) {
    (void)arg;
    if (conn != s_hid.conn) return 0;
    if (err->status == 0) {
        if (!s_hid.svc_found) {
            s_hid.svc_found = true;
            s_hid.svc_start = svc->start_handle;
            s_hid.svc_end = svc->end_handle;
        }
        return 0;
    }
    if (err->status != BLE_HS_EDONE && err->status != BLE_HS_ENOTCONN) {
        ESP_LOGW(TAG, "do dich vu loi status=%d", err->status);
    }
    if (!s_hid.svc_found) {
        ESP_LOGI(TAG, "thiet bi khong co dich vu HID (0x1812) — "
                      "khong nhan phim");
        return 0;
    }
    ESP_LOGI(TAG, "dich vu HID: handle %u..%u", s_hid.svc_start,
             s_hid.svc_end);
    int rc = ble_gattc_disc_all_chrs(conn, s_hid.svc_start, s_hid.svc_end,
                                     on_chr, NULL);
    if (rc != 0) ESP_LOGW(TAG, "disc_all_chrs tra %d", rc);
    return 0;
}

void bt_hid_start(uint16_t conn_handle) {
    if (!s_keyq) s_keyq = xQueueCreate(8, sizeof(uint8_t));
    if (s_hid.conn == conn_handle && s_hid.svc_found) return; /* đã dò */
    bt_hid_reset();
    s_hid.conn = conn_handle;
    static const ble_uuid16_t hid = BLE_UUID16_INIT(UUID_HID_SVC);
    int rc = ble_gattc_disc_svc_by_uuid(conn_handle, &hid.u, on_svc, NULL);
    if (rc != 0) ESP_LOGW(TAG, "disc_svc_by_uuid tra %d", rc);
}
