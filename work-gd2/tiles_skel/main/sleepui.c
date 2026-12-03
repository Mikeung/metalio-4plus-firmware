// sleepui.c — xem sleepui.h.
//
// Kien truc khung provider (chot 6.15): bang `s_providers` anh xa tung
// che do screensaver sang ham ve doc lap. Bo sung che do moi chi can
// them provider vao bang nay, khong sua co che ngu/idle (powerman).
// Chinh sach chon anh ngau nhien tranh lap lai anh vua hien tham khao
// SleepActivity cua CrossPoint / eFlower (MIT).
#include "sleepui.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "epub.h"
#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "fonts.h"
#include "img_gray.h"
#include "library.h"
#include "periph.h"
#include "reader.h"
#include "text.h"
#include "ui.h"

static const char *TAG = "sleepui";

#define MEM_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define SS_DIR_PATH LIB_MOUNT_POINT "/Screensavers"
#define SS_DIR_ALT  LIB_MOUNT_POINT "/screensavers"
#define SS_MAX_FILES 256
#define SS_NAME_MAX 128
#define SS_FILE_MAX_BYTES (8u * 1024u * 1024u)
#define SS_MAX_ATTEMPTS 3

/* Luu hash FNV-1a cua anh vua hien trong RTC RAM de qua deep sleep
 * van tranh lap lai ngay anh truoc do. */
static RTC_DATA_ATTR uint32_t s_last_img_hash;

typedef struct {
    sleep_mode_t mode;
    const char *id;
    const char *label;
    bool is_gray;
    bool (*render)(fb_t *fb, int tz_offset_h);
} sleep_provider_t;

