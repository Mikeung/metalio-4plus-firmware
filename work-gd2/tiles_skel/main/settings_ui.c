// settings_ui.c — xem settings_ui.h. Phong cách vẽ bám library.c /
// readcfg.c (tiêu đề + "←", hàng viền xám, dải cạnh lật trang).
#include "settings_ui.h"

#include <stdio.h>
#include <string.h>

#include "btnmap.h"
#include "devcode.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "fonts.h"
#include "fw_version.h"
#include "library.h"
#include "otaupd.h"
#include "periph.h"
#include "portal_client.h"
#include "sleepui.h"
#include "text.h"
#include "timesync.h"
#include "ui.h"
#include "wifi_manager.h"

static const char *TAG = "settings";

#define S_MARGIN UI_MARGIN
#define S_CONTENT_W UI_CONTENT_W
#define S_ROW_H 90
#define S_ROW_GAP 8
#define S_ROWS_PER_PAGE 7
#define S_PAGE_BTN_Y 1094
#define S_PAGE_BTN_W 210
#define S_PAGE_BTN_H 88
#define S_OTA_DEFAULT_Y 774
#define S_OTA_H 112

static int s_about_ota_y = S_OTA_DEFAULT_Y;

typedef enum {
    IT_SCREEN_OFF = 0,
    IT_LOCK,
    IT_DEEP_SLEEP,
    IT_WIFI_OFF,
    IT_BT_OFF,
    IT_FULL_REFRESH,
    IT_TZ,
    IT_SCREENSAVER,
    IT_FONT,
    IT_TOUCHMAP,
    IT_LAYOUT,
    IT_BUTTONS,
    IT_TTS,
    IT_ABOUT,
    IT_COUNT
} item_t;

static store_settings_t *s_cfg;
static void (*s_on_changed)(const char *what);
static int s_page;
static int s_highlight;

static const uint16_t MIN_STEPS[] = {0, 1, 2, 3, 5, 10, 15, 30};
#define MIN_STEPS_N (sizeof(MIN_STEPS) / sizeof(MIN_STEPS[0]))
static const uint8_t FR_STEPS[] = {0, 5, 10, 15, 20, 30};
#define FR_STEPS_N (sizeof(FR_STEPS) / sizeof(FR_STEPS[0]))

static uint16_t next_min_step(uint16_t cur) {
    for (unsigned i = 0; i < MIN_STEPS_N; i++) {
        if (MIN_STEPS[i] == cur) {
            return MIN_STEPS[(i + 1) % MIN_STEPS_N];
        }
    }
    return MIN_STEPS[0];
}

static uint8_t next_fr_step(uint8_t cur) {
    for (unsigned i = 0; i < FR_STEPS_N; i++) {
        if (FR_STEPS[i] == cur) {
            return FR_STEPS[(i + 1) % FR_STEPS_N];
        }
    }
    return FR_STEPS[0];
}

static void fmt_minutes(char *out, size_t n, uint16_t min) {
    if (min == 0) {
        snprintf(out, n, "Tắt");
    } else {
        snprintf(out, n, "%u phút", min);
    }
}

static const char *item_label(item_t it) {
    switch (it) {
        case IT_SCREEN_OFF: return "Tự tắt màn hình";
        case IT_LOCK: return "Khoá màn hình";
        case IT_DEEP_SLEEP: return "Tự ngủ sâu";
        case IT_WIFI_OFF: return "WiFi tự tắt sau";
        case IT_BT_OFF: return "Bluetooth tự tắt sau";
        case IT_FULL_REFRESH: return "Làm mới toàn phần mỗi";
        case IT_TZ: return "Múi giờ hiển thị";
        case IT_SCREENSAVER: return "Màn hình ngủ";
        case IT_FONT: return "Font chữ";
        case IT_TOUCHMAP: return "Vùng chạm khi đọc";
        case IT_LAYOUT: return "Trình bày đọc sách";
        case IT_BUTTONS: return "Nút bấm";
        case IT_TTS: return "Đọc to (TTS)";
        case IT_ABOUT: return "Thông tin máy";
        default: return "?";
    }
}

