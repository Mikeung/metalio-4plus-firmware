// store.c — xem store.h.
#include "store.h"
#include "ui.h" /* UI_THEME_* cho cài đặt kiểu màn chính */

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "store";
#define STORE_NS "gd3"

static nvs_handle_t s_nvs;
static bool s_ready;

typedef struct {
    uint32_t magic;
    uint8_t count;
    uint8_t reserved[3];
    store_recent_item_t items[STORE_RECENT_MAX];
} store_recent_blob_t;

#define RECENT_MAGIC 0x31434552u /* 'REC1' */
static store_recent_blob_t *s_recent; /* cap phat PSRAM khi store_init */
static bool s_recent_dirty;

static void recent_load_from_nvs(void) {
    if (!s_ready) return;
    if (!s_recent) {
        s_recent = heap_caps_calloc(1, sizeof(store_recent_blob_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_recent) return;
    size_t sz = sizeof(*s_recent);
    if (nvs_get_blob(s_nvs, "rec_v1", s_recent, &sz) == ESP_OK &&
        sz == sizeof(*s_recent) && s_recent->magic == RECENT_MAGIC &&
        s_recent->count <= STORE_RECENT_MAX) {
        for (int i = 0; i < s_recent->count; i++) {
            s_recent->items[i].path[STORE_PATH_MAX - 1] = '\0';
            s_recent->items[i].title[63] = '\0';
            s_recent->items[i].author[47] = '\0';
        }
    } else {
        memset(s_recent, 0, sizeof(*s_recent));
        s_recent->magic = RECENT_MAGIC;
        /* Neu NVS da co pos_path cu thi hat giong vao muc 0. */
        store_position_t pos;
        if (store_load_position(&pos)) {
            s_recent->count = 1;
            snprintf(s_recent->items[0].path, STORE_PATH_MAX, "%s", pos.path);
            s_recent->items[0].chap = pos.chap;
            s_recent->items[0].offset = pos.offset;
            s_recent->items[0].font_idx = pos.font_idx;
            s_recent->items[0].pct = pos.pct;
        }
    }
    s_recent_dirty = false;
}

esp_err_t store_init(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "nvs_flash_init tra %s — xoa NVS va init lai",
                 esp_err_to_name(err));
        err = nvs_flash_erase();
        if (err == ESP_OK) {
            err = nvs_flash_init();
        }
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init loi %s — vi tri doc se khong luu duoc",
                 esp_err_to_name(err));
        return err;
    }
    err = nvs_open(STORE_NS, NVS_READWRITE, &s_nvs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open(%s) loi %s", STORE_NS, esp_err_to_name(err));
        return err;
    }
    s_ready = true;
    recent_load_from_nvs();
    ESP_LOGI(TAG, "NVS san sang (namespace %s)", STORE_NS);
    return ESP_OK;
}

bool store_is_ready(void) {
    return s_ready;
}