/* ------------------------------------------------------------------ */
/* Tien ich ve dong ho lon (phong to glyph vi_bold_21 song tuyen tinh) */
/* ------------------------------------------------------------------ */
static uint8_t glyph_px4(const EpdFont *font, const EpdGlyph *g,
                         int gx, int gy) {
    if (gx < 0 || gy < 0 || gx >= g->width || gy >= g->height) {
        return 0;
    }
    const uint8_t *bm = &font->bitmap[g->data_offset];
    int byte_w = g->width / 2 + (g->width & 1);
    uint8_t b = bm[gy * byte_w + gx / 2];
    return (gx & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
}

static void draw_scaled_clock_str(fb_t *fb, const EpdFont *font,
                                  int cx, int top, int scale,
                                  const char *str, uint8_t fg, uint8_t bg) {
    if (!fb || !font || !str || scale <= 0) {
        return;
    }
    int total_w = text_width(font, str) * scale;
    int cursor_x = cx - total_w / 2;
    /* Lay ascender tham chieu cua chu so '0' de can dong dong ho. */
    const EpdGlyph *g0 = text_get_glyph(font, '0');
    int digit_top = g0 ? g0->top : font->ascender;
    int baseline_y = top + digit_top * scale;

    const char *p = str;
    uint32_t cp;
    while ((cp = text_utf8_next(&p)) != 0) {
        const EpdGlyph *g = text_get_glyph(font, cp);
        if (!g) {
            continue;
        }
        if (!font->compressed && g->width > 0 && g->height > 0) {
            int dw = g->width * scale;
            int dh = g->height * scale;
            int gx0 = cursor_x + g->left * scale;
            /* Dau ':' ha thap theo baseline: nang nhe len giua chieu cao so. */
            int y_shift = (cp == ':') ? -((digit_top - g->top) * scale) / 2 : 0;
            int gy0 = baseline_y - g->top * scale + y_shift;

            for (int dy = 0; dy < dh; dy++) {
                int sy256 = ((dy * 2 + 1) * 128) / scale - 128;
                if (sy256 < 0) sy256 = 0;
                int iy0 = sy256 >> 8;
                int fy = sy256 & 0xFF;
                if (iy0 >= g->height) iy0 = g->height - 1;
                int iy1 = (iy0 + 1 < g->height) ? iy0 + 1 : iy0;

                for (int dx = 0; dx < dw; dx++) {
                    int sx256 = ((dx * 2 + 1) * 128) / scale - 128;
                    if (sx256 < 0) sx256 = 0;
                    int ix0 = sx256 >> 8;
                    int fx = sx256 & 0xFF;
                    if (ix0 >= g->width) ix0 = g->width - 1;
                    int ix1 = (ix0 + 1 < g->width) ? ix0 + 1 : ix0;

                    int v00 = glyph_px4(font, g, ix0, iy0);
                    int v10 = glyph_px4(font, g, ix1, iy0);
                    int v01 = glyph_px4(font, g, ix0, iy1);
                    int v11 = glyph_px4(font, g, ix1, iy1);
                    int t = v00 * (256 - fx) + v10 * fx;
                    int b = v01 * (256 - fx) + v11 * fx;
                    int cov = (t * (256 - fy) + b * fy + 32768) >> 16;
                    if (cov > 0) {
                        if (cov > 15) cov = 15;
                        int val = (int)bg + cov * ((int)fg - (int)bg) / 15;
                        if (val < 0) val = 0;
                        if (val > 15) val = 15;
                        fb_set_pixel(fb, gx0 + dx, gy0 + dy, (uint8_t)val);
                    }
                }
            }
        }
        cursor_x += g->advance_x * scale;
    }
}

static void draw_battery_widget(fb_t *fb, int cy, int pct) {
    char batt[40];
    if (pct >= 0) {
        snprintf(batt, sizeof(batt), "Pin %d%%", pct);
    } else {
        snprintf(batt, sizeof(batt), "Pin —");
    }
    int txt_w = text_width(&vi_bold_17, batt);
    int icon_w = 42;
    int nub_w = 4;
    int gap = 14;
    int total_w = icon_w + nub_w + gap + txt_w;
    int x0 = (FB_W - total_w) / 2;
    int icon_h = 22;
    int iy = cy + 6;

    fb_draw_round_rect(fb, x0, iy, icon_w, icon_h, 4, 2, FB_GRAY_BLACK);
    fb_fill_rect(fb, x0 + icon_w, iy + 6, nub_w, icon_h - 12, FB_GRAY_BLACK);
    if (pct > 0) {
        int clamped = pct > 100 ? 100 : pct;
        int inner_max = icon_w - 8;
        int fill_w = (inner_max * clamped + 50) / 100;
        if (fill_w < 2) fill_w = 2;
        fb_fill_rect(fb, x0 + 4, iy + 4, fill_w, icon_h - 8, FB_GRAY_BLACK);
    }
    text_draw_top(fb, &vi_bold_17, x0 + icon_w + nub_w + gap, cy, batt,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

/* Mike 03/12: bìa vừa khít bề ngang để lại dải trắng trên/dưới — dải
 * trên hiện giờ + thứ/ngày, dải dưới hiện pin + % đã đọc. Đo dải bằng
 * cách dò hàng trắng tinh từ mép vào (bìa có thể lệch tỉ lệ). Dải hẹp
 * hơn chữ thì vẽ trên viên trắng bo góc đè lên bìa. */
static bool row_blank(const fb_t *fb, int y) {
    for (int x = 0; x < fb->w; x += 3) {
        if (fb_get_pixel(fb, x, y) < 14) return false;
    }
    return true;
}

static void band_line(fb_t *fb, const EpdFont *font, int band_top,
                      int band_h, const char *str, bool at_top) {
    int fh = font->advance_y;
    int w = text_width(font, str);
    int y;
    if (band_h >= fh + 12) {
        y = band_top + (band_h - fh) / 2;
    } else {
        int pw = w + 40, ph = fh + 8;
        int py = at_top ? 10 : FB_H - 10 - ph;
        fb_fill_round_rect(fb, (FB_W - pw) / 2, py, pw, ph, ph / 2,
                           FB_GRAY_WHITE);
        y = py + 4;
    }
    text_draw_centered(fb, font, FB_W / 2, y, str, FB_GRAY_BLACK,
                       FB_GRAY_WHITE, 0);
}

static void cover_info_bands(fb_t *fb, int tz_offset_h) {
    static const char *const k_wd[7] = {"CN", "T2", "T3", "T4",
                                        "T5", "T6", "T7"};
    int top = 0;
    while (top < FB_H / 3 && row_blank(fb, top)) top++;
    int bot = 0;
    while (bot < FB_H / 3 && row_blank(fb, FB_H - 1 - bot)) bot++;

    struct tm lt;
    bool vl = false;
    char line[96];
    if (periph_local_time(tz_offset_h, &lt, &vl) == ESP_OK && !vl) {
        snprintf(line, sizeof(line), "%02d:%02d  ·  %s %02d/%02d/%04d",
                 lt.tm_hour, lt.tm_min,
                 k_wd[(lt.tm_wday >= 0 && lt.tm_wday < 7) ? lt.tm_wday : 0],
                 lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900);
        band_line(fb, &vi_bold_21, 0, top, line, true);
    }

    int pct = -1, mv = 0;
    if (periph_battery(&pct, &mv) != ESP_OK) pct = -1;
    char pin[16];
    if (pct >= 0) {
        snprintf(pin, sizeof(pin), "Pin %d%%", pct);
    } else {
        snprintf(pin, sizeof(pin), "Pin —");
    }
    if (reader_is_open()) {
        snprintf(line, sizeof(line), "%s  ·  Đã đọc %d%%", pin,
                 reader_percent());
    } else {
        snprintf(line, sizeof(line), "%s", pin);
    }
    band_line(fb, &vi_bold_17, FB_H - bot, bot, line, false);
    ESP_LOGI(TAG, "man hinh ngu [bia]: dai trang tren %d / duoi %d px",
             top, bot);
}

/* ------------------------------------------------------------------ */
/* Provider (a): Bia sach dang doc                                     */
/* ------------------------------------------------------------------ */
static bool render_cover_provider(fb_t *fb, int tz_offset_h) {
    if (!reader_is_open() || !epub_is_open() || !epub_has_cover()) {
        ESP_LOGI(TAG, "man hinh ngu [bia]: khong co sach EPUB co bia");
        return false;
    }
    esp_err_t err = epub_render_cover_fullscreen(fb);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "man hinh ngu [bia]: ve bia loi %s — roi ve dong ho",
                 esp_err_to_name(err));
        return false;
    }
    cover_info_bands(fb, tz_offset_h);
    ESP_LOGI(TAG, "man hinh ngu [bia]: da ve bia sach \"%s\"", reader_title());
    return true;
}

/* ------------------------------------------------------------------ */
/* Provider (b): Widget dong ho + thu/ngay + % pin                     */
/* ------------------------------------------------------------------ */
static bool render_clock_provider(fb_t *fb, int tz_offset_h) {
    static const char *const k_weekdays[7] = {
        "Chủ nhật", "Thứ hai", "Thứ ba", "Thứ tư",
        "Thứ năm",  "Thứ sáu", "Thứ bảy",
    };

    fb_clear(fb, FB_GRAY_WHITE);

    struct tm lt;
    bool vl = false;
    char clock_buf[8] = "--:--";
    bool have_time =
        periph_local_time(tz_offset_h, &lt, &vl) == ESP_OK && !vl;
    if (have_time) {
        snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d", lt.tm_hour,
                 lt.tm_min);
    }

    /* Gio lon (scale 4x tu vi_bold_21 -> cao ~132 px). */
    draw_scaled_clock_str(fb, &vi_bold_21, FB_W / 2, 220, 4, clock_buf,
                          FB_GRAY_BLACK, FB_GRAY_WHITE);

    /* Thu trong tuan + ngay thang nam. */
    if (have_time) {
        char date_buf[64];
        const char *wd = k_weekdays[(lt.tm_wday >= 0 && lt.tm_wday < 7)
                                        ? lt.tm_wday
                                        : 0];
        snprintf(date_buf, sizeof(date_buf), "%s · %02d/%02d/%04d", wd,
                 lt.tm_mday, lt.tm_mon + 1, lt.tm_year + 1900);
        text_draw_centered(fb, &vi_bold_17, FB_W / 2, 396, date_buf,
                           FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    } else {
        text_draw_centered(fb, &vi_regular_14, FB_W / 2, 400,
                           "(đồng hồ chưa sẵn sàng)", 5,
                           FB_GRAY_WHITE, 0);
    }

    /* % pin + icon. */
    int pct = -1, mv = 0;
    if (periph_battery(&pct, &mv) != ESP_OK) {
        pct = -1;
    }
    draw_battery_widget(fb, 464, pct);

    /* Thong tin sach dang doc (neu co). */
    if (reader_is_open()) {
        fb_fill_rect(fb, (FB_W - 240) / 2, 550, 240, 2, 10);
        text_draw_centered(fb, &vi_regular_14, FB_W / 2, 588, "Đang đọc",
                           5, FB_GRAY_WHITE, 0);
        char title[128];
        text_truncate(&vi_bold_17, reader_title(), title, sizeof(title),
                      FB_W - 88);
        text_draw_centered(fb, &vi_bold_17, FB_W / 2, 628, title,
                           FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

        char prog[64];
        if (epub_is_open() && epub_chapter_count() > 0) {
            snprintf(prog, sizeof(prog), "Ch.%d/%d · Trang %d / %d (%d%%)",
                     epub_current_chapter() + 1, epub_chapter_count(),
                     reader_page_index() + 1, reader_total_pages(),
                     reader_percent());
        } else {
            snprintf(prog, sizeof(prog), "Trang %d / %d (%d%%)",
                     reader_page_index() + 1, reader_total_pages(),
                     reader_percent());
        }
        char pfit[64];
        text_truncate(&vi_regular_14, prog, pfit, sizeof(pfit), FB_W - 48);
        text_draw_centered(fb, &vi_regular_14, FB_W / 2, 684, pfit,
                           FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }

    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 90,
                       "Nhấn nút nguồn để mở lại", 5, FB_GRAY_WHITE, 0);
    ESP_LOGI(TAG, "man hinh ngu [dong ho]: %s, pin %d%%", clock_buf, pct);
    return true;
}

/* ------------------------------------------------------------------ */
/* Provider (c): Anh ngau nhien tu /Screensavers tren the SD           */
/* ------------------------------------------------------------------ */
typedef struct {
    char name[SS_NAME_MAX];
} ss_entry_t;

static bool is_supported_img_ext(const char *name) {
    if (!name) return false;
    const char *dot = strrchr(name, '.');
    if (!dot) return false;
    return strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 ||
           strcasecmp(dot, ".jpeg") == 0 || strcasecmp(dot, ".bmp") == 0;
}

static int cmp_ss_entry(const void *a, const void *b) {
    const ss_entry_t *ea = (const ss_entry_t *)a;
    const ss_entry_t *eb = (const ss_entry_t *)b;
    return strcasecmp(ea->name, eb->name);
}

static uint32_t fnv1a_32(const char *s) {
    uint32_t h = 2166136261u;
    while (*s) {
        h ^= (uint8_t)*s++;
        h *= 16777619u;
    }
    return h ? h : 1u;
}

static DIR *open_screensavers_dir(const char **used_dir) {
    DIR *d = opendir(SS_DIR_PATH);
    if (d) {
        *used_dir = SS_DIR_PATH;
        return d;
    }
    d = opendir(SS_DIR_ALT);
    if (d) {
        *used_dir = SS_DIR_ALT;
        return d;
    }
    return NULL;
}

static bool try_render_image_file(fb_t *fb, const char *full_path) {
    FILE *f = fopen(full_path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "screensaver: khong mo duoc \"%s\"", full_path);
        return false;
    }
    struct stat st = {0};
    if (fstat(fileno(f), &st) != 0 || st.st_size <= 0 ||
        (uint64_t)st.st_size > SS_FILE_MAX_BYTES) {
        ESP_LOGW(TAG, "screensaver: kich thuoc \"%s\" khong hop le (%ld B)",
                 full_path, (long)st.st_size);
        fclose(f);
        return false;
    }
    size_t len = (size_t)st.st_size;
    uint8_t *buf = heap_caps_malloc(len, MEM_PSRAM);
    if (!buf) {
        ESP_LOGW(TAG, "screensaver: thieu PSRAM doc \"%s\" (%u B)",
                 full_path, (unsigned)len);
        fclose(f);
        return false;
    }
    bool read_ok = img_fread_psram(f, buf, len);
    fclose(f);
    if (!read_ok) {
        ESP_LOGW(TAG, "screensaver: doc loi \"%s\"", full_path);
        heap_caps_free(buf);
        return false;
    }

    static const uint8_t PNG_SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    bool is_png = (len >= 8 && memcmp(buf, PNG_SIG, 8) == 0);
    bool is_jpg = (len >= 2 && buf[0] == 0xFF && buf[1] == 0xD8);
    bool is_bmp = (len >= 2 && buf[0] == 'B' && buf[1] == 'M');

    uint8_t *gray = NULL;
    uint32_t gw = 0, gh = 0;
    esp_err_t derr = ESP_ERR_NOT_SUPPORTED;
    if (is_png) {
        derr = img_decode_png_gray(buf, len, &gray, &gw, &gh);
    } else if (is_jpg) {
        derr = img_decode_jpeg_gray(buf, len, FB_W, FB_H, true, &gray, &gw,
                                    &gh);
    } else if (is_bmp) {
        derr = img_decode_bmp_gray(buf, len, &gray, &gw, &gh);
    } else {
        ESP_LOGW(TAG, "screensaver: \"%s\" khong phai PNG/JPEG/BMP hop le",
                 full_path);
    }
    /* Giai phong file nen truoc khi khu nhieu de tiet kiem PSRAM. */
    heap_caps_free(buf);

    if (derr != ESP_OK || !gray || gw == 0 || gh == 0) {
        ESP_LOGW(TAG, "screensaver: giai ma \"%s\" that bai (%s)",
                 full_path, esp_err_to_name(derr));
        heap_caps_free(gray);
        return false;
    }

    fb_clear(fb, FB_GRAY_WHITE);
    ui_rect_t full = {0, 0, FB_W, FB_H};
    img_render_gray_fit(fb, gray, gw, gh, full, true, false);
    heap_caps_free(gray);
    ESP_LOGI(TAG, "man hinh ngu [anh]: \"%s\" (%lux%lu -> %dx%d, PSRAM)",
             full_path, (unsigned long)gw, (unsigned long)gh, FB_W, FB_H);
    return true;
}

static bool render_images_provider(fb_t *fb, int tz_offset_h) {
    if (library_ensure_mounted() != ESP_OK) {
        ESP_LOGW(TAG, "man hinh ngu [anh]: the SD chua mount — roi ve dong ho");
        return false;
    }
    const char *dir_path = NULL;
    DIR *dir = open_screensavers_dir(&dir_path);
    if (!dir) {
        ESP_LOGI(TAG, "man hinh ngu [anh]: khong co thu muc %s — roi ve dong ho",
                 SS_DIR_PATH);
        return false;
    }

    ss_entry_t *list = heap_caps_malloc(SS_MAX_FILES * sizeof(ss_entry_t),
                                        MEM_PSRAM);
    if (!list) {
        closedir(dir);
        ESP_LOGW(TAG, "man hinh ngu [anh]: thieu PSRAM quet thu muc");
        return false;
    }

    int count = 0;
    struct dirent *de;
    while (count < SS_MAX_FILES && (de = readdir(dir)) != NULL) {
        if (de->d_name[0] == '.') continue;
        if (!is_supported_img_ext(de->d_name)) continue;
        if (strlen(de->d_name) >= SS_NAME_MAX) continue;

        char full[300];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        if (n < 0 || n >= (int)sizeof(full)) continue;

        struct stat st = {0};
        if (stat(full, &st) != 0 || S_ISDIR(st.st_mode)) continue;

        snprintf(list[count].name, SS_NAME_MAX, "%s", de->d_name);
        count++;
    }
    closedir(dir);

    if (count == 0) {
        heap_caps_free(list);
        ESP_LOGI(TAG, "man hinh ngu [anh]: thu muc %s rong — roi ve dong ho",
                 dir_path);
        return false;
    }

    if (count > 1) {
        qsort(list, (size_t)count, sizeof(ss_entry_t), cmp_ss_entry);
    }

    /* Chon ngau nhien va tranh lap lai ngay anh vua hien. */
    int pick = (int)(esp_random() % (uint32_t)count);
    if (count > 1 && s_last_img_hash != 0 &&
        fnv1a_32(list[pick].name) == s_last_img_hash) {
        pick = (pick + 1 + (int)(esp_random() % (uint32_t)(count - 1))) %
               count;
    }

    int attempts = count < SS_MAX_ATTEMPTS ? count : SS_MAX_ATTEMPTS;
    bool drawn = false;
    for (int i = 0; i < attempts; i++) {
        int idx = (pick + i) % count;
        char full[300];
        int n = snprintf(full, sizeof(full), "%s/%s", dir_path, list[idx].name);
        if (n < 0 || n >= (int)sizeof(full)) continue;

        if (try_render_image_file(fb, full)) {
            s_last_img_hash = fnv1a_32(list[idx].name);
            /* 03/12 mem xin: ảnh riêng cũng hiện giờ/pin/% như bìa. */
            cover_info_bands(fb, tz_offset_h);
            drawn = true;
            break;
        }
    }

    heap_caps_free(list);
    return drawn;
}

/* ------------------------------------------------------------------ */
/* Bang dang ky provider                                               */
/* ------------------------------------------------------------------ */
static const sleep_provider_t s_providers[] = {
    {SLEEP_MODE_COVER,  "cover",  "Bìa sách",          true,  render_cover_provider},
    {SLEEP_MODE_CLOCK,  "clock",  "Đồng hồ",           false, render_clock_provider},
    {SLEEP_MODE_IMAGES, "images", "Ảnh /Screensavers", true,  render_images_provider},
};

#define PROVIDER_COUNT (sizeof(s_providers) / sizeof(s_providers[0]))

static const sleep_provider_t *find_provider(uint8_t mode) {
    for (size_t i = 0; i < PROVIDER_COUNT; i++) {
        if ((uint8_t)s_providers[i].mode == mode) {
            return &s_providers[i];
        }
    }
    return &s_providers[0];
}

const char *sleep_mode_name(uint8_t mode) {
    return find_provider(mode)->label;
}

void sleep_screen_render(fb_t *fb, int tz_offset_h, uint8_t mode,
                         sleep_render_info_t *info_out) {
    const sleep_provider_t *prov = find_provider(mode);
    if (prov->render(fb, tz_offset_h)) {
        if (info_out) {
            info_out->is_gray_image = prov->is_gray;
            info_out->actual_mode = prov->mode;
        }
        return;
    }

    /* Fallback chuan: neu provider khong ve duoc -> dung dong ho. */
    if (prov->mode != SLEEP_MODE_CLOCK) {
        const sleep_provider_t *clk = find_provider(SLEEP_MODE_CLOCK);
        (void)clk->render(fb, tz_offset_h);
        if (info_out) {
            info_out->is_gray_image = clk->is_gray;
            info_out->actual_mode = clk->mode;
        }
    } else if (info_out) {
        info_out->is_gray_image = false;
        info_out->actual_mode = SLEEP_MODE_CLOCK;
    }
}
