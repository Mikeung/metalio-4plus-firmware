// ttf_font.c — xem ttf_font.h.
#include "ttf_font.h"
#include "esp_timer.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "stb_truetype.h"

static const char *TAG = "ttf_font";

/* Cỡ chữ kiểu Kindle 1..14 -> chiều cao pixel (Mike 02/12: "Lớn" 50 px
 * cũ vẫn nhỏ). Cỡ 3/5/7 giữ đúng 33/40/50 của 3 nấc cũ (Nhỏ/Vừa/Lớn)
 * để sách đã lưu nấc cũ mở ra y như trước; trên 7 bước rộng dần. */
static const int TTF_PIXEL_HEIGHTS[TTF_FONT_LEVELS] = {
    27, 30, 33, 36, 40, 45, 50, 56, 63, 70, 78, 87, 97, 108};

/* ------------------------------------------------------------------ */
/* Tập ký tự của engine (khớp tập font nội tại đã sinh)                */
/* ------------------------------------------------------------------ */
static int build_charset(uint32_t *out, int cap) {
    int n = 0;
#define PUSH(cp)                \
    do {                        \
        if (n < cap) {          \
            out[n++] = (cp);    \
        }                       \
    } while (0)
    for (uint32_t cp = 0x20; cp <= 0x7E; cp++) PUSH(cp);   /* ASCII */
    for (uint32_t cp = 0xA0; cp <= 0xFF; cp++) PUSH(cp);   /* Latin-1 */
    PUSH(0x0102); PUSH(0x0103);  /* Ă ă */
    PUSH(0x0110); PUSH(0x0111);  /* Đ đ */
    PUSH(0x0128); PUSH(0x0129);  /* Ĩ ĩ — sót trước đợt 30/11: '?' */
    PUSH(0x0168); PUSH(0x0169);  /* Ũ ũ — sót trước đợt 30/11: '?' */
    PUSH(0x01A0); PUSH(0x01A1);  /* Ơ ơ */
    PUSH(0x01AF); PUSH(0x01B0);  /* Ư ư */
    for (uint32_t cp = 0x1EA0; cp <= 0x1EF9; cp++) PUSH(cp);  /* Việt */
    PUSH(0x2013); PUSH(0x2014);  /* – — */
    PUSH(0x2018); PUSH(0x2019); PUSH(0x201A);  /* ' ' ‚ */
    PUSH(0x201C); PUSH(0x201D); PUSH(0x201E);  /* " " „ */
    PUSH(0x2020); PUSH(0x2021);  /* † ‡ */
    PUSH(0x2026);                /* … */
    PUSH(0x2030);                /* ‰ */
    PUSH(0x2039); PUSH(0x203A);  /* ‹ › */
    PUSH(0x20AC);                /* € */
#undef PUSH
    return n;
}
#define TTF_CHARSET_MAX 320

/* Glyph nền tảng bắt buộc: thiếu/không có nét -> font bị từ chối. */
static const uint32_t TTF_PROBES[] = {0x3F, 0x0103, 0x1EBF, 0x1ED9, 0x1EEF};
static const char *const TTF_PROBE_NAMES[] = {"?", "ă", "ế", "ộ", "ữ"};
#define TTF_PROBE_COUNT 5
#define TTF_PROBE_PIXEL_HEIGHT 32.0f
#define TTF_PROBE_MIN_INK 100 /* tong do phu toi thieu cua 1 glyph that */

/* ------------------------------------------------------------------ */
/* Danh sach font sau quet                                             */
/* ------------------------------------------------------------------ */
/* Trạng thái kiểm chứng lười của từng tên file (GĐ4): scan chỉ lưu
 * tên + sắp xếp; kiểm chứng (nạp file, dò glyph) chạy khi có hàm
 * nào cần biết hợp lệ, kết quả được cache trong bảng này. */
typedef enum {
    TF_UNKNOWN = 0,
    TF_VALID,
    TF_INVALID,
} tf_state_t;

typedef struct {
    char name[TTF_NAME_MAX];
    uint8_t state;  // tf_state_t
} ttf_entry_t;