bool store_load_position(store_position_t *out) {
    if (!s_ready || !out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    size_t len = sizeof(out->path);
    esp_err_t err = nvs_get_str(s_nvs, "pos_path", out->path, &len);
    if (err != ESP_OK || out->path[0] == '\0') {
        return false;
    }
    uint32_t off = 0;
    int32_t chap = -1, page = 0, total = 0;
    uint8_t font = 0;
    uint8_t pct_u8 = 255;
    (void)nvs_get_i32(s_nvs, "pos_chap", &chap);
    (void)nvs_get_u32(s_nvs, "pos_off", &off);
    (void)nvs_get_u8(s_nvs, "pos_font", &font);
    (void)nvs_get_i32(s_nvs, "pos_page", &page);
    (void)nvs_get_i32(s_nvs, "pos_total", &total);
    (void)nvs_get_u8(s_nvs, "pos_pct", &pct_u8);
    out->chap = chap >= 0 ? (int)chap : -1;
    out->offset = off;
    /* 0..2 = ma nac cu, 16..29 = ma cỡ 1..14 (reader.h) — reader tu doi. */
    out->font_idx = (font <= 2 || (font >= 16 && font < 30)) ? font : 0;
    out->page = page;
    out->total = total;
    out->pct = pct_u8 <= 100 ? (int)pct_u8 : -1;
    out->valid = true;
    return true;
}

esp_err_t store_save_position(const store_position_t *pos) {
    if (!s_ready || !pos || !pos->valid) {
        return ESP_ERR_INVALID_STATE;
    }
    int pct = pos->pct;
    if (pct < 0) {
        pct = pos->total > 0 ? pos->page * 100 / pos->total : 0;
    }
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    esp_err_t err = nvs_set_str(s_nvs, "pos_path", pos->path);
    if (err == ESP_OK) err = nvs_set_i32(s_nvs, "pos_chap", (int32_t)pos->chap);
    if (err == ESP_OK) err = nvs_set_u32(s_nvs, "pos_off", pos->offset);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pos_font", (uint8_t)pos->font_idx);
    if (err == ESP_OK) err = nvs_set_i32(s_nvs, "pos_page", pos->page);
    if (err == ESP_OK) err = nvs_set_i32(s_nvs, "pos_total", pos->total);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pos_pct", (uint8_t)pct);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu vi tri loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "da luu vi tri: %s @ ch=%d off=%lu trang %d/%d (%d%%) font=%d",
             pos->path, pos->chap, (unsigned long)pos->offset, pos->page,
             pos->total, pct, pos->font_idx);
    return ESP_OK;
}

bool store_load_bookmark(const char *path, int *chap_out,
                         uint32_t *offset_out) {
    if (!s_ready || !path) {
        return false;
    }
    char bm_path[STORE_PATH_MAX];
    size_t len = sizeof(bm_path);
    esp_err_t err = nvs_get_str(s_nvs, "bm_path", bm_path, &len);
    if (err != ESP_OK || strcmp(bm_path, path) != 0) {
        return false;
    }
    uint32_t off = 0;
    if (nvs_get_u32(s_nvs, "bm_off", &off) != ESP_OK) {
        return false;
    }
    int32_t chap = -1;
    (void)nvs_get_i32(s_nvs, "bm_chap", &chap);
    if (chap_out) {
        *chap_out = chap >= 0 ? (int)chap : -1;
    }
    if (offset_out) {
        *offset_out = off;
    }
    return true;
}