static void item_value(item_t it, char *out, size_t n) {
    if (!s_cfg) {
        snprintf(out, n, "—");
        return;
    }
    switch (it) {
        case IT_SCREEN_OFF: fmt_minutes(out, n, s_cfg->screen_off_min); break;
        case IT_LOCK: fmt_minutes(out, n, s_cfg->lock_min); break;
        case IT_DEEP_SLEEP: fmt_minutes(out, n, s_cfg->deep_sleep_min); break;
        case IT_WIFI_OFF: fmt_minutes(out, n, s_cfg->wifi_off_min); break;
        case IT_BT_OFF: fmt_minutes(out, n, s_cfg->bt_off_min); break;
        case IT_FULL_REFRESH:
            if (s_cfg->full_refresh == 0) {
                snprintf(out, n, "Tắt");
            } else {
                snprintf(out, n, "%u lượt lật", s_cfg->full_refresh);
            }
            break;
        case IT_TZ: snprintf(out, n, "UTC%+d", s_cfg->tz_offset_h); break;
        case IT_SCREENSAVER:
            snprintf(out, n, "%s", sleep_mode_name(s_cfg->screensaver_mode));
            break;
        /* Ky tu U+203A khong co trong bo 303 glyph cua font UI -> dung '>' */
        case IT_FONT: snprintf(out, n, "Mở >"); break;
        case IT_TOUCHMAP: snprintf(out, n, "Mở >"); break;
        case IT_LAYOUT: snprintf(out, n, "Mở >"); break;
        case IT_BUTTONS:
            snprintf(out, n, "%s >", btn_profile_name(btnmap_profile()));
            break;
        case IT_TTS: snprintf(out, n, "Mở >"); break;
        case IT_ABOUT: snprintf(out, n, "Xem >"); break;
        default: snprintf(out, n, "—"); break;
    }
}

void settings_bind(store_settings_t *live,
                   void (*on_changed)(const char *what)) {
    s_cfg = live;
    s_on_changed = on_changed;
}

void settings_enter(void) {
    s_page = 0;
    s_highlight = 0;
    ESP_LOGI(TAG, "vao trang Cai dat (%d muc)", (int)IT_COUNT);
}

static int settings_pages(void) {
    int p = (IT_COUNT + S_ROWS_PER_PAGE - 1) / S_ROWS_PER_PAGE;
    return p < 1 ? 1 : p;
}

static ui_rect_t settings_row_rect(int page, int slot) {
    /* Trang 0: 5 muc nhom 1 (slot 0..4), 2 muc nhom 2 (slot 5..6).
     * Trang 1: 6 muc nhom 1 (slot 0..5), 1 muc nhom 2 (slot 6). */
    int split = (page == 0) ? 5 : 6;
    int y = 162 + slot * (S_ROW_H + S_ROW_GAP);
    if (slot >= split) {
        y += 50;  /* khoang cho tieu de nhom thu 2 */
    }
    ui_rect_t r = {S_MARGIN, y, S_CONTENT_W, S_ROW_H};
    return r;
}

static ui_rect_t prev_page_rect(void) {
    ui_rect_t r = {S_MARGIN, S_PAGE_BTN_Y, S_PAGE_BTN_W, S_PAGE_BTN_H};
    return r;
}

static ui_rect_t next_page_rect(void) {
    ui_rect_t r = {FB_W - S_MARGIN - S_PAGE_BTN_W, S_PAGE_BTN_Y, S_PAGE_BTN_W,
                   S_PAGE_BTN_H};
    return r;
}

static const char *item_subtitle(item_t it) {
    switch (it) {
        case IT_SCREEN_OFF: return "Thời gian chờ tắt màn hình";
        case IT_LOCK: return "Thời gian chờ khoá máy";
        case IT_DEEP_SLEEP: return "Thời gian chờ ngủ sâu tiết kiệm pin";
        case IT_WIFI_OFF: return "Tự tắt WiFi khi không dùng";
        case IT_BT_OFF: return "Tự tắt Bluetooth khi không dùng";
        case IT_FULL_REFRESH: return "Làm mới toàn phần khi đọc sách";
        case IT_TZ: return "Lệch múi giờ so với UTC";
        case IT_SCREENSAVER: return "Hiển thị khi máy tắt màn hình";
        case IT_FONT: return "Chọn font chữ đọc sách trên thẻ";
        case IT_TOUCHMAP: return "Bố trí vùng chạm màn hình đọc";
        case IT_LAYOUT: return "Lề, giãn dòng, giãn chữ";
        case IT_BUTTONS: return "Gán nút âm lượng & phím mặt trước";
        case IT_TTS: return "Giọng đọc to, tốc độ, âm lượng";
        case IT_ABOUT: return "Phiên bản, pin, thẻ SD, bộ nhớ";
        default: return "";
    }
}