/* Bảng (64 x 65 byte = 4160 B): cap phat PSRAM o lan scan dau tien
 * (lan RAM 30/11 — truoc day la .bss tinh an RAM noi). Chi doc/ghi
 * sau khi ttf_font_scan() chay; moi duong doc deu bi chan boi
 * s_entry_count (chi scan moi tang), nen cap phat trong scan la du. */
static ttf_entry_t *s_entries;
static int s_entry_count;

static bool entries_ensure(void)
{
    if (s_entries) {
        return true;
    }
    s_entries = heap_caps_calloc(TTF_MAX_FONTS, sizeof(ttf_entry_t),
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return s_entries != NULL;
}
static char s_fonts_dir[128];

/* ------------------------------------------------------------------ */
/* Font dang dung (da dung 3 nac co)                                   */
/* ------------------------------------------------------------------ */
typedef struct {
    EpdFont font;
    EpdGlyph *glyphs;
    EpdUnicodeInterval *ivs;
    uint8_t *bitmap;
} built_level_t;

static uint8_t *s_font_data;  /* toan bo file font trong PSRAM */
static built_level_t s_built[TTF_FONT_LEVELS];
/* Thu tu dung gan nhat (LRU) — chi giu 2 co da dung: co 108 px ton
 * ~1–2 MB bitmap, PSRAM con phai chua sach (toi 12 MB). */
static uint32_t s_built_tick[TTF_FONT_LEVELS];
static uint32_t s_tick;
static stbtt_fontinfo s_info;
static int s_weight;

/* Do dam: he so tang do phu (x/16) va do nong net ngang (px/chia; 0 =
 * khong nong). Nong = lay max do phu cua d diem anh ben trai, giong
 * "emboldening" cua FreeType/Kindle; advance cong them d cho khoi dinh. */
static const uint8_t WEIGHT_GAIN16[TTF_WEIGHT_MAX + 1] = {16, 24, 24, 30};
static const uint8_t WEIGHT_DIV[TTF_WEIGHT_MAX + 1] = {0, 0, 40, 22};
static int weight_dilate(int px) {
    if (!WEIGHT_DIV[s_weight]) return 0;
    int d = px / WEIGHT_DIV[s_weight];
    return d < 1 ? 1 : d;
}
static bool s_active;
static char s_active_name[TTF_NAME_MAX];

static void free_level(built_level_t *b) {
    heap_caps_free(b->glyphs);
    heap_caps_free(b->ivs);
    heap_caps_free(b->bitmap);
    memset(b, 0, sizeof(*b));
}

static void free_built(void) {
    for (int i = 0; i < TTF_FONT_LEVELS; i++) {
        free_level(&s_built[i]);
        s_built_tick[i] = 0;
    }
    heap_caps_free(s_font_data);
    s_font_data = NULL;
    s_active = false;
    s_active_name[0] = '\0';
}

/* Nap file vao PSRAM. Tra NULL + *err khi loi (da log). */
static uint8_t *load_file(const char *path, size_t *size_out,
                          esp_err_t *err_out) {
    struct stat st;
    if (stat(path, &st) != 0) {
        ESP_LOGW(TAG, "khong stat duoc %s", path);
        *err_out = ESP_ERR_NOT_FOUND;
        return NULL;
    }
    if (st.st_size <= 0 || st.st_size > TTF_MAX_FILE_BYTES) {
        ESP_LOGW(TAG, "%s: kich thuoc %ld byte — ngoai gioi han (0, %d]",
                 path, (long)st.st_size, TTF_MAX_FILE_BYTES);
        *err_out = ESP_ERR_INVALID_SIZE;
        return NULL;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "khong mo duoc %s", path);
        *err_out = ESP_FAIL;
        return NULL;
    }
    uint8_t *buf = heap_caps_malloc((size_t)st.st_size,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) {
        fclose(f);
        ESP_LOGW(TAG, "het PSRAM cho %ld byte (%s)", (long)st.st_size,
                 path);
        *err_out = ESP_ERR_NO_MEM;
        return NULL;
    }
    size_t rd = fread(buf, 1, (size_t)st.st_size, f);
    fclose(f);
    if (rd != (size_t)st.st_size) {
        ESP_LOGW(TAG, "doc %s duoc %u/%ld byte", path, (unsigned)rd,
                 (long)st.st_size);
        heap_caps_free(buf);
        *err_out = ESP_FAIL;
        return NULL;
    }
    *size_out = (size_t)st.st_size;
    *err_out = ESP_OK;
    return buf;
}