bool store_load_reader_prefs(store_reader_prefs_t *out) {
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->font_auto = true;
    out->underline = false;
    out->zones_valid = false;
    /* READER-TYPO: mac dinh trinh bay = hien trang cu (khop
     * reader_layout_defaults): le ngang idx 3 (40 px), le doc idx 0,
     * gian dong 10 (x1,0), gian chu 0. */
    out->lay_margin_x = 3;
    out->lay_margin_top = 0;
    out->lay_margin_bot = 0;
    out->lay_spacing = 10;
    out->lay_tracking = 0;
    out->layout_valid = false;
    if (!s_ready) {
        return false;
    }
    size_t len = sizeof(out->font_name);
    esp_err_t err = nvs_get_str(s_nvs, "pf_font", out->font_name, &len);
    if (err == ESP_OK) {
        out->font_auto = false;
    } else {
        out->font_name[0] = '\0';
    }
    uint8_t ul = 0;
    if (nvs_get_u8(s_nvs, "pf_ul", &ul) == ESP_OK) {
        out->underline = ul != 0;
    }
    uint8_t wt = 0;
    if (nvs_get_u8(s_nvs, "pf_wt", &wt) == ESP_OK && wt <= 3) {
        out->weight = wt;
    }
    size_t zlen = STORE_ZONE_COUNT;
    if (nvs_get_blob(s_nvs, "pf_zones", out->zones, &zlen) == ESP_OK &&
        zlen == STORE_ZONE_COUNT) {
        out->zones_valid = true;
    }
    /* READER-TYPO: tung khoa doc doc lap — thieu khoa nao thi truong
     * do giu mac dinh o tren; ca 5 khoa co du thi layout_valid. */
    {
        uint8_t v;
        int got = 0;
        if (nvs_get_u8(s_nvs, "pf_mx", &v) == ESP_OK) {
            out->lay_margin_x = v;
            got++;
        }
        if (nvs_get_u8(s_nvs, "pf_mt", &v) == ESP_OK) {
            out->lay_margin_top = v;
            got++;
        }
        if (nvs_get_u8(s_nvs, "pf_mb", &v) == ESP_OK) {
            out->lay_margin_bot = v;
            got++;
        }
        if (nvs_get_u8(s_nvs, "pf_ls", &v) == ESP_OK) {
            out->lay_spacing = v;
            got++;
        }
        if (nvs_get_u8(s_nvs, "pf_lt", &v) == ESP_OK) {
            out->lay_tracking = v;
            got++;
        }
        out->layout_valid = got == 5;
        ESP_LOGI(TAG, "prefs trinh bay: mx=%u mt=%u mb=%u ls=%u lt=%u "
                      "(%s)",
                 out->lay_margin_x, out->lay_margin_top,
                 out->lay_margin_bot, out->lay_spacing, out->lay_tracking,
                 out->layout_valid ? "da luu" : "mac dinh mot phan");
    }
    ESP_LOGI(TAG, "prefs doc sach: font %s, gach chan %s, vung cham %s",
             out->font_auto ? "(tu dong)"
                            : (out->font_name[0] ? out->font_name
                                                 : "(mac dinh may)"),
             out->underline ? "BAT" : "TAT",
             out->zones_valid ? "da luu" : "chua luu (preset Kindle)");
    return true;
}

esp_err_t store_save_reader_prefs(const store_reader_prefs_t *prefs) {
    if (!s_ready || !prefs) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err;
    if (prefs->font_auto) {
        err = nvs_erase_key(s_nvs, "pf_font");
        if (err == ESP_ERR_NVS_NOT_FOUND) {
            err = ESP_OK;
        }
    } else {
        err = nvs_set_str(s_nvs, "pf_font", prefs->font_name);
    }
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_ul", prefs->underline ? 1 : 0);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_wt", prefs->weight);
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, "pf_zones", prefs->zones,
                           STORE_ZONE_COUNT);
    }
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_mx", prefs->lay_margin_x);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_mt", prefs->lay_margin_top);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_mb", prefs->lay_margin_bot);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_ls", prefs->lay_spacing);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "pf_lt", prefs->lay_tracking);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu prefs doc sach loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "da luu prefs doc sach: font %s, gach chan %s, "
                  "trinh bay mx=%u mt=%u mb=%u ls=%u lt=%u",
             prefs->font_auto ? "(tu dong)"
                              : (prefs->font_name[0] ? prefs->font_name
                                                     : "(mac dinh may)"),
             prefs->underline ? "BAT" : "TAT", prefs->lay_margin_x,
             prefs->lay_margin_top, prefs->lay_margin_bot,
             prefs->lay_spacing, prefs->lay_tracking);
    return ESP_OK;
}

/* --- Cai dat he thong (GĐ4) ---------------------------------------- */
void store_settings_defaults(store_settings_t *out) {
    if (!out) {
        return;
    }
    out->screen_off_min = 3;
    out->lock_min = 5;
    out->deep_sleep_min = 10;
    out->wifi_off_min = 3;
    out->bt_off_min = 5;
    out->full_refresh = 10;
    out->tz_offset_h = 7;
    out->screensaver_mode = STORE_SCREENSAVER_COVER;
    out->ui_theme = 0;
}