void settings_render(fb_t *fb) {
    char pstr[24];
    snprintf(pstr, sizeof(pstr), "Trang %d/%d", s_page + 1, settings_pages());
    ui_draw_header(fb, "Cài đặt", pstr);

    if (s_page == 0) {
        ui_draw_section(fb, S_MARGIN, 128, S_CONTENT_W, "NGUỒN & TỰ TẮT",
                        NULL);
        ui_rect_t r5 = settings_row_rect(0, 5);
        ui_draw_section(fb, S_MARGIN, r5.y - 34, S_CONTENT_W,
                        "HIỂN THỊ & ĐỒNG HỒ", NULL);
    } else {
        ui_draw_section(fb, S_MARGIN, 128, S_CONTENT_W,
                        "ĐỌC SÁCH & GIAO DIỆN", NULL);
        ui_rect_t r6 = settings_row_rect(1, 6);
        ui_draw_section(fb, S_MARGIN, r6.y - 34, S_CONTENT_W, "HỆ THỐNG",
                        NULL);
    }

    int base = s_page * S_ROWS_PER_PAGE;
    for (int r = 0; r < S_ROWS_PER_PAGE; r++) {
        int idx = base + r;
        if (idx >= IT_COUNT) {
            break;
        }
        ui_rect_t row = settings_row_rect(s_page, r);
        char val[64];
        item_value((item_t)idx, val, sizeof(val));
        ui_draw_row(fb, row, item_label((item_t)idx),
                    item_subtitle((item_t)idx), val, idx == s_highlight, false);
    }

    int pages = settings_pages();
    ui_draw_pill(fb, prev_page_rect(), "← Trước", false, s_page <= 0);
    ui_draw_pill(fb, next_page_rect(), "Sau →", false, s_page + 1 >= pages);
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, S_PAGE_BTN_Y + 26, pstr,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

/* Đổi giá trị của 1 mục (quay vòng nấc). Trả true nếu là mục có giá
 * trị (đã đổi + đã gọi callback); false nếu là mục điều hướng. */
static bool cycle_item(item_t it) {
    if (!s_cfg) {
        return false;
    }
    const char *what = item_label(it);
    switch (it) {
        case IT_SCREEN_OFF:
            s_cfg->screen_off_min = next_min_step(s_cfg->screen_off_min);
            break;
        case IT_LOCK:
            s_cfg->lock_min = next_min_step(s_cfg->lock_min);
            break;
        case IT_DEEP_SLEEP:
            s_cfg->deep_sleep_min = next_min_step(s_cfg->deep_sleep_min);
            if (s_cfg->deep_sleep_min == 0) {
                ESP_LOGW(TAG, "ngu sau: nguoi dung chon TAT — may se "
                              "khong bao gio tu ngu sau (chi tat man "
                              "hinh/khoa)");
            }
            break;
        case IT_WIFI_OFF:
            s_cfg->wifi_off_min = next_min_step(s_cfg->wifi_off_min);
            break;
        case IT_BT_OFF:
            s_cfg->bt_off_min = next_min_step(s_cfg->bt_off_min);
            break;
        case IT_FULL_REFRESH:
            s_cfg->full_refresh = next_fr_step(s_cfg->full_refresh);
            break;
        case IT_TZ:
            s_cfg->tz_offset_h =
                (int8_t)(s_cfg->tz_offset_h >= 14
                             ? -12
                             : s_cfg->tz_offset_h + 1);
            break;
        case IT_SCREENSAVER:
            s_cfg->screensaver_mode =
                (uint8_t)((s_cfg->screensaver_mode + 1) %
                          STORE_SCREENSAVER_COUNT);
            break;
        default:
            return false;
    }
    char val[40];
    item_value(it, val, sizeof(val));
    ESP_LOGI(TAG, "cai dat: %s -> %s", what, val);
    if (s_on_changed) {
        s_on_changed(what);
    }
    return true;
}

settings_action_t settings_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return SET_ACT_BACK;
    }
    if (ui_rect_contains(prev_page_rect(), x, y)) {
        return settings_turn_page(-1);
    }
    if (ui_rect_contains(next_page_rect(), x, y)) {
        return settings_turn_page(1);
    }
    int base = s_page * S_ROWS_PER_PAGE;
    for (int r = 0; r < S_ROWS_PER_PAGE; r++) {
        int idx = base + r;
        if (idx >= IT_COUNT) {
            break;
        }
        if (ui_rect_contains(settings_row_rect(s_page, r), x, y)) {
            s_highlight = idx;
            item_t it = (item_t)idx;
            if (it == IT_FONT) {
                return SET_ACT_OPEN_FONT;
            }
            if (it == IT_TOUCHMAP) {
                return SET_ACT_OPEN_TOUCHMAP;
            }
            if (it == IT_LAYOUT) {
                return SET_ACT_OPEN_LAYOUT;
            }
            if (it == IT_BUTTONS) {
                return SET_ACT_OPEN_BUTTONS;
            }
            if (it == IT_TTS) {
                return SET_ACT_OPEN_TTS;
            }
            if (it == IT_ABOUT) {
                return SET_ACT_OPEN_ABOUT;
            }
            cycle_item(it);
            return SET_ACT_CHANGED;
        }
    }
    return SET_ACT_NONE;
}