/* Khoi tao stb tren buffer; tra false neu khong phai font stb doc duoc. */
static bool font_init(const uint8_t *data, stbtt_fontinfo *info) {
    int offset = stbtt_GetFontOffsetForIndex(data, 0);
    if (offset < 0) {
        return false;
    }
    return stbtt_InitFont(info, data, offset) != 0;
}

/* Rasterize 1 glyph o pixel height cho truoc, tra tong do phu (0 =
 * khong co net — glyph trong hoac outline stb khong doc duoc, vd CFF). */
static long glyph_ink(const stbtt_fontinfo *info, int glyph,
                      float pixel_height) {
    float scale = stbtt_ScaleForPixelHeight(info, pixel_height);
    int x0, y0, x1, y1;
    stbtt_GetGlyphBitmapBox(info, glyph, scale, scale, &x0, &y0, &x1, &y1);
    int w = x1 - x0, h = y1 - y0;
    if (w <= 0 || h <= 0 || w > 256 || h > 256) {
        return 0;
    }
    unsigned char *tmp = heap_caps_malloc((size_t)w * (size_t)h,
                                          MALLOC_CAP_8BIT);
    if (!tmp) {
        return 0;
    }
    memset(tmp, 0, (size_t)w * (size_t)h);
    stbtt_MakeGlyphBitmap(info, tmp, w, h, w, scale, scale, glyph);
    long sum = 0;
    for (int i = 0; i < w * h; i++) {
        sum += tmp[i];
    }
    heap_caps_free(tmp);
    return sum;
}

/* Kiem chung 1 file font da nap: InitFont + glyph nen tang co net. */
static bool validate_font_data(const uint8_t *data, const char *name) {
    stbtt_fontinfo info;
    if (!font_init(data, &info)) {
        ESP_LOGW(TAG, "TTF [%s]: stbtt_InitFont that bai — khong phai "
                      "TTF/OTF doc duoc",
                 name);
        return false;
    }
    for (int i = 0; i < TTF_PROBE_COUNT; i++) {
        int gi = stbtt_FindGlyphIndex(&info, (int)TTF_PROBES[i]);
        if (gi == 0) {
            ESP_LOGW(TAG, "TTF [%s]: THIEU glyph '%s' (U+%04lX) — bo qua",
                     name, TTF_PROBE_NAMES[i],
                     (unsigned long)TTF_PROBES[i]);
            return false;
        }
        long ink = glyph_ink(&info, gi, TTF_PROBE_PIXEL_HEIGHT);
        if (ink < TTF_PROBE_MIN_INK) {
            ESP_LOGW(TAG, "TTF [%s]: glyph '%s' khong rasterize duoc "
                          "(ink=%ld) — font CFF/hong, bo qua",
                     name, TTF_PROBE_NAMES[i], ink);
            return false;
        }
    }
    ESP_LOGI(TAG, "TTF [%s]: HOP LE (%d glyph nen tang tieng Viet ok, "
                  "%d glyph trong font)",
             name, TTF_PROBE_COUNT, info.numGlyphs);
    return true;
}

/* ------------------------------------------------------------------ */
/* Quet thu muc                                                        */
/* ------------------------------------------------------------------ */
static bool has_font_ext(const char *name) {
    const char *dot = strrchr(name, '.');
    if (!dot) {
        return false;
    }
    return strcasecmp(dot, ".ttf") == 0 || strcasecmp(dot, ".otf") == 0;
}