static uint16_t clamp_minutes(uint32_t v, uint16_t dflt) {
    /* Dai ghi duoc tu trang Cai dat: 0 (Tat) hoac 1..30 phut. Gia tri
     * ngoai dai = du lieu hong -> ve mac dinh cua khoa do. */
    if (v == 0 || v <= 30) {
        return (uint16_t)v;
    }
    return dflt;
}

bool store_load_settings(store_settings_t *out) {
    if (!out) {
        return false;
    }
    store_settings_t d;
    store_settings_defaults(&d);
    *out = d;
    if (!s_ready) {
        return false;
    }
    uint16_t v16;
    if (nvs_get_u16(s_nvs, "st_scr", &v16) == ESP_OK) {
        out->screen_off_min = clamp_minutes(v16, d.screen_off_min);
    }
    if (nvs_get_u16(s_nvs, "st_lock", &v16) == ESP_OK) {
        out->lock_min = clamp_minutes(v16, d.lock_min);
    }
    if (nvs_get_u16(s_nvs, "st_deep", &v16) == ESP_OK) {
        out->deep_sleep_min = clamp_minutes(v16, d.deep_sleep_min);
    }
    if (nvs_get_u16(s_nvs, "st_wifi", &v16) == ESP_OK) {
        out->wifi_off_min = clamp_minutes(v16, d.wifi_off_min);
    }
    if (nvs_get_u16(s_nvs, "st_bt", &v16) == ESP_OK) {
        out->bt_off_min = clamp_minutes(v16, d.bt_off_min);
    }
    uint8_t v8;
    if (nvs_get_u8(s_nvs, "st_fr", &v8) == ESP_OK) {
        out->full_refresh = v8 <= 30 ? v8 : d.full_refresh;
    }
    int8_t vtz;
    if (nvs_get_i8(s_nvs, "st_tz", &vtz) == ESP_OK) {
        out->tz_offset_h =
            (vtz >= -12 && vtz <= 14) ? vtz : d.tz_offset_h;
    }
    if (nvs_get_u8(s_nvs, "st_ss", &v8) == ESP_OK) {
        out->screensaver_mode =
            v8 < STORE_SCREENSAVER_COUNT ? v8 : d.screensaver_mode;
    }
    /* 03/12: thêm kiểu thì UI_THEME_RANDOM dời chỗ, nên khoá st_th2 lưu
     * giá trị thô (UI_THEME_*); st_th của FW cũ (0..6, 7 = ngẫu nhiên)
     * chỉ còn đọc để chuyển sang. */
    if (nvs_get_u8(s_nvs, "st_th2", &v8) == ESP_OK) {
        out->ui_theme = v8 <= UI_THEME_RANDOM ? v8 : d.ui_theme;
    } else if (nvs_get_u8(s_nvs, "st_th", &v8) == ESP_OK) {
        out->ui_theme = v8 == 7 ? UI_THEME_RANDOM : (v8 < 7 ? v8 : d.ui_theme);
    }
    ESP_LOGI(TAG, "cai dat GĐ4: tat man %u', khoa %u', ngu sau %u', "
                  "wifi %u', bt %u', full-refresh %u luot, mui gio UTC%+d, "
                  "man ngu %u",
             out->screen_off_min, out->lock_min, out->deep_sleep_min,
             out->wifi_off_min, out->bt_off_min, out->full_refresh,
             out->tz_offset_h, (unsigned)out->screensaver_mode);
    return true;
}