settings_action_t settings_move_highlight(int dir) {
    int nh = s_highlight + dir;
    if (nh < 0) nh = 0;
    if (nh > IT_COUNT - 1) nh = IT_COUNT - 1;
    if (nh == s_highlight) {
        return SET_ACT_NONE;
    }
    s_highlight = nh;
    s_page = nh / S_ROWS_PER_PAGE;
    ESP_LOGI(TAG, "cai dat: khung chon -> %s", item_label((item_t)nh));
    return SET_ACT_CHANGED;
}

settings_action_t settings_turn_page(int dir) {
    int np = s_page + dir;
    if (np < 0) np = 0;
    if (np > settings_pages() - 1) np = settings_pages() - 1;
    if (np == s_page) {
        return SET_ACT_NONE;
    }
    s_page = np;
    s_highlight = np * S_ROWS_PER_PAGE;
    if (s_highlight >= IT_COUNT) {
        s_highlight = IT_COUNT - 1;
    }
    return SET_ACT_CHANGED;
}

/* --- Trang Thông tin máy ------------------------------------------- */
void settings_render_about(fb_t *fb) {
    ui_draw_header(fb, "Về máy", FW_VERSION_STR);

    ui_draw_section(fb, S_MARGIN, 128, S_CONTENT_W, "THIẾT BỊ & BỘ NHỚ",
                    NULL);
    ui_rect_t info_card = {S_MARGIN, 162, S_CONTENT_W, 344};
    ui_draw_card_box(fb, info_card, false, false);

    int x = info_card.x + 20;
    int w = info_card.w - 40;
    int y = info_card.y + 18;
    char line[160], fit[160];

    snprintf(line, sizeof(line), "Firmware: %s", FW_VERSION_STR);
    text_truncate(&vi_bold_17, line, fit, sizeof(fit), w);
    text_draw_top(fb, &vi_bold_17, x, y, fit, FB_GRAY_BLACK, FB_GRAY_WHITE,
                  0);
    y += 46;

    int pct = -1, mv = 0;
    if (periph_battery(&pct, &mv) == ESP_OK && pct >= 0) {
        snprintf(line, sizeof(line), "Pin: %d%% (%d mV)", pct, mv);
    } else {
        snprintf(line, sizeof(line), "Pin: — (chưa đọc được gauge)");
    }
    text_truncate(&vi_regular_14, line, fit, sizeof(fit), w);
    text_draw_top(fb, &vi_regular_14, x, y, fit, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    y += 36;

    if (library_is_mounted()) {
        if (library_card_free_valid()) {
            snprintf(line, sizeof(line),
                     "Thẻ SD: %lu MB · còn trống %lu MB",
                     (unsigned long)library_card_total_mb(),
                     (unsigned long)library_card_free_mb());
        } else {
            snprintf(line, sizeof(line), "Thẻ SD: %lu MB · trống —",
                     (unsigned long)library_card_total_mb());
        }
    } else {
        snprintf(line, sizeof(line), "Thẻ SD: chưa cắm / chưa mount");
    }
    text_truncate(&vi_regular_14, line, fit, sizeof(fit), w);
    text_draw_top(fb, &vi_regular_14, x, y, fit, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    y += 36;

    snprintf(line, sizeof(line), "Thư viện: %d cuốn sách", library_count());
    text_truncate(&vi_regular_14, line, fit, sizeof(fit), w);
    text_draw_top(fb, &vi_regular_14, x, y, fit, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    y += 36;

    snprintf(line, sizeof(line), "RAM nội trống: %u B · PSRAM: %u B",
             (unsigned)esp_get_free_heap_size(),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    text_truncate(&vi_regular_14, line, fit, sizeof(fit), w);
    text_draw_top(fb, &vi_regular_14, x, y, fit, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    y += 36;

    if (s_cfg) {
        char v1[24], v2[24], v3[24];
        fmt_minutes(v1, sizeof(v1), s_cfg->screen_off_min);
        fmt_minutes(v2, sizeof(v2), s_cfg->lock_min);
        fmt_minutes(v3, sizeof(v3), s_cfg->deep_sleep_min);
        snprintf(line, sizeof(line),
                 "Tự tắt: màn %s · khoá %s · ngủ %s · UTC%+d", v1, v2, v3,
                 s_cfg->tz_offset_h);
        text_draw_wrapped(fb, &vi_regular_14, x, y, w,
                          vi_regular_14.advance_y, 2, line, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);
    }

    ui_draw_section(fb, S_MARGIN, 526, S_CONTENT_W, "PORTAL ĐẨY SÁCH", NULL);
    ui_rect_t portal_card = {S_MARGIN, 560, S_CONTENT_W, 134};
    ui_draw_card_box(fb, portal_card, false, false);
    snprintf(line, sizeof(line), "Mã máy: %s", device_code());
    text_draw_top(fb, &vi_bold_17, portal_card.x + 20, portal_card.y + 18,
                  line, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    if (portal_key_mismatch()) {
        snprintf(line, sizeof(line),
                 "Lỗi 409 key_mismatch — vào Portal -> Gỡ liên kết");
    } else if (portal_is_registered()) {
        snprintf(line, sizeof(line), "Trạng thái: Đã đăng ký với portal");
    } else {
        snprintf(line, sizeof(line),
                 "Trạng thái: Chưa đăng ký (bật WiFi để đăng ký)");
    }
    text_draw_wrapped(fb, &vi_regular_14, portal_card.x + 20,
                      portal_card.y + 66, portal_card.w - 40,
                      vi_regular_14.advance_y, 2, line, FB_GRAY_BLACK,
                      FB_GRAY_WHITE);

    s_about_ota_y = 748;
    ui_draw_section(fb, S_MARGIN, s_about_ota_y - 34, S_CONTENT_W,
                    "PHẦN MỀM", NULL);
    ota_status_t ost;
    otaupd_status(&ost);
    ui_rect_t r = settings_about_ota_rect();
    ui_draw_row(fb, r, "Cập nhật firmware", ost.message, ">", false, false);
}

ui_rect_t settings_about_ota_rect(void) {
    ui_rect_t r = {S_MARGIN, s_about_ota_y, S_CONTENT_W, S_OTA_H};
    return r;
}

settings_about_action_t settings_about_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return SET_ABOUT_BACK;
    }
    if (ui_rect_contains(settings_about_ota_rect(), x, y)) {
        ESP_LOGI(TAG, "thong tin may: mo trang Cap nhat firmware");
        return SET_ABOUT_OPEN_OTA;
    }
    return SET_ABOUT_NONE;
}

/* --- Trang Ngày giờ & múi giờ (PAGE_DATETIME) ---------------------- */
#define DT_TZ_ROW_Y 386
#define DT_ROW_H 96
#define DT_SYNC_ROW_Y 496

static ui_rect_t dt_tz_minus_rect(void) {
    ui_rect_t r = {FB_W - S_MARGIN - 20 - 160, DT_TZ_ROW_Y + 20, 76, 56};
    return r;
}

static ui_rect_t dt_tz_plus_rect(void) {
    ui_rect_t r = {FB_W - S_MARGIN - 20 - 76, DT_TZ_ROW_Y + 20, 76, 56};
    return r;
}

static ui_rect_t dt_sync_rect(void) {
    ui_rect_t r = {S_MARGIN, DT_SYNC_ROW_Y, S_CONTENT_W, DT_ROW_H};
    return r;
}

void settings_render_datetime(fb_t *fb) {
    static const char *const k_weekdays[7] = {
        "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
        "Thứ năm",  "Thứ sáu", "Thứ bảy",
    };
    int tz = s_cfg ? s_cfg->tz_offset_h : 7;
    struct tm lt;
    bool vl = false;
    bool have = periph_local_time(tz, &lt, &vl) == ESP_OK && !vl;

    ui_draw_header(fb, "Ngày giờ", NULL);
    ui_draw_section(fb, S_MARGIN, 128, S_CONTENT_W, "ĐỒNG HỒ HIỆN TẠI", NULL);

    ui_rect_t clk_card = {S_MARGIN, 162, S_CONTENT_W, 170};
    ui_draw_card_box(fb, clk_card, false, false);
    char clk[16] = "--:--";
    char date_buf[64] = "Chưa có giờ từ RTC";
    if (have) {
        snprintf(clk, sizeof(clk), "%02d:%02d", lt.tm_hour, lt.tm_min);
        const char *wd = k_weekdays[(lt.tm_wday >= 0 && lt.tm_wday < 7)
                                        ? lt.tm_wday
                                        : 0];
        snprintf(date_buf, sizeof(date_buf), "%s · %02d/%02d/%04d", wd,
                 lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900);
    }
    text_draw_centered(fb, &vi_bold_21, FB_W / 2, clk_card.y + 20, clk,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    text_draw_centered(fb, &vi_bold_17, FB_W / 2, clk_card.y + 76, date_buf,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, clk_card.y + 124,
                       periph_rtc_ok() ? "RTC PCF8563 đang chạy"
                                       : "RTC chưa sẵn sàng",
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    ui_draw_section(fb, S_MARGIN, 352, S_CONTENT_W, "CẤU HÌNH THỜI GIAN",
                    NULL);
    ui_rect_t tz_row = {S_MARGIN, DT_TZ_ROW_Y, S_CONTENT_W, DT_ROW_H};
    ui_draw_card_box(fb, tz_row, false, false);
    text_draw_top(fb, &vi_bold_17, tz_row.x + 20, tz_row.y + 12,
                  "Múi giờ hiển thị", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    char tz_sub[40];
    snprintf(tz_sub, sizeof(tz_sub), "Hiện tại: UTC%+d", tz);
    text_draw_top(fb, &vi_regular_14, tz_row.x + 20, tz_row.y + 54, tz_sub,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    ui_draw_pill(fb, dt_tz_minus_rect(), "−", false, false);
    ui_draw_pill(fb, dt_tz_plus_rect(), "+", false, false);

    bool wifi_ok = wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED;
    const char *sync_sub;
    const char *sync_right = NULL;
    if (timesync_in_progress()) {
        sync_sub = "Đang đồng bộ giờ từ máy chủ SNTP…";
    } else if (wifi_ok && timesync_done_this_session()) {
        sync_sub = "Đã đồng bộ xong trong phiên WiFi này";
        sync_right = "Đồng bộ lại >";
    } else if (wifi_ok) {
        sync_sub = "WiFi đã kết nối — chạm để đồng bộ ngay";
        sync_right = "Đồng bộ >";
    } else {
        sync_sub = "Bật WiFi để máy tự đồng bộ giờ qua SNTP";
    }
    ui_draw_row(fb, dt_sync_rect(), "Đồng bộ giờ qua mạng", sync_sub,
                sync_right, false, false);
}

settings_dt_action_t settings_datetime_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return SET_DT_BACK;
    }
    if (s_cfg) {
        if (ui_rect_contains(dt_tz_minus_rect(), x, y)) {
            s_cfg->tz_offset_h =
                (int8_t)(s_cfg->tz_offset_h <= -12 ? 14
                                                   : s_cfg->tz_offset_h - 1);
            if (s_on_changed) s_on_changed("Múi giờ hiển thị");
            return SET_DT_CHANGED;
        }
        if (ui_rect_contains(dt_tz_plus_rect(), x, y)) {
            s_cfg->tz_offset_h =
                (int8_t)(s_cfg->tz_offset_h >= 14 ? -12
                                                  : s_cfg->tz_offset_h + 1);
            if (s_on_changed) s_on_changed("Múi giờ hiển thị");
            return SET_DT_CHANGED;
        }
    }
    if (ui_rect_contains(dt_sync_rect(), x, y) &&
        wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED &&
        !timesync_in_progress()) {
        timesync_on_disconnected();
        timesync_on_connected();
        ESP_LOGI(TAG, "ngay gio: kich hoat dong bo SNTP thu cong");
        return SET_DT_SYNC_NOW;
    }
    return SET_DT_NONE;
}
