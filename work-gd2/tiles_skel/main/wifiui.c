// wifiui.c — xem wifiui.h. GĐ5-C: cau hinh WiFi ngay tren
// may bang ban phim cham (quyet dinh 6.14); wifi.txt chi con la
// duong phu dev.
#include "wifiui.h"
#include "phonelink.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "fb.h"
#include "fonts.h"
#include "keyboard.h"
#include "library.h"       /* LIB_MOUNT_POINT */
#include "text.h"
#include "ui.h" /* ui_back_rect, ui_rect_contains, ui_rect_t */

static const char *TAG = "wifiui";

#define BTN_X UI_MARGIN
#define BTN_W UI_CONTENT_W
#define TOGGLE_Y 158
#define TOGGLE_H 92
#define NOTE_LINE_H 34
#define BTN_H 88
#define HDR_H 34
#define SAVED_ROW_H 88
#define SAVED_STEP 96
#define SAVED_MAX_SHOW 3
#define FORGET_W 120
#define FORGET_H 48
#define APS_ROW_H 88
#define APS_STEP 96
#define APS_MAX_SHOW 4

typedef struct {
    int toggle_y;
    int note_y;
    int saved_hdr_y;
    int saved_y;
    int saved_show;
    int scan_y;
    int aps_hdr_y;
    int aps_y;
    int aps_show;
} wifi_layout_t;

static wifi_layout_t s_layout;
static bool s_layout_valid;
static int s_saved_page;

static wifi_mgr_ap_t s_aps[APS_MAX_SHOW];
static size_t s_ap_count;
static bool s_scanned;
static char s_note[160]; /* phan hoi rieng cua trang */

/* Phien noi mang MOI (tu quet) dang cho ket qua: thanh cong thi
 * wifi_manager tu luu (promote khi GOT_IP), that bai thi bao loi
 * va giu mat khau vua nhap de nguoi dung sua lai. */
static char s_pending_ssid[WIFI_MANAGER_SSID_MAX_LEN + 1];
static char s_pending_pass[WIFI_MANAGER_PASS_MAX_LEN + 1];
static bool s_pending;

static ui_rect_t btn_rect(int y, int h) {
    ui_rect_t r = {BTN_X, y, BTN_W, h};
    return r;
}

static ui_rect_t saved_row_rect(int saved_y, int i) {
    ui_rect_t r = {BTN_X, saved_y + i * SAVED_STEP, BTN_W, SAVED_ROW_H};
    return r;
}

static ui_rect_t forget_rect(int saved_y, int i) {
    ui_rect_t r = {FB_W - BTN_X - 18 - FORGET_W,
                   saved_y + i * SAVED_STEP + (SAVED_ROW_H - FORGET_H) / 2,
                   FORGET_W, FORGET_H};
    return r;
}

static ui_rect_t saved_more_rect(int saved_hdr_y) {
    ui_rect_t r = {FB_W - BTN_X - 160, saved_hdr_y - 6, 160, 42};
    return r;
}

static ui_rect_t ap_row_rect(int aps_y, size_t i) {
    ui_rect_t r = {BTN_X, aps_y + (int)i * APS_STEP, BTN_W, APS_ROW_H};
    return r;
}

static void format_status_sub(wifi_mgr_state_t st, char *out, size_t sz) {
    if (st == WIFI_MGR_STATE_CONNECTED) {
        char ip[16] = "";
        wifi_manager_get_ip(ip, sizeof(ip));
        snprintf(out, sz, "Đã nối \"%s\" · %s (%d dBm)",
                 wifi_manager_connected_ssid(), ip, wifi_manager_get_rssi());
    } else if (st == WIFI_MGR_STATE_CONNECTING) {
        snprintf(out, sz, "Đang kết nối (%d mạng đã lưu)…",
                 wifi_manager_network_count());
    } else if (st == WIFI_MGR_STATE_ON) {
        snprintf(out, sz, "Đang bật · chưa nối (%d mạng đã lưu)",
                 wifi_manager_saved_count());
    } else {
        snprintf(out, sz, "Đang tắt · %d mạng đã lưu",
                 wifi_manager_saved_count());
    }
}

/* Tinh toa do bo cuc dong tu kich thuoc that cua cac o va so dong
 * ghi chu thay vi so cung, dung chung cho render va hit-test. */