esp_err_t store_save_settings(const store_settings_t *s) {
    if (!s_ready || !s) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t ss = s->screensaver_mode < STORE_SCREENSAVER_COUNT
                     ? s->screensaver_mode
                     : STORE_SCREENSAVER_COVER;
    esp_err_t err = nvs_set_u16(s_nvs, "st_scr", s->screen_off_min);
    if (err == ESP_OK) err = nvs_set_u16(s_nvs, "st_lock", s->lock_min);
    if (err == ESP_OK) err = nvs_set_u16(s_nvs, "st_deep", s->deep_sleep_min);
    if (err == ESP_OK) err = nvs_set_u16(s_nvs, "st_wifi", s->wifi_off_min);
    if (err == ESP_OK) err = nvs_set_u16(s_nvs, "st_bt", s->bt_off_min);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "st_fr", s->full_refresh);
    if (err == ESP_OK) err = nvs_set_i8(s_nvs, "st_tz", s->tz_offset_h);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "st_ss", ss);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "st_th2", s->ui_theme <= UI_THEME_RANDOM ? s->ui_theme : 0);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu cai dat GĐ4 loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "da luu cai dat GĐ4: tat man %u', khoa %u', ngu sau "
                  "%u', wifi %u', bt %u', fr %u, tz UTC%+d, man ngu %u",
             s->screen_off_min, s->lock_min, s->deep_sleep_min,
             s->wifi_off_min, s->bt_off_min, s->full_refresh,
             s->tz_offset_h, (unsigned)ss);
    return ESP_OK;
}

/* --- Tab home dang mo (vo tab TAB-UI-SPEC) -------------------------- */
bool store_load_home_tab(uint8_t *out) {
    if (!out || !s_ready) {
        return false;
    }
    uint8_t v;
    if (nvs_get_u8(s_nvs, "ui_tab", &v) != ESP_OK) {
        return false;
    }
    *out = v <= 3 ? v : 0;
    return true;
}

esp_err_t store_save_home_tab(uint8_t tab) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_u8(s_nvs, "ui_tab", tab <= 3 ? tab : 0);
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    return err;
}

/* --- Gan nut theo profile (GĐ4-B) ---------------------------------- */
bool store_load_button_cfg(store_button_cfg_t *out) {
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    out->valid = false;
    if (!s_ready) {
        return false;
    }
    uint8_t prof = 0;
    bool have_prof = nvs_get_u8(s_nvs, "bt_prof", &prof) == ESP_OK;
    if (have_prof) {
        out->profile = prof <= 3 ? prof : 0;
    }
    size_t mlen = STORE_BTN_SLOT_COUNT;
    bool have_map = nvs_get_blob(s_nvs, "bt_map", out->map, &mlen) ==
                        ESP_OK &&
                    mlen == STORE_BTN_SLOT_COUNT;
    if (!have_map) {
        memset(out->map, 0, sizeof(out->map));
    }
    out->valid = have_prof && have_map;
    /* KEYS2: hai ban do phim truoc — khoa rieng, doc doc lap. */
    size_t flen = STORE_FRONT_SLOT_COUNT;
    out->front_valid =
        nvs_get_blob(s_nvs, "bt_fmap", out->front, &flen) == ESP_OK &&
        flen == STORE_FRONT_SLOT_COUNT;
    if (!out->front_valid) {
        memset(out->front, 0, sizeof(out->front));
    }
    size_t olen = STORE_FRONT_SLOT_COUNT;
    out->front_out_valid =
        nvs_get_blob(s_nvs, "bt_fout", out->front_out, &olen) ==
            ESP_OK &&
        olen == STORE_FRONT_SLOT_COUNT;
    if (!out->front_out_valid) {
        memset(out->front_out, 0, sizeof(out->front_out));
    }
    ESP_LOGI(TAG, "cau hinh nut: profile=%u, ban do tuy chinh %s (%s); "
                  "phim truoc trong-doc %s, ngoai-doc %s",
             out->profile, have_map ? "da luu" : "chua luu",
             out->valid ? "hop le" : "dung mac dinh Combo 1",
             out->front_valid ? "da luu" : "chua luu",
             out->front_out_valid ? "da luu" : "chua luu");
    return true;
}

esp_err_t store_save_button_cfg(const store_button_cfg_t *cfg) {
    if (!s_ready || !cfg) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_u8(s_nvs, "bt_prof", cfg->profile);
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, "bt_map", cfg->map,
                           STORE_BTN_SLOT_COUNT);
    }
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, "bt_fmap", cfg->front,
                           STORE_FRONT_SLOT_COUNT);
    }
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, "bt_fout", cfg->front_out,
                           STORE_FRONT_SLOT_COUNT);
    }
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu cau hinh nut loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "da luu cau hinh nut: profile=%u", cfg->profile);
    return ESP_OK;
}