static int entry_cmp(const void *a, const void *b) {
    const ttf_entry_t *ea = a, *eb = b;
    return strcasecmp(ea->name, eb->name);
}

int ttf_font_scan(const char *fonts_dir) {
    s_entry_count = 0;
    if (!entries_ensure()) {
        ESP_LOGE(TAG, "TTF scan: khong cap phat duoc bang entries "
                      "(PSRAM)");
        return 0;
    }
    if (!fonts_dir) {
        return 0;
    }
    snprintf(s_fonts_dir, sizeof(s_fonts_dir), "%s", fonts_dir);
    DIR *d = opendir(fonts_dir);
    if (!d) {
        ESP_LOGI(TAG, "TTF scan: khong mo duoc thu muc %s — khong co "
                      "font tu do",
                 fonts_dir);
        return 0;
    }
    int n = 0;
    int skipped = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (!has_font_ext(de->d_name)) {
            continue;
        }
        size_t name_len = strlen(de->d_name);
        if (name_len >= TTF_NAME_MAX) {
            ESP_LOGW(TAG, "TTF scan: ten file qua dai, bo qua: %s",
                     de->d_name);
            continue;
        }
        if (n < TTF_MAX_FONTS) {
            memcpy(s_entries[n].name, de->d_name, name_len + 1);
            s_entries[n].state = TF_UNKNOWN;
            n++;
        } else {
            skipped++;
        }
    }
    closedir(d);
    if (skipped > 0) {
        ESP_LOGW(TAG, "TTF scan: tong so file font vuot tran %d — %d "
                      "file cuoi thu muc khong duoc liet ke",
                 TTF_MAX_FONTS, skipped);
    }
    /* Sắp xếp ABC TRƯỚC (không phân biệt hoa thường) trên TOÀN BỘ
     * tên đã quét — bản GĐ3-B2 áp trần 16 theo thứ tự thư mục thô
     * rồi mới sắp xếp nên font hợp lệ đầu tiên theo ABC có thể bị
     * cắt mất; bản này trần áp sau sắp xếp. */
    qsort(s_entries, (size_t)n, sizeof(s_entries[0]), entry_cmp);
    s_entry_count = n;
    ESP_LOGI(TAG, "TTF scan %s: %d ten file font (tran %d, da sap "
                  "xep ABC; kiem chung hop le se chay luoi khi can)",
             fonts_dir, n, TTF_MAX_FONTS);
    return n;
}

/* Kiểm chứng 1 tên (cache kết quả). true = hợp lệ. */
static bool validate_entry(int idx) {
    if (idx < 0 || idx >= s_entry_count) {
        return false;
    }
    if (s_entries[idx].state != TF_UNKNOWN) {
        return s_entries[idx].state == TF_VALID;
    }
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", s_fonts_dir,
             s_entries[idx].name);
    size_t size = 0;
    esp_err_t err = ESP_OK;
    uint8_t *data = load_file(path, &size, &err);
    bool ok = false;
    if (data) {
        ok = validate_font_data(data, s_entries[idx].name);
        heap_caps_free(data);
    }
    s_entries[idx].state = ok ? TF_VALID : TF_INVALID;
    return ok;
}

static void validate_all(void) {
    for (int i = 0; i < s_entry_count; i++) {
        (void)validate_entry(i);
    }
}

int ttf_font_count(void) {
    validate_all();
    int n = 0;
    for (int i = 0; i < s_entry_count; i++) {
        if (s_entries[i].state == TF_VALID) {
            n++;
        }
    }
    return n;
}

const char *ttf_font_name(int idx) {
    if (idx < 0) {
        return NULL;
    }
    validate_all();
    int seen = 0;
    for (int i = 0; i < s_entry_count; i++) {
        if (s_entries[i].state != TF_VALID) {
            continue;
        }
        if (seen == idx) {
            return s_entries[i].name;
        }
        seen++;
    }
    return NULL;
}