static wifi_layout_t compute_layout(void) {
    wifi_layout_t l;
    wifi_mgr_state_t st = wifi_manager_get_state();
    l.toggle_y = TOGGLE_Y;
    int y = l.toggle_y + TOGGLE_H + 8;
    l.note_y = y;
    if (s_note[0]) {
        y = text_draw_wrapped(NULL, &vi_regular_14, BTN_X, y, BTN_W,
                              NOTE_LINE_H, 2, s_note, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
        y += 6;
    } else if (st == WIFI_MGR_STATE_CONNECTED) {
        y += NOTE_LINE_H + 6;
    }

    l.saved_hdr_y = y + 4;
    l.saved_y = l.saved_hdr_y + HDR_H;
    int saved = wifi_manager_saved_count();
    int pages = (saved + SAVED_MAX_SHOW - 1) / SAVED_MAX_SHOW;
    if (pages < 1) pages = 1;
    if (s_saved_page >= pages) s_saved_page = 0;
    int rem = saved - s_saved_page * SAVED_MAX_SHOW;
    l.saved_show = rem > SAVED_MAX_SHOW ? SAVED_MAX_SHOW : (rem > 0 ? rem : 0);
    int saved_end = l.saved_y + (l.saved_show > 0
                                     ? (l.saved_show * SAVED_STEP - 8)
                                     : SAVED_ROW_H);

    l.scan_y = saved_end + 14;
    l.aps_hdr_y = l.scan_y + BTN_H + 16;
    l.aps_y = l.aps_hdr_y + HDR_H;

    int avail_aps = (FB_H - 16 - l.aps_y + 8) / APS_STEP;
    if (avail_aps < 1) avail_aps = 1;
    if (avail_aps > APS_MAX_SHOW) avail_aps = APS_MAX_SHOW;
    l.aps_show = (s_scanned && (int)s_ap_count > 0)
                     ? ((int)s_ap_count < avail_aps ? (int)s_ap_count
                                                    : avail_aps)
                     : 0;
    return l;
}

/* ---------------- Callback ban phim ---------------- */

/* Nhan mat khau WiFi cho mot SSID chua luu -> noi thu ngay. */
static void kb_wifi_pass_cb(bool ok, const char *text, void *ctx) {
    (void)ctx;
    if (!ok) {
        s_pending = false;
        snprintf(s_note, sizeof(s_note), "Đã hủy nhập mật khẩu");
        return;
    }
    snprintf(s_pending_pass, sizeof(s_pending_pass), "%s",
             text ? text : "");
    s_pending = true;
    esp_err_t err = wifi_manager_connect_new(s_pending_ssid,
                                             s_pending_pass);
    if (err == ESP_OK) {
        snprintf(s_note, sizeof(s_note), "Đang nối \"%s\"...",
                 s_pending_ssid);
    } else {
        s_pending = false;
        snprintf(s_note, sizeof(s_note), "Không bắt đầu nối được: %s",
                 esp_err_to_name(err));
    }
}

/* ---------------- Su kien WiFi (main chuyen toi) ---------------- */

void wifiui_on_wifi_event(wifi_mgr_state_t state,
                          wifi_mgr_off_reason_t reason) {
    if (!s_pending) {
        return;
    }
    if (state == WIFI_MGR_STATE_CONNECTED) {
        if (strcmp(wifi_manager_connected_ssid(), s_pending_ssid) == 0) {
            /* wifi_manager da tu dua mang nay len dau danh sach
             * da luu khi GOT_IP (promote). */
            snprintf(s_note, sizeof(s_note),
                     "Đã nối \"%s\" và lưu vào danh sách",
                     s_pending_ssid);
            ESP_LOGI(TAG, "mang moi \"%s\": noi thanh cong, da luu",
                     s_pending_ssid);
            s_pending = false;
        }
    } else if (state == WIFI_MGR_STATE_OFF &&
               reason == WIFI_MGR_OFF_FAILED) {
        snprintf(s_note, sizeof(s_note),
                 "Không nối được \"%s\" — kiểm tra mật khẩu rồi chạm "
                 "lại mạng để sửa", s_pending_ssid);
        ESP_LOGW(TAG, "mang moi \"%s\": noi THAT BAI — giu mat khau "
                      "de sua", s_pending_ssid);
        s_pending = false; /* s_pending_pass giu lai cho lan nhap sau */
    }
}

/* ---------------- Vao trang / ve ---------------- */

#define WIFI_TXT_PATH LIB_MOUNT_POINT "/wifi.txt"

void wifiui_enter(void) {
    if (library_is_mounted()) {
        esp_err_t err = wifi_manager_load_networks_file(WIFI_TXT_PATH);
        ESP_LOGI(TAG, "vao trang WiFi: nap mang phu %s -> %s "
                      "(%d mang da luu la duong chinh)",
                 WIFI_TXT_PATH, esp_err_to_name(err),
                 wifi_manager_saved_count());
    } else {
        ESP_LOGI(TAG, "vao trang WiFi: the chua mount — bo qua wifi.txt");
    }
    s_note[0] = '\0';
    s_saved_page = 0;
    s_layout_valid = false;
}

void wifiui_render(fb_t *fb) {
    wifi_mgr_state_t st = wifi_manager_get_state();
    const char *hdr_r = st == WIFI_MGR_STATE_CONNECTED ? "Đã nối"
                        : st == WIFI_MGR_STATE_CONNECTING ? "Đang nối"
                        : st == WIFI_MGR_STATE_ON ? "Đang bật" : "Đang tắt";
    ui_draw_header(fb, "WiFi", hdr_r);

    wifi_layout_t l = compute_layout();
    ui_draw_section(fb, BTN_X, 124, BTN_W, "KẾT NỐI", NULL);

    char sub[128];
    format_status_sub(st, sub, sizeof(sub));
    ui_draw_toggle_row(fb, btn_rect(l.toggle_y, TOGGLE_H), "WiFi", sub,
                       st != WIFI_MGR_STATE_OFF, false);

    if (s_note[0]) {
        text_draw_wrapped(fb, &vi_regular_14, BTN_X, l.note_y, BTN_W,
                          NOTE_LINE_H, 2, s_note, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);
    } else if (st == WIFI_MGR_STATE_CONNECTED) {
        char idle[96], ifit[96];
        snprintf(idle, sizeof(idle), "Tự tắt sau %u phút (còn ~%u giây)",
                 (unsigned)(wifi_manager_get_idle_timeout_ms() / 60000),
                 (unsigned)(wifi_manager_idle_remaining_ms() / 1000));
        text_truncate(&vi_regular_14, idle, ifit, sizeof(ifit), BTN_W);
        text_draw_top(fb, &vi_regular_14, BTN_X, l.note_y, ifit,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }

    int saved = wifi_manager_saved_count();
    int pages = (saved + SAVED_MAX_SHOW - 1) / SAVED_MAX_SHOW;
    if (pages < 1) pages = 1;
    char shdr[48];
    if (saved > SAVED_MAX_SHOW) {
        snprintf(shdr, sizeof(shdr), "MẠNG ĐÃ LƯU (%d)", saved);
        ui_draw_section(fb, BTN_X, l.saved_hdr_y, BTN_W - 170, shdr, NULL);
        char pbuf[40];
        snprintf(pbuf, sizeof(pbuf), "Trang %d/%d >", s_saved_page + 1, pages);
        ui_draw_pill(fb, saved_more_rect(l.saved_hdr_y), pbuf, false, false);
    } else {
        ui_draw_section(fb, BTN_X, l.saved_hdr_y, BTN_W, "MẠNG ĐÃ LƯU",
                        saved > 0 ? "Chạm để nối" : NULL);
    }

    if (saved == 0) {
        ui_draw_row(fb, btn_rect(l.saved_y, SAVED_ROW_H),
                    "Chưa có mạng đã lưu",
                    "Quét mạng bên dưới rồi chạm để nối + lưu", NULL, false,
                    false);
    } else {
        const char *conn_ssid = wifi_manager_connected_ssid();
        int start = s_saved_page * SAVED_MAX_SHOW;
        for (int i = 0; i < l.saved_show; i++) {
            int idx = start + i;
            const char *ssid = wifi_manager_saved_ssid(idx);
            ui_rect_t row = saved_row_rect(l.saved_y, i);
            bool is_conn = st == WIFI_MGR_STATE_CONNECTED &&
                           strcmp(conn_ssid, ssid) == 0;
            ui_draw_card_box(fb, row, false, false);
            ui_rect_t fr = forget_rect(l.saved_y, i);
            int max_lbl = fr.x - row.x - 32;
            char tbuf[64];
            text_truncate(&vi_bold_17, ssid, tbuf, sizeof(tbuf), max_lbl);
            text_draw_top(fb, &vi_bold_17, row.x + 20, row.y + 8, tbuf,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            text_draw_top(fb, &vi_regular_14, row.x + 20, row.y + 48,
                          is_conn ? "Đang kết nối" : "Đã lưu · chạm để nối",
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            ui_draw_pill(fb, fr, "Quên", false, false);
        }
    }

    ui_draw_pill(fb, btn_rect(l.scan_y, BTN_H), "Quét mạng xung quanh", true,
                 st == WIFI_MGR_STATE_CONNECTING);

    ui_draw_section(fb, BTN_X, l.aps_hdr_y, BTN_W, "MẠNG XUNG QUANH",
                    s_scanned && s_ap_count > 0 ? "Chạm để nối" : NULL);
    if (s_scanned) {
        if (s_ap_count == 0) {
            ui_draw_row(fb, btn_rect(l.aps_y, APS_ROW_H),
                        "Không tìm thấy mạng nào",
                        "Thử bấm Quét lại ở trên", NULL, false, false);
        } else {
            for (int i = 0; i < l.aps_show; i++) {
                const char *name =
                    s_aps[i].ssid[0] ? s_aps[i].ssid : "(Mạng ẩn)";
                char ap_sub[64];
                snprintf(ap_sub, sizeof(ap_sub), "%d dBm · %s", s_aps[i].rssi,
                         s_aps[i].open ? "Mạng mở" : "Có mật khẩu");
                ui_draw_row(fb, ap_row_rect(l.aps_y, (size_t)i), name, ap_sub,
                            ">", false, false);
            }
        }
    } else {
        ui_draw_row(fb, btn_rect(l.aps_y, APS_ROW_H), "Chưa quét mạng",
                    "Bấm Quét mạng xung quanh để xem danh sách", NULL, false,
                    false);
    }

    s_layout = l;
    s_layout_valid = true;
}

/* ---------------- Xu ly cham ---------------- */

wifiui_action_t wifiui_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return WIFIUI_ACT_BACK;
    }
    wifi_layout_t l = s_layout_valid ? s_layout : compute_layout();
    /* Che do "Ket noi voi dien thoai" (SoftAP) van chay khi roi trang do
     * bang nut <- (co y: phien song khi tat man). Trong luc AP phat, STA
     * khong bat duoc: power_on tra INVALID_STATE va Quet im lang — Mike
     * 01/12 gap dung vay. Bam Bat WiFi / Quet = muon dung WiFi nha ->
     * tat phien dien thoai truoc. */
    if (phonelink_is_active() &&
        (ui_rect_contains(btn_rect(l.toggle_y, TOGGLE_H), x, y) ||
         ui_rect_contains(btn_rect(l.scan_y, BTN_H), x, y))) {
        ESP_LOGI(TAG, "dang phat mang cho dien thoai -> tat de dung WiFi nha");
        phonelink_stop();
    }
    wifi_mgr_state_t st = wifi_manager_get_state();

    if (ui_rect_contains(btn_rect(l.toggle_y, TOGGLE_H), x, y)) {
        if (st == WIFI_MGR_STATE_OFF) {
            /* Cong tac nguon THAT: bat radio truoc; co mang da luu
             * thi noi luon, chua co thi de radio bat cho buoc Quet. */
            if (library_is_mounted()) {
                wifi_manager_load_networks_file(WIFI_TXT_PATH);
            }
            esp_err_t err = wifi_manager_power_on();
            if (err != ESP_OK) {
                snprintf(s_note, sizeof(s_note), "Không bật được WiFi: %s",
                         esp_err_to_name(err));
                ESP_LOGW(TAG, "bat WiFi loi %s", esp_err_to_name(err));
            } else if (wifi_manager_saved_count() > 0) {
                (void)wifi_manager_connect();
                snprintf(s_note, sizeof(s_note),
                         "Đã bật WiFi — đang nối mạng đã lưu...");
            } else {
                snprintf(s_note, sizeof(s_note),
                         "Đã bật WiFi — hãy Quét và chạm một mạng để nối");
            }
        } else {
            wifi_manager_disconnect();
            s_pending = false;
            s_note[0] = '\0';
        }
        return WIFIUI_ACT_CHANGED;
    }

    /* Mang da luu: chuyen trang neu > 3, nut Quen truoc, roi ca hang = noi ngay. */
    int saved = wifi_manager_saved_count();
    if (saved > SAVED_MAX_SHOW &&
        ui_rect_contains(saved_more_rect(l.saved_hdr_y), x, y)) {
        int pages = (saved + SAVED_MAX_SHOW - 1) / SAVED_MAX_SHOW;
        s_saved_page = (s_saved_page + 1) % pages;
        return WIFIUI_ACT_CHANGED;
    }
    int start = s_saved_page * SAVED_MAX_SHOW;
    for (int i = 0; i < l.saved_show; i++) {
        int idx = start + i;
        if (ui_rect_contains(forget_rect(l.saved_y, i), x, y)) {
            const char *ssid = wifi_manager_saved_ssid(idx);
            char name[WIFI_MANAGER_SSID_MAX_LEN + 1];
            snprintf(name, sizeof(name), "%s", ssid ? ssid : "");
            esp_err_t err = wifi_manager_remove_network(name);
            snprintf(s_note, sizeof(s_note),
                     err == ESP_OK ? "Đã quên mạng \"%s\"" : "Quên lỗi",
                     name);
            return WIFIUI_ACT_CHANGED;
        }
        if (ui_rect_contains(saved_row_rect(l.saved_y, i), x, y)) {
            if (st == WIFI_MGR_STATE_CONNECTING) {
                snprintf(s_note, sizeof(s_note),
                         "Đang kết nối — chờ xong rồi thử lại");
                return WIFIUI_ACT_CHANGED;
            }
            esp_err_t err = wifi_manager_connect_saved(idx);
            snprintf(s_note, sizeof(s_note),
                     err == ESP_OK ? "Đang nối mạng đã lưu..."
                                   : "Không nối được: bận hoặc lỗi");
            return WIFIUI_ACT_CHANGED;
        }
    }

    if (ui_rect_contains(btn_rect(l.scan_y, BTN_H), x, y)) {
        if (st == WIFI_MGR_STATE_CONNECTING) {
            /* Truoc 01/12 im lang -> Mike tuong nut Quet hong. */
            snprintf(s_note, sizeof(s_note),
                     "Đang nối mạng — chờ xong rồi quét lại");
            return WIFIUI_ACT_CHANGED;
        }
        size_t found = 0;
        esp_err_t err = wifi_manager_scan(s_aps, APS_MAX_SHOW, &found);
        if (err == ESP_OK) {
            s_ap_count = found;
            s_scanned = true;
            s_note[0] = '\0';
        } else {
            snprintf(s_note, sizeof(s_note), "Quét mạng lỗi: %s",
                     esp_err_to_name(err));
        }
        return WIFIUI_ACT_CHANGED;
    }

    /* Ket qua quet: cham SSID de noi. */
    if (s_scanned) {
        for (int i = 0; i < l.aps_show; i++) {
            if (!ui_rect_contains(ap_row_rect(l.aps_y, (size_t)i), x, y)) {
                continue;
            }
            if (st == WIFI_MGR_STATE_CONNECTING) {
                snprintf(s_note, sizeof(s_note),
                         "Đang kết nối — chờ xong rồi thử lại");
                return WIFIUI_ACT_CHANGED;
            }
            const char *ssid = s_aps[i].ssid;
            /* Da luu roi thi noi bang mat khau da luu, khong hoi lai. */
            for (int j = 0; j < saved; j++) {
                if (strcmp(wifi_manager_saved_ssid(j), ssid) == 0) {
                    esp_err_t err = wifi_manager_connect_saved(j);
                    snprintf(s_note, sizeof(s_note),
                             err == ESP_OK ? "Đang nối mạng đã lưu..."
                                           : "Không nối được");
                    return WIFIUI_ACT_CHANGED;
                }
            }
            if (s_aps[i].open) {
                snprintf(s_pending_ssid, sizeof(s_pending_ssid), "%s",
                         ssid);
                s_pending_pass[0] = '\0';
                s_pending = true;
                esp_err_t err = wifi_manager_connect_new(ssid, "");
                if (err != ESP_OK) {
                    s_pending = false;
                    snprintf(s_note, sizeof(s_note),
                             "Không bắt đầu nối được: %s",
                             esp_err_to_name(err));
                } else {
                    snprintf(s_note, sizeof(s_note),
                             "Đang nối \"%s\"...", ssid);
                }
                return WIFIUI_ACT_CHANGED;
            }
            /* Co mat khau, chua luu -> ban phim (giu mat khau cu neu
             * vua that bai voi chinh mang nay). */
            bool same_as_failed = strcmp(s_pending_ssid, ssid) == 0;
            snprintf(s_pending_ssid, sizeof(s_pending_ssid), "%s", ssid);
            const char *initial = same_as_failed ? s_pending_pass : "";
            keyboard_open("Mật khẩu WiFi", initial, KB_FIELD_PASSWORD,
                          PAGE_WIFI, kb_wifi_pass_cb, NULL);
            ESP_LOGI(TAG, "mo ban phim nhap mat khau cho \"%s\"", ssid);
            return WIFIUI_ACT_OPEN_KB;
        }
    }

    return WIFIUI_ACT_NONE;
}