esp_err_t store_save_bookmark(const char *path, int chap, uint32_t offset) {
    if (!s_ready || !path) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_str(s_nvs, "bm_path", path);
    if (err == ESP_OK) err = nvs_set_i32(s_nvs, "bm_chap", (int32_t)chap);
    if (err == ESP_OK) err = nvs_set_u32(s_nvs, "bm_off", offset);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "luu bookmark loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "da luu bookmark: %s @ ch=%d off=%lu", path, chap,
             (unsigned long)offset);
    return ESP_OK;
}

/* Muc den: ui.c hua "May tu nho muc den cho lan mo sau" — truoc 01/12 chi giu
 * trong RAM nen mat sau khi khoi dong lai. Den van TAT luc boot (y do cu),
 * chi muc bat lai + do vang duoc nho. */
bool store_load_light(int *level, int *warmth) {
    if (!s_ready) return false;
    uint8_t l = 0, w = 0;
    if (nvs_get_u8(s_nvs, "li_lvl", &l) != ESP_OK) return false;
    if (nvs_get_u8(s_nvs, "li_warm", &w) != ESP_OK) return false;
    if (level) *level = l;
    if (warmth) *warmth = w;
    return true;
}

esp_err_t store_save_light(int level, int warmth) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;
    uint8_t l = 0, w = 0;
    bool same = nvs_get_u8(s_nvs, "li_lvl", &l) == ESP_OK &&
                nvs_get_u8(s_nvs, "li_warm", &w) == ESP_OK &&
                l == (uint8_t)level && w == (uint8_t)warmth;
    if (same) return ESP_OK; /* khong ghi flash khi khong doi */
    esp_err_t err = nvs_set_u8(s_nvs, "li_lvl", (uint8_t)level);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "li_warm", (uint8_t)warmth);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    ESP_LOGI(TAG, "luu muc den: sang=%d vang=%d -> %s", level, warmth,
             esp_err_to_name(err));
    return err;
}

bool store_load_tts(char *voice_id, size_t voice_cap,
                    uint16_t *speed_x100, uint8_t *volume,
                    bool *highlight) {
    if (voice_id && voice_cap > 0) {
        snprintf(voice_id, voice_cap, "vtts:vi-s");
    }
    if (speed_x100) *speed_x100 = 100;
    if (volume) *volume = 80;
    if (highlight) *highlight = true;
    if (!s_ready) {
        return false;
    }
    if (voice_id && voice_cap > 0) {
        char buf[24];
        size_t len = sizeof(buf);
        if (nvs_get_str(s_nvs, "tts_v", buf, &len) == ESP_OK && buf[0]) {
            snprintf(voice_id, voice_cap, "%s", buf);
        }
    }
    uint16_t spd = 0;
    if (speed_x100 && nvs_get_u16(s_nvs, "tts_spd", &spd) == ESP_OK &&
        spd >= 80 && spd <= 150) {
        *speed_x100 = spd;
    }
    uint8_t vol = 0;
    if (volume && nvs_get_u8(s_nvs, "tts_vol", &vol) == ESP_OK && vol <= 100) {
        *volume = vol;
    }
    uint8_t hl = 1;
    if (highlight && nvs_get_u8(s_nvs, "tts_hl", &hl) == ESP_OK) {
        *highlight = (hl != 0);
    }
    return true;
}