const char *ttf_font_first_valid(void) {
    /* Kiểm chứng theo thứ tự ABC, dừng ở font hợp lệ đầu tiên —
     * đúng định nghĩa "font tự động" và rẻ ở đường boot. */
    for (int i = 0; i < s_entry_count; i++) {
        if (validate_entry(i)) {
            return s_entries[i].name;
        }
    }
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Dung EpdFont cho 1 nac co                                           */
/* ------------------------------------------------------------------ */
static esp_err_t build_level(const stbtt_fontinfo *info, int level,
                             const uint32_t *charset, int charset_n,
                             built_level_t *out) {
    float scale = stbtt_ScaleForPixelHeight(
        info, (float)TTF_PIXEL_HEIGHTS[level]);
    int ascent = 0, descent = 0, line_gap = 0;
    stbtt_GetFontVMetrics(info, &ascent, &descent, &line_gap);
    int ascender = (int)lroundf(ascent * scale);
    int descender = (int)lroundf(descent * scale); /* am, khop epdiy */
    int advance_y = ascender - descender + (int)lroundf(line_gap * scale);
    if (advance_y < ascender + 4) {
        advance_y = ascender + 4;
    }

    EpdGlyph *glyphs = heap_caps_malloc(
        sizeof(EpdGlyph) * (size_t)charset_n,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    EpdUnicodeInterval *ivs = heap_caps_malloc(
        sizeof(EpdUnicodeInterval) * (size_t)charset_n,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!glyphs || !ivs) {
        heap_caps_free(glyphs);
        heap_caps_free(ivs);
        return ESP_ERR_NO_MEM;
    }

    size_t bm_cap = 128 * 1024;
    size_t bm_len = 0;
    uint8_t *bitmap = heap_caps_malloc(bm_cap,
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!bitmap) {
        heap_caps_free(glyphs);
        heap_caps_free(ivs);
        return ESP_ERR_NO_MEM;
    }

    const int dil = weight_dilate(TTF_PIXEL_HEIGHTS[level]);
    const int gain = WEIGHT_GAIN16[s_weight];
    int gcount = 0;   /* glyph da dung (chi tinh cp co glyph) */
    int ivcount = 0;  /* khoang unicode */
    for (int ci = 0; ci < charset_n; ci++) {
        uint32_t cp = charset[ci];
        int gi = stbtt_FindGlyphIndex(info, (int)cp);
        if (gi == 0) {
            continue; /* font khong co cp nay — dong khoang */
        }
        int adv = 0, lsb = 0;
        stbtt_GetGlyphHMetrics(info, gi, &adv, &lsb);
        int x0, y0, x1, y1;
        stbtt_GetGlyphBitmapBox(info, gi, scale, scale, &x0, &y0, &x1,
                                &y1);
        int w0 = x1 - x0, h = y1 - y0;
        int w = w0 > 0 ? w0 + dil : w0; /* nong net -> rong them dil */
        EpdGlyph *g = &glyphs[gcount];
        g->width = (uint16_t)(w > 0 ? w : 0);
        g->height = (uint16_t)(h > 0 ? h : 0);
        g->advance_x = (uint16_t)(lroundf(adv * scale) + dil);
        g->left = (int16_t)x0;
        g->top = (int16_t)(-y0);
        g->compressed_size = 0;
        g->data_offset = (uint32_t)bm_len;
        if (w > 0 && h > 0) {
            int byte_width = w / 2 + w % 2;
            size_t need = (size_t)byte_width * (size_t)h;
            if (bm_len + need > bm_cap) {
                while (bm_len + need > bm_cap) {
                    bm_cap *= 2;
                }
                uint8_t *grown = heap_caps_realloc(
                    bitmap, bm_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!grown) {
                    heap_caps_free(glyphs);
                    heap_caps_free(ivs);
                    heap_caps_free(bitmap);
                    return ESP_ERR_NO_MEM;
                }
                bitmap = grown;
            }
            unsigned char *tmp = heap_caps_malloc((size_t)w * (size_t)h,
                                                  MALLOC_CAP_8BIT);
            if (!tmp) {
                heap_caps_free(glyphs);
                heap_caps_free(ivs);
                heap_caps_free(bitmap);
                return ESP_ERR_NO_MEM;
            }
            memset(tmp, 0, (size_t)w * (size_t)h);
            /* Ve glyph goc (rong w0) vao tmp (rong w), roi nong + tang do
             * phu tung hang tai cho tu phai sang trai. */
            stbtt_MakeGlyphBitmap(info, tmp, w0, h, w, scale, scale, gi);
            if (gain != 16 || dil > 0) {
                for (int gy = 0; gy < h; gy++) {
                    unsigned char *row = tmp + (size_t)gy * (size_t)w;
                    for (int gx = w - 1; gx >= 0; gx--) {
                        int m = 0;
                        for (int k = 0; k <= dil; k++) {
                            int sx = gx - k;
                            if (sx >= 0 && sx < w0 && row[sx] > m) {
                                m = row[sx];
                            }
                        }
                        m = m * gain / 16;
                        row[gx] = (unsigned char)(m > 255 ? 255 : m);
                    }
                }
            }
            /* 8-bit do phu -> 4-bit dong goi kieu epdiy (x chan = nibble
             * thap, x le = nibble cao — khop text.c). */
            for (int gy = 0; gy < h; gy++) {
                for (int gx = 0; gx < w; gx += 2) {
                    uint8_t lo = (uint8_t)(tmp[gy * w + gx] >> 4);
                    uint8_t hi = 0;
                    if (gx + 1 < w) {
                        hi = (uint8_t)(tmp[gy * w + gx + 1] >> 4);
                    }
                    bitmap[bm_len + (size_t)gy * byte_width + gx / 2] =
                        (uint8_t)(lo | (hi << 4));
                }
            }
            heap_caps_free(tmp);
            bm_len += need;
        }
        /* Gop khoang: cp lien tiep + glyph lien tiep -> cung 1 khoang. */
        if (ivcount > 0 && ivs[ivcount - 1].last == cp - 1 &&
            ivs[ivcount - 1].offset + (ivs[ivcount - 1].last -
                                       ivs[ivcount - 1].first + 1) ==
                (uint32_t)gcount) {
            ivs[ivcount - 1].last = cp;
        } else {
            ivs[ivcount].first = cp;
            ivs[ivcount].last = cp;
            ivs[ivcount].offset = (uint32_t)gcount;
            ivcount++;
        }
        gcount++;
    }

    out->glyphs = glyphs;
    out->ivs = ivs;
    out->bitmap = bitmap;
    out->font.bitmap = bitmap;
    out->font.glyph = glyphs;
    out->font.intervals = ivs;
    out->font.interval_count = (uint32_t)ivcount;
    out->font.compressed = false;
    out->font.advance_y = (uint16_t)advance_y;
    out->font.ascender = ascender;
    out->font.descender = descender;
    ESP_LOGI(TAG, "TTF dung nac %d (%d px): %d glyph, %d khoang, bitmap "
                  "%u byte, advance_y=%d asc=%d desc=%d",
             level, TTF_PIXEL_HEIGHTS[level], gcount, ivcount,
             (unsigned)bm_len, advance_y, ascender, descender);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Chon font                                                           */
/* ------------------------------------------------------------------ */
esp_err_t ttf_font_select(const char *fonts_dir, const char *name) {
    if (!name) {
        free_built();
        ESP_LOGI(TAG, "TTF: bo chon — dung font noi tai");
        return ESP_OK;
    }
    const char *dir = fonts_dir ? fonts_dir : s_fonts_dir;
    char path[192];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    size_t size = 0;
    esp_err_t err = ESP_OK;
    uint8_t *data = load_file(path, &size, &err);
    if (!data) {
        ESP_LOGW(TAG, "TTF select [%s]: nap file loi %s — giu lua chon cu",
                 name, esp_err_to_name(err));
        return err;
    }
    stbtt_fontinfo info;
    if (!font_init(data, &info) ||
        !validate_font_data(data, name)) {
        ESP_LOGW(TAG, "TTF select [%s]: kiem chung that bai — giu lua "
                      "chon cu",
                 name);
        heap_caps_free(data);
        return ESP_ERR_INVALID_ARG;
    }
    /* Dung thu 1 co (co 5 = Vua cu) vao bo nho tam: loi thi lua chon
     * cu van nguyen. Cac co khac dung luoi trong ttf_font_for_level. */
    built_level_t probe;
    memset(&probe, 0, sizeof(probe));
    uint32_t charset[TTF_CHARSET_MAX];
    int charset_n = build_charset(charset, TTF_CHARSET_MAX);
    const int probe_lv = 4;
    err = build_level(&info, probe_lv, charset, charset_n, &probe);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "TTF select [%s]: dung co %d loi %s — giu lua chon cu",
                 name, probe_lv + 1, esp_err_to_name(err));
        heap_caps_free(data);
        return err;
    }
    free_built();
    s_font_data = data;
    s_info = info; /* info tro vao data — data song toi lan free_built */
    s_built[probe_lv] = probe;
    s_built_tick[probe_lv] = ++s_tick;
    snprintf(s_active_name, sizeof(s_active_name), "%s", name);
    s_active = true;
    /* Font vừa nạp đã qua kiểm chứng đầy đủ trong select: cập nhật
     * cache lười để các đường liệt kê khỏi kiểm chứng lại. */
    for (int i = 0; i < s_entry_count; i++) {
        if (strcasecmp(s_entries[i].name, name) == 0) {
            s_entries[i].state = TF_VALID;
            break;
        }
    }
    ESP_LOGI(TAG, "TTF: DANG DUNG font tu do \"%s\" (file %u byte)", name,
             (unsigned)size);
    return ESP_OK;
}

bool ttf_font_active(void) {
    return s_active;
}

const char *ttf_font_active_name(void) {
    return s_active ? s_active_name : NULL;
}

const EpdFont *ttf_font_for_level(int level) {
    if (!s_active || level < 0 || level >= TTF_FONT_LEVELS) {
        return NULL;
    }
    if (!s_built[level].glyphs) {
        /* Bo co it dung nhat neu da giu du 2 co. */
        int n = 0, old_i = -1;
        for (int i = 0; i < TTF_FONT_LEVELS; i++) {
            if (s_built[i].glyphs) {
                n++;
                if (old_i < 0 || s_built_tick[i] < s_built_tick[old_i]) {
                    old_i = i;
                }
            }
        }
        if (n >= 2 && old_i >= 0) {
            free_level(&s_built[old_i]);
        }
        uint32_t charset[TTF_CHARSET_MAX];
        int charset_n = build_charset(charset, TTF_CHARSET_MAX);
        int64_t t0 = esp_timer_get_time();
        esp_err_t err = build_level(&s_info, level, charset, charset_n,
                                    &s_built[level]);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "TTF dung co %d loi %s — dung font noi tai",
                     level + 1, esp_err_to_name(err));
            memset(&s_built[level], 0, sizeof(s_built[level]));
            return NULL;
        }
        ESP_LOGI(TAG, "TTF dung co %d mat %lld ms", level + 1,
                 (long long)((esp_timer_get_time() - t0) / 1000));
    }
    s_built_tick[level] = ++s_tick;
    return &s_built[level].font;
}

void ttf_font_set_weight(int weight) {
    if (weight < 0) weight = 0;
    if (weight > TTF_WEIGHT_MAX) weight = TTF_WEIGHT_MAX;
    if (weight == s_weight) return;
    s_weight = weight;
    /* Bo cac co da dung (giu file font + s_info); dung lai luoi. */
    for (int i = 0; i < TTF_FONT_LEVELS; i++) {
        free_level(&s_built[i]);
        s_built_tick[i] = 0;
    }
    ESP_LOGI(TAG, "TTF do dam -> %d", weight);
}

int ttf_font_weight(void) {
    return s_weight;
}

int ttf_font_level_px(int level) {
    if (level < 0 || level >= TTF_FONT_LEVELS) {
        return 0;
    }
    return TTF_PIXEL_HEIGHTS[level];
}