esp_err_t store_save_tts(const char *voice_id, uint16_t speed_x100,
                         uint8_t volume, bool highlight) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (speed_x100 < 80) speed_x100 = 80;
    if (speed_x100 > 150) speed_x100 = 150;
    if (volume > 100) volume = 100;
    esp_err_t err = ESP_OK;
    if (voice_id && voice_id[0]) {
        err = nvs_set_str(s_nvs, "tts_v", voice_id);
    }
    if (err == ESP_OK) err = nvs_set_u16(s_nvs, "tts_spd", speed_x100);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "tts_vol", volume);
    if (err == ESP_OK) err = nvs_set_u8(s_nvs, "tts_hl", highlight ? 1 : 0);
    if (err == ESP_OK) err = nvs_commit(s_nvs);
    return err;
}

void store_recent_flush(void) {
    if (!s_ready || !s_recent || !s_recent_dirty) {
        return;
    }
    s_recent->magic = RECENT_MAGIC;
    esp_err_t err = nvs_set_blob(s_nvs, "rec_v1", s_recent, sizeof(*s_recent));
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err == ESP_OK) {
        s_recent_dirty = false;
    } else {
        ESP_LOGW(TAG, "luu rec_v1 loi %s", esp_err_to_name(err));
    }
}

void store_recent_update(const store_position_t *pos, const char *title,
                         const char *author, bool flush_nvs) {
    if (!s_recent || !pos || !pos->valid || !pos->path[0]) {
        return;
    }
    int pct = pos->pct;
    if (pct < 0) {
        pct = pos->total > 0 ? (pos->page * 100 / pos->total) : 0;
    }
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;

    int found = -1;
    for (int i = 0; i < (int)s_recent->count; i++) {
        if (strcmp(s_recent->items[i].path, pos->path) == 0) {
            found = i;
            break;
        }
    }
    bool order_changed = (found != 0);
    if (found < 0) {
        int move_n = s_recent->count < STORE_RECENT_MAX
                         ? (int)s_recent->count
                         : (STORE_RECENT_MAX - 1);
        for (int i = move_n; i > 0; i--) {
            s_recent->items[i] = s_recent->items[i - 1];
        }
        if (s_recent->count < STORE_RECENT_MAX) {
            s_recent->count++;
        }
    } else if (found > 0) {
        store_recent_item_t tmp = s_recent->items[found];
        for (int i = found; i > 0; i--) {
            s_recent->items[i] = s_recent->items[i - 1];
        }
        s_recent->items[0] = tmp;
    }

    store_recent_item_t *it = &s_recent->items[0];
    if (order_changed || it->chap != pos->chap || it->offset != pos->offset ||
        it->pct != pct || it->font_idx != pos->font_idx ||
        (title && title[0] && strcmp(it->title, title) != 0) ||
        (author && author[0] && strcmp(it->author, author) != 0)) {
        s_recent_dirty = true;
    }
    snprintf(it->path, sizeof(it->path), "%s", pos->path);
    if (title && title[0]) {
        snprintf(it->title, sizeof(it->title), "%s", title);
    }
    if (author && author[0]) {
        snprintf(it->author, sizeof(it->author), "%s", author);
    } else if (order_changed) {
        it->author[0] = '\0';
    }
    it->chap = pos->chap;
    it->offset = pos->offset;
    it->font_idx = pos->font_idx;
    it->pct = pct;

    if (order_changed || flush_nvs) {
        store_recent_flush();
    }
}

int store_recent_count(void) {
    return s_recent ? (int)s_recent->count : 0;
}

bool store_recent_get(int idx, store_recent_item_t *out) {
    if (!s_recent || !out || idx < 0 || idx >= (int)s_recent->count) {
        return false;
    }
    *out = s_recent->items[idx];
    return true;
}

bool store_recent_find(const char *path, store_recent_item_t *out) {
    if (!s_recent || !path || !path[0]) {
        return false;
    }
    for (int i = 0; i < (int)s_recent->count; i++) {
        if (strcmp(s_recent->items[i].path, path) == 0) {
            if (out) *out = s_recent->items[i];
            return true;
        }
    }
    return false;
}

/* --- Dinh danh Portal theo ma may (hop dong 01/12) ------------------ */
static const char PORTAL_CROCKFORD[] = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";

static bool portal_id_valid(const char *id) {
    if (!id || strlen(id) != STORE_PORTAL_ID_LEN) {
        return false;
    }
    for (int i = 0; i < STORE_PORTAL_ID_LEN; i++) {
        if (!strchr(PORTAL_CROCKFORD, id[i])) {
            return false;
        }
    }
    return true;
}

static void portal_gen_random(store_portal_t *out) {
    memset(out, 0, sizeof(*out));
    for (int i = 0; i < STORE_PORTAL_ID_LEN; i++) {
        out->id[i] = PORTAL_CROCKFORD[esp_random() & 0x1Fu];
    }
    out->id[STORE_PORTAL_ID_LEN] = '\0';
    for (int i = 0; i < STORE_PORTAL_KEY_BYTES; i += 4) {
        uint32_t w = esp_random();
        memcpy(out->key + i, &w, 4);
    }
    out->registered = false;
    out->fw[0] = '\0';
}

static esp_err_t portal_write_nvs(const store_portal_t *p) {
    if (!s_ready || !p) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_str(s_nvs, "pt_id", p->id);
    if (err == ESP_OK) {
        err = nvs_set_blob(s_nvs, "pt_key", p->key, STORE_PORTAL_KEY_BYTES);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(s_nvs, "pt_reg", p->registered ? 1 : 0);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(s_nvs, "pt_fw", p->fw);
    }
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    return err;
}

bool store_load_or_init_portal(store_portal_t *out) {
    if (!out) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    if (!s_ready) {
        portal_gen_random(out);
        ESP_LOGW(TAG, "portal: NVS chua san sang — dung ma tam %s", out->id);
        return false;
    }
    size_t id_len = sizeof(out->id);
    size_t key_len = sizeof(out->key);
    bool have_id = nvs_get_str(s_nvs, "pt_id", out->id, &id_len) == ESP_OK &&
                   portal_id_valid(out->id);
    bool have_key =
        nvs_get_blob(s_nvs, "pt_key", out->key, &key_len) == ESP_OK &&
        key_len == STORE_PORTAL_KEY_BYTES;
    if (have_id && have_key) {
        uint8_t reg = 0;
        if (nvs_get_u8(s_nvs, "pt_reg", &reg) == ESP_OK) {
            out->registered = reg != 0;
        }
        size_t fw_len = sizeof(out->fw);
        if (nvs_get_str(s_nvs, "pt_fw", out->fw, &fw_len) != ESP_OK) {
            out->fw[0] = '\0';
        }
        ESP_LOGI(TAG, "portal: nap ma may %s tu NVS (registered=%d, fw=%s)",
                 out->id, out->registered ? 1 : 0,
                 out->fw[0] ? out->fw : "-");
        return true;
    }
    portal_gen_random(out);
    esp_err_t err = portal_write_nvs(out);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "portal: luu ma may moi loi %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "portal: sinh ma may moi %s + khoa 32B, da luu NVS",
             out->id);
    return true;
}

esp_err_t store_save_portal_reg(bool registered, const char *fw) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = nvs_set_u8(s_nvs, "pt_reg", registered ? 1 : 0);
    if (err == ESP_OK && fw != NULL) {
        err = nvs_set_str(s_nvs, "pt_fw", fw);
    }
    if (err == ESP_OK) {
        err = nvs_commit(s_nvs);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "portal: luu pt_reg loi %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t store_reset_portal(store_portal_t *out) {
    store_portal_t tmp;
    portal_gen_random(&tmp);
    esp_err_t err = portal_write_nvs(&tmp);
    if (out) {
        *out = tmp;
    }
    memset(&tmp, 0, sizeof(tmp));
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "portal: reset ma may loi %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "portal: go lien ket -> sinh ma may moi %s, da luu NVS",
             out ? out->id : "");
    return ESP_OK;
}
