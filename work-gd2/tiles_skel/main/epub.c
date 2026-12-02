// epub.c — xem epub.h.
//
// Nguon goc code: viet moi cho du an. Chi dung API cua: miniz ROM
// (tinfl — MIT, xem THIRD_PARTY_NOTICES.md), TJpgDec ROM (ChaN),
// ESP-IDF (Apache-2.0). Phan giai nen luong cua so vong 32 KB trong
// zip_stream_entry() tham khao mo hinh InflateStream cua CrossPoint
// (MIT, ref-msc3/crosspoint/lib/miniz/src/InflateStream.cpp). Dinh
// dang ZIP/EPUB/OPF/NCX doc theo dac ta cong khai (PKWARE APPNOTE,
// EPUB 3.3 / OCF / OPF cua W3C).
#include "epub.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "img_gray.h"
#include "library.h"
#include "miniz.h"
#include "reader.h"
#include "store.h"
#include "text.h"
#include "ui.h"
#include "xhtml_text.h"
#include "xml_lite.h"

static const char *TAG = "epub";

#define EPUB_MAX_ENTRIES 8192
#define EPUB_MAX_ITEMS_LIMIT 8192
#define EPUB_MAX_TOC_LIMIT 8192
#define EPUB_MAX_MEMBER_BYTES (16 * 1024 * 1024)
#define EPUB_COVER_MAX_BYTES (8 * 1024 * 1024)
#define EPUB_INFLATE_IN_BYTES 8192

#define MEM_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)

/* ------------------------------------------------------------------ */
/* Trang thai                                                          */
/* ------------------------------------------------------------------ */
typedef struct {
    char *name;
    uint32_t method;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_off;
} zip_entry_t;

typedef struct {
    int zip_idx;           // chi so trong s_za.entries (-1 neu thieu)
    uint32_t uncomp_size;  // kich thuoc XHTML chua nen (byte)
    uint64_t cum_bytes;    // tong uncomp_size cac chuong truoc
    char name[EPUB_CHAPTER_NAME_MAX];
} epub_chapter_rec_t;

enum { COVER_FMT_NONE = 0, COVER_FMT_JPEG, COVER_FMT_PNG, COVER_FMT_OTHER };

typedef struct {
    FILE *file;
    zip_entry_t *entries;
    int count;
} zip_archive_t;

static bool s_open;
static char s_path[LIB_PATH_MAX];
static char s_title[LIB_TITLE_MAX];
static char s_author[LIB_TITLE_MAX];
static int s_init_font_idx;
static zip_archive_t s_za;
static epub_chapter_rec_t *s_chapters;
static int s_chapter_count;
static int s_cur_chap = -1;
static uint64_t s_total_xhtml_bytes;

static uint8_t *s_cover_data;
static size_t s_cover_len;
static int s_cover_fmt;
static uint8_t *s_cover_gray;  // anh xam 8-bit da giai ma (cache)
static uint32_t s_cover_w, s_cover_h;
static bool s_cover_decode_tried;
static char s_cover_fail[96];

/* ------------------------------------------------------------------ */
/* Tien ich nho                                                        */
/* ------------------------------------------------------------------ */
static uint16_t rd16le(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static uint32_t rd32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static char *xstrdup(const char *s) {
    size_t n = strlen(s) + 1;
    char *p = heap_caps_malloc(n, MEM_PSRAM);
    if (p) {
        memcpy(p, s, n);
    }
    return p;
}

static bool tag_is(const xml_tag_t *t, const char *name) {
    size_t n = strlen(name);
    return t->name_len == n && memcmp(t->name, name, n) == 0;
}

/* ------------------------------------------------------------------ */
/* ZIP: doc central directory + trich xuat member                      */
/* ------------------------------------------------------------------ */
static int cmp_zip_entry(const void *a, const void *b) {
    const zip_entry_t *ea = (const zip_entry_t *)a;
    const zip_entry_t *eb = (const zip_entry_t *)b;
    return strcmp(ea->name, eb->name);
}

static void zip_free_table_ctx(zip_archive_t *za) {
    if (za->entries) {
        for (int i = 0; i < za->count; i++) {
            heap_caps_free(za->entries[i].name);
        }
        heap_caps_free(za->entries);
        za->entries = NULL;
    }
    za->count = 0;
}

static void zip_free_table(void) {
    zip_free_table_ctx(&s_za);
}

static esp_err_t zip_open_table_ctx(zip_archive_t *za, FILE *f) {
    za->file = f;
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    if (fsize < 22) {
        ESP_LOGE(TAG, "zip: file qua nho (%ld byte)", fsize);
        return ESP_ERR_INVALID_SIZE;
    }
    size_t tail_len = (size_t)fsize;
    if (tail_len > 22 + 65535) {
        tail_len = 22 + 65535;
    }
    uint8_t *tail = heap_caps_malloc(tail_len, MEM_PSRAM);
    if (!tail) {
        return ESP_ERR_NO_MEM;
    }
    fseek(f, fsize - (long)tail_len, SEEK_SET);
    if (!img_fread_psram(f, tail, tail_len)) {
        heap_caps_free(tail);
        return ESP_FAIL;
    }
    /* Tim EOCD tu cuoi: chu ky 'PK\x05\x06'. */
    long eocd = -1;
    for (long i = (long)tail_len - 22; i >= 0; i--) {
        if (tail[i] == 'P' && tail[i + 1] == 'K' && tail[i + 2] == 5 &&
            tail[i + 3] == 6) {
            eocd = i;
            break;
        }
    }
    if (eocd < 0) {
        ESP_LOGE(TAG, "zip: khong tim thay EOCD — khong phai file zip/"
                      "epub hop le");
        heap_caps_free(tail);
        return ESP_ERR_INVALID_RESPONSE;
    }
    uint32_t total = rd16le(tail + eocd + 10);
    uint32_t cd_size = rd32le(tail + eocd + 12);
    uint32_t cd_off = rd32le(tail + eocd + 16);
    heap_caps_free(tail);
    if (total == 0xFFFF || cd_off == 0xFFFFFFFF || cd_size == 0xFFFFFFFF) {
        ESP_LOGE(TAG, "zip: ZIP64 chua ho tro");
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (total == 0 || total > EPUB_MAX_ENTRIES) {
        ESP_LOGE(TAG, "zip: so member %lu ngoai khoang ho tro (1..%d)",
                 (unsigned long)total, EPUB_MAX_ENTRIES);
        return ESP_ERR_INVALID_SIZE;
    }
    if (cd_size == 0 || cd_size > 32u * 1024 * 1024 ||
        (uint64_t)cd_off + cd_size > (uint64_t)fsize) {
        ESP_LOGE(TAG, "zip: central directory hong (off=%lu size=%lu)",
                 (unsigned long)cd_off, (unsigned long)cd_size);
        return ESP_ERR_INVALID_RESPONSE;
    }
    uint8_t *cd = heap_caps_malloc(cd_size, MEM_PSRAM);
    if (!cd) {
        return ESP_ERR_NO_MEM;
    }
    fseek(f, (long)cd_off, SEEK_SET);
    if (!img_fread_psram(f, cd, cd_size)) {
        heap_caps_free(cd);
        return ESP_FAIL;
    }
    za->entries = heap_caps_calloc(total, sizeof(zip_entry_t), MEM_PSRAM);
    if (!za->entries) {
        heap_caps_free(cd);
        return ESP_ERR_NO_MEM;
    }
    za->count = (int)total; /* de zip_free_table_ctx don dung khi loi */
    size_t p = 0;
    int n = 0;
    while (p + 46 <= cd_size && n < (int)total) {
        if (!(cd[p] == 'P' && cd[p + 1] == 'K' && cd[p + 2] == 1 &&
              cd[p + 3] == 2)) {
            ESP_LOGE(TAG, "zip: central directory hong tai member %d", n);
            heap_caps_free(cd);
            zip_free_table_ctx(za);
            return ESP_ERR_INVALID_RESPONSE;
        }
        uint16_t nlen = rd16le(cd + p + 28);
        uint16_t xlen = rd16le(cd + p + 30);
        uint16_t clen = rd16le(cd + p + 32);
        if (p + 46 + nlen > cd_size) {
            break;
        }
        zip_entry_t *e = &za->entries[n];
        e->method = rd16le(cd + p + 10);
        e->comp_size = rd32le(cd + p + 20);
        e->uncomp_size = rd32le(cd + p + 24);
        e->local_off = rd32le(cd + p + 42);
        e->name = heap_caps_malloc((size_t)nlen + 1, MEM_PSRAM);
        if (!e->name) {
            heap_caps_free(cd);
            zip_free_table_ctx(za);
            return ESP_ERR_NO_MEM;
        }
        memcpy(e->name, cd + p + 46, nlen);
        e->name[nlen] = '\0';
        n++;
        p += 46 + (size_t)nlen + xlen + clen;
    }
    heap_caps_free(cd);
    za->count = n;
    if (n == 0) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (n > 1) {
        /* Sap xep theo ten de zip_find_ctx dung tim nhi phan O(log N). */
        qsort(za->entries, (size_t)n, sizeof(zip_entry_t), cmp_zip_entry);
    }
    return ESP_OK;
}

static esp_err_t zip_open_table(FILE *f) {
    esp_err_t err = zip_open_table_ctx(&s_za, f);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "zip: doc central directory OK — %d member", s_za.count);
    }
    return err;
}

static int zip_find_ctx(const zip_archive_t *za, const char *name) {
    if (!za || !za->entries || za->count <= 0 || !name) {
        return -1;
    }
    int lo = 0, hi = za->count - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(za->entries[mid].name, name);
        if (c == 0) {
            return mid;
        }
        if (c < 0) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

static int zip_find(const char *name) {
    return zip_find_ctx(&s_za, name);
}

static esp_err_t zip_seek_data(FILE *f, const zip_entry_t *e) {
    uint8_t hdr[30];
    fseek(f, (long)e->local_off, SEEK_SET);
    if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        !(hdr[0] == 'P' && hdr[1] == 'K' && hdr[2] == 3 && hdr[3] == 4)) {
        ESP_LOGE(TAG, "zip: local header hong cho %s", e->name);
        return ESP_ERR_INVALID_RESPONSE;
    }
    uint32_t skip = (uint32_t)rd16le(hdr + 26) + (uint32_t)rd16le(hdr + 28);
    if (skip <= 256) {
        uint8_t dummy[256];
        if (skip > 0 && fread(dummy, 1, skip, f) != skip) {
            return ESP_FAIL;
        }
    } else {
        long data_off = (long)e->local_off + 30 + (long)skip;
        fseek(f, data_off, SEEK_SET);
    }
    return ESP_OK;
}

/* Trich 1 member ra buffer PSRAM moi (caller heap_caps_free).
 * *out_len = kich thuoc giai nen. */
static esp_err_t zip_extract_ctx(zip_archive_t *za, int idx, uint8_t **out,
                                 size_t *out_len) {
    *out = NULL;
    *out_len = 0;
    if (idx < 0 || idx >= za->count || !za->file) {
        return ESP_ERR_INVALID_ARG;
    }
    const zip_entry_t *e = &za->entries[idx];
    if (e->uncomp_size > EPUB_MAX_MEMBER_BYTES) {
        ESP_LOGE(TAG, "zip: member %s qua lon (%lu byte > %d)",
                 e->name, (unsigned long)e->uncomp_size,
                 EPUB_MAX_MEMBER_BYTES);
        return ESP_ERR_INVALID_SIZE;
    }
    if (e->method != 0 && e->method != 8) {
        ESP_LOGE(TAG, "zip: member %s dung method %lu — chi ho tro stored/"
                      "deflate",
                 e->name, (unsigned long)e->method);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (e->method == 0 && e->comp_size != e->uncomp_size) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    esp_err_t serr = zip_seek_data(za->file, e);
    if (serr != ESP_OK) {
        return serr;
    }
    uint8_t *buf = heap_caps_malloc(e->uncomp_size ? e->uncomp_size : 1,
                                    MEM_PSRAM);
    if (!buf) {
        return ESP_ERR_NO_MEM;
    }
    if (e->method == 0) {
        if (e->uncomp_size > 0 &&
            !img_fread_psram(za->file, buf, e->uncomp_size)) {
            heap_caps_free(buf);
            return ESP_FAIL;
        }
        *out = buf;
        *out_len = e->uncomp_size;
        return ESP_OK;
    }
    uint8_t *comp = heap_caps_malloc(e->comp_size ? e->comp_size : 1,
                                     MEM_PSRAM);
    if (!comp) {
        heap_caps_free(buf);
        return ESP_ERR_NO_MEM;
    }
    if (e->comp_size > 0 &&
        !img_fread_psram(za->file, comp, e->comp_size)) {
        heap_caps_free(comp);
        heap_caps_free(buf);
        return ESP_FAIL;
    }
    esp_err_t err = img_inflate_tinfl(comp, e->comp_size, buf,
                                      e->uncomp_size, false);
    heap_caps_free(comp);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "zip: giai nen %s loi", e->name);
        heap_caps_free(buf);
        return err;
    }
    *out = buf;
    *out_len = e->uncomp_size;
    return ESP_OK;
}

/* Bo nho tam tai su dung khi giai nen luong chuong (chi ~48 KB PSRAM). */
typedef struct {
    tinfl_decompressor *dec;
    uint8_t *window;  // TINFL_LZ_DICT_SIZE (32 KB)
    uint8_t *in_buf;  // EPUB_INFLATE_IN_BYTES (8 KB)
} chap_inflate_ctx_t;

static void chap_inflate_free(chap_inflate_ctx_t *ic) {
    if (!ic) {
        return;
    }
    heap_caps_free(ic->dec);
    heap_caps_free(ic->window);
    heap_caps_free(ic->in_buf);
    memset(ic, 0, sizeof(*ic));
}

static bool chap_inflate_ensure(chap_inflate_ctx_t *ic, bool need_inflate) {
    if (!ic->in_buf) {
        ic->in_buf = heap_caps_malloc(EPUB_INFLATE_IN_BYTES, MEM_PSRAM);
        if (!ic->in_buf) return false;
    }
    if (need_inflate) {
        if (!ic->dec) {
            ic->dec = heap_caps_malloc(sizeof(tinfl_decompressor), MEM_PSRAM);
            if (!ic->dec) return false;
        }
        if (!ic->window) {
            ic->window = heap_caps_malloc(TINFL_LZ_DICT_SIZE, MEM_PSRAM);
            if (!ic->window) return false;
        }
    }
    return true;
}

typedef bool (*zip_stream_cb_t)(void *ctx, const uint8_t *data, size_t len);

/* Giai nen member `idx` theo luong (cua so vong 32 KB kieu InflateStream
 * cua CrossPoint, MIT) — khong cap phat buffer comp hay XHTML tho. */
static esp_err_t zip_stream_entry(FILE *f, int idx, chap_inflate_ctx_t *ic,
                                  zip_stream_cb_t cb, void *cb_ctx) {
    if (!f || idx < 0 || idx >= s_za.count || !ic || !cb) {
        return ESP_ERR_INVALID_ARG;
    }
    const zip_entry_t *e = &s_za.entries[idx];
    if (e->uncomp_size > EPUB_MAX_MEMBER_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (e->method != 0 && e->method != 8) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (e->method == 0 && e->comp_size != e->uncomp_size) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (e->uncomp_size == 0) {
        return ESP_OK;
    }
    esp_err_t serr = zip_seek_data(f, e);
    if (serr != ESP_OK) {
        return serr;
    }
    if (!chap_inflate_ensure(ic, e->method == 8)) {
        return ESP_ERR_NO_MEM;
    }
    if (e->method == 0) {
        uint32_t rem = e->uncomp_size;
        uint32_t yields = 0;
        while (rem > 0) {
            size_t want = rem > EPUB_INFLATE_IN_BYTES ? EPUB_INFLATE_IN_BYTES
                                                      : (size_t)rem;
            if (!img_fread_psram(f, ic->in_buf, want)) {
                return ESP_FAIL;
            }
            if (!cb(cb_ctx, ic->in_buf, want)) {
                return ESP_OK; /* sink chu dong dung (cham tran) */
            }
            rem -= (uint32_t)want;
            yields += (uint32_t)want;
            if (yields >= 128u * 1024u) {
                yields = 0;
                vTaskDelay(1);
            }
        }
        return ESP_OK;
    }

    tinfl_init(ic->dec);
    size_t window_pos = 0;
    size_t comp_rem = e->comp_size;
    const uint8_t *in_ptr = ic->in_buf;
    size_t in_avail = 0;
    uint32_t total_out = 0;
    uint32_t since_yield = 0;

    for (;;) {
        if (in_avail == 0 && comp_rem > 0) {
            size_t want = comp_rem > EPUB_INFLATE_IN_BYTES
                              ? EPUB_INFLATE_IN_BYTES
                              : comp_rem;
            if (!img_fread_psram(f, ic->in_buf, want)) {
                return ESP_FAIL;
            }
            comp_rem -= want;
            in_ptr = ic->in_buf;
            in_avail = want;
        }
        mz_uint32 flags = (comp_rem > 0) ? TINFL_FLAG_HAS_MORE_INPUT : 0;
        size_t in_bytes = in_avail;
        /* Luon de out_bytes toi cuoi cua so 32 KB de tinfl wrap dung. */
        size_t out_bytes = TINFL_LZ_DICT_SIZE - window_pos;
        tinfl_status st = tinfl_decompress(ic->dec, in_ptr, &in_bytes,
                                           ic->window, ic->window + window_pos,
                                           &out_bytes, flags);
        in_ptr += in_bytes;
        in_avail -= in_bytes;
        if (out_bytes > 0) {
            total_out += (uint32_t)out_bytes;
            since_yield += (uint32_t)out_bytes;
            if (!cb(cb_ctx, ic->window + window_pos, out_bytes)) {
                return ESP_OK; /* sink chu dong dung */
            }
            window_pos = (window_pos + out_bytes) & (TINFL_LZ_DICT_SIZE - 1);
            if (since_yield >= 128u * 1024u) {
                since_yield = 0;
                vTaskDelay(1);
            }
        }
        if (st == TINFL_STATUS_DONE) {
            if (total_out != e->uncomp_size) {
                ESP_LOGW(TAG, "tinfl stream %s: ra %lu/%lu byte", e->name,
                         (unsigned long)total_out,
                         (unsigned long)e->uncomp_size);
            }
            return ESP_OK;
        }
        if (st < TINFL_STATUS_DONE) {
            ESP_LOGE(TAG, "tinfl stream %s: status=%d", e->name, (int)st);
            return ESP_FAIL;
        }
        if (st == TINFL_STATUS_NEEDS_MORE_INPUT && comp_rem == 0 &&
            in_avail == 0) {
            ESP_LOGE(TAG, "tinfl stream %s: thieu du lieu nen", e->name);
            return ESP_FAIL;
        }
    }
}

static esp_err_t zip_extract_by_name_ctx(zip_archive_t *za, const char *name,
                                         uint8_t **out, size_t *out_len) {
    int idx = zip_find_ctx(za, name);
    if (idx < 0) {
        ESP_LOGE(TAG, "zip: khong co member %s", name);
        return ESP_ERR_NOT_FOUND;
    }
    return zip_extract_ctx(za, idx, out, out_len);
}

static esp_err_t zip_extract_by_name(const char *name, uint8_t **out,
                                     size_t *out_len) {
    return zip_extract_by_name_ctx(&s_za, name, out, out_len);
}

/* ------------------------------------------------------------------ */
/* Duong dan href: giai %XX, bo #fragment, chuan hoa . / ..            */
/* ------------------------------------------------------------------ */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void resolve_href(const char *base_dir, const char *href,
                         char *out, size_t out_cap) {
    char decoded[LIB_PATH_MAX];
    size_t d = 0;
    for (size_t i = 0; href[i] && href[i] != '#'; i++) {
        char c = href[i];
        if (c == '%' && hexval(href[i + 1]) >= 0 &&
            hexval(href[i + 2]) >= 0) {
            c = (char)(hexval(href[i + 1]) * 16 + hexval(href[i + 2]));
            i += 2;
        }
        if (d + 1 < sizeof(decoded)) {
            decoded[d++] = c;
        }
    }
    decoded[d] = '\0';

    char joined[LIB_PATH_MAX * 2];
    if (decoded[0] == '/') {
        snprintf(joined, sizeof(joined), "%s", decoded + 1);
    } else if (base_dir && base_dir[0]) {
        snprintf(joined, sizeof(joined), "%s/%s", base_dir, decoded);
    } else {
        snprintf(joined, sizeof(joined), "%s", decoded);
    }
    /* Chuan hoa: tach doan theo '/', '.' bo qua, '..' lui 1 doan. */
    char *segs[64];
    int nseg = 0;
    char *copy = joined;
    char *tok = strtok(copy, "/");
    while (tok && nseg < 64) {
        if (strcmp(tok, ".") == 0) {
            /* bo qua */
        } else if (strcmp(tok, "..") == 0) {
            if (nseg > 0) {
                nseg--;
            }
        } else {
            segs[nseg++] = tok;
        }
        tok = strtok(NULL, "/");
    }
    size_t o = 0;
    out[0] = '\0';
    for (int i = 0; i < nseg; i++) {
        size_t sl = strlen(segs[i]);
        if (o + sl + 2 > out_cap) {
            break;
        }
        if (i > 0) {
            out[o++] = '/';
        }
        memcpy(out + o, segs[i], sl);
        o += sl;
        out[o] = '\0';
    }
}

static void dir_of(const char *path, char *out, size_t out_cap) {
    const char *slash = strrchr(path, '/');
    if (!slash) {
        out[0] = '\0';
        return;
    }
    size_t n = (size_t)(slash - path);
    if (n >= out_cap) {
        n = out_cap - 1;
    }
    memcpy(out, path, n);
    out[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* OPF: metadata + manifest + spine                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    char *id;
    char *href;  // da resolve thanh duong dan zip
    char *mtype;
    char *props;
} opf_item_t;

typedef struct {
    opf_item_t *items;
    int item_count;
    int *spine;  // chi so item theo thu tu doc
    int spine_count;
    char title[LIB_TITLE_MAX];
    char author[LIB_TITLE_MAX];
    char cover_id[64];
    char ncx_id[64];
} opf_t;

static void opf_free(opf_t *opf) {
    if (!opf) {
        return;
    }
    if (opf->items) {
        for (int i = 0; i < opf->item_count; i++) {
            heap_caps_free(opf->items[i].id);
            heap_caps_free(opf->items[i].href);
            heap_caps_free(opf->items[i].mtype);
            heap_caps_free(opf->items[i].props);
        }
        heap_caps_free(opf->items);
    }
    heap_caps_free(opf->spine);
    memset(opf, 0, sizeof(*opf));
}

typedef struct {
    const char *id;
    int idx;
} opf_id_map_t;

static int cmp_opf_id(const void *a, const void *b) {
    const opf_id_map_t *ea = (const opf_id_map_t *)a;
    const opf_id_map_t *eb = (const opf_id_map_t *)b;
    return strcmp(ea->id, eb->id);
}

static int opf_id_map_find(const opf_id_map_t *map, int n, const char *id) {
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(map[mid].id, id);
        if (c == 0) {
            return map[mid].idx;
        }
        if (c < 0) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return -1;
}

static int opf_find_item(const opf_t *opf, const char *id) {
    if (!id || !id[0]) {
        return -1;
    }
    for (int i = 0; i < opf->item_count; i++) {
        if (opf->items[i].id && strcmp(opf->items[i].id, id) == 0) {
            return i;
        }
    }
    return -1;
}

static esp_err_t opf_parse(const char *text, size_t len,
                           const char *opf_dir, opf_t *opf) {
    memset(opf, 0, sizeof(*opf));
    int item_cap = 256;
    int idref_cap = 256;
    opf->items = heap_caps_calloc((size_t)item_cap, sizeof(opf_item_t),
                                  MEM_PSRAM);
    /* itemref luu tam dang idref, resolve sau khi doc het manifest. */
    char (*idrefs)[64] = heap_caps_calloc((size_t)idref_cap, 64, MEM_PSRAM);
    bool *linear = heap_caps_calloc((size_t)idref_cap, sizeof(bool),
                                    MEM_PSRAM);
    if (!opf->items || !idrefs || !linear) {
        heap_caps_free(idrefs);
        heap_caps_free(linear);
        opf_free(opf);
        return ESP_ERR_NO_MEM;
    }
    int idref_count = 0;
    const char *end = text + len;
    const char *cur = text;
    xml_tag_t t;
    uint32_t tag_cnt = 0;
    while (xml_next_tag(&cur, end, &t)) {
        if ((++tag_cnt & 511u) == 0) {
            vTaskDelay(1);
        }
        if (t.closing) {
            continue;
        }
        if (tag_is(&t, "dc:title") || tag_is(&t, "title")) {
            if (!opf->title[0]) {
                char nm[16];
                size_t nl = t.name_len < sizeof(nm) - 1
                                ? t.name_len
                                : sizeof(nm) - 1;
                memcpy(nm, t.name, nl);
                nm[nl] = '\0';
                xml_element_text(t.after, end, nm, opf->title,
                                 sizeof(opf->title));
            }
        } else if (tag_is(&t, "dc:creator") || tag_is(&t, "creator")) {
            if (!opf->author[0]) {
                char nm[16];
                size_t nl = t.name_len < sizeof(nm) - 1
                                ? t.name_len
                                : sizeof(nm) - 1;
                memcpy(nm, t.name, nl);
                nm[nl] = '\0';
                xml_element_text(t.after, end, nm, opf->author,
                                 sizeof(opf->author));
            }
        } else if (tag_is(&t, "meta")) {
            char name[64], content[64];
            if (xml_tag_attr(&t, "name", name, sizeof(name)) &&
                strcmp(name, "cover") == 0 &&
                xml_tag_attr(&t, "content", content, sizeof(content))) {
                snprintf(opf->cover_id, sizeof(opf->cover_id), "%s",
                         content);
            }
        } else if (tag_is(&t, "item")) {
            if (opf->item_count >= item_cap) {
                if (item_cap >= EPUB_MAX_ITEMS_LIMIT) {
                    continue;
                }
                int ncap = item_cap * 2;
                if (ncap > EPUB_MAX_ITEMS_LIMIT) ncap = EPUB_MAX_ITEMS_LIMIT;
                opf_item_t *gi = heap_caps_realloc(
                    opf->items, (size_t)ncap * sizeof(opf_item_t), MEM_PSRAM);
                if (!gi) {
                    continue;
                }
                memset(gi + item_cap, 0,
                       (size_t)(ncap - item_cap) * sizeof(opf_item_t));
                opf->items = gi;
                item_cap = ncap;
            }
            char id[64], href[LIB_PATH_MAX], mt[96], props[128];
            if (!xml_tag_attr(&t, "id", id, sizeof(id)) ||
                !xml_tag_attr(&t, "href", href, sizeof(href))) {
                continue;
            }
            if (!xml_tag_attr(&t, "media-type", mt, sizeof(mt))) {
                mt[0] = '\0';
            }
            if (!xml_tag_attr(&t, "properties", props, sizeof(props))) {
                props[0] = '\0';
            }
            opf_item_t *it = &opf->items[opf->item_count];
            char resolved[LIB_PATH_MAX];
            resolve_href(opf_dir, href, resolved, sizeof(resolved));
            it->id = xstrdup(id);
            it->href = xstrdup(resolved);
            it->mtype = xstrdup(mt);
            it->props = xstrdup(props);
            if (!it->id || !it->href || !it->mtype || !it->props) {
                opf_free(opf);
                heap_caps_free(idrefs);
                heap_caps_free(linear);
                return ESP_ERR_NO_MEM;
            }
            opf->item_count++;
        } else if (tag_is(&t, "spine")) {
            char toc[64];
            if (xml_tag_attr(&t, "toc", toc, sizeof(toc))) {
                snprintf(opf->ncx_id, sizeof(opf->ncx_id), "%s", toc);
            }
        } else if (tag_is(&t, "itemref")) {
            char idref[64], lin[16];
            if (!xml_tag_attr(&t, "idref", idref, sizeof(idref))) {
                continue;
            }
            if (idref_count >= idref_cap) {
                if (idref_cap >= EPUB_MAX_ITEMS_LIMIT) {
                    continue;
                }
                int ncap = idref_cap * 2;
                if (ncap > EPUB_MAX_ITEMS_LIMIT) ncap = EPUB_MAX_ITEMS_LIMIT;
                char (*gid)[64] =
                    heap_caps_realloc(idrefs, (size_t)ncap * 64, MEM_PSRAM);
                if (!gid) {
                    continue;
                }
                idrefs = gid;
                bool *glin = heap_caps_realloc(
                    linear, (size_t)ncap * sizeof(bool), MEM_PSRAM);
                if (!glin) {
                    continue;
                }
                linear = glin;
                idref_cap = ncap;
            }
            bool is_linear = true;
            if (xml_tag_attr(&t, "linear", lin, sizeof(lin)) &&
                strcmp(lin, "no") == 0) {
                is_linear = false;
            }
            snprintf(idrefs[idref_count], 64, "%s", idref);
            linear[idref_count] = is_linear;
            idref_count++;
        }
    }
    if (idref_count == 0) {
        heap_caps_free(idrefs);
        heap_caps_free(linear);
        return ESP_ERR_NOT_FOUND;
    }
    opf->spine = heap_caps_malloc((size_t)idref_count * sizeof(int), MEM_PSRAM);
    if (!opf->spine) {
        heap_caps_free(idrefs);
        heap_caps_free(linear);
        opf_free(opf);
        return ESP_ERR_NO_MEM;
    }
    opf_id_map_t *imap = NULL;
    int imap_n = 0;
    if (opf->item_count > 16 && idref_count > 16) {
        imap = heap_caps_malloc((size_t)opf->item_count * sizeof(opf_id_map_t),
                                MEM_PSRAM);
        if (imap) {
            for (int i = 0; i < opf->item_count; i++) {
                if (opf->items[i].id) {
                    imap[imap_n].id = opf->items[i].id;
                    imap[imap_n].idx = i;
                    imap_n++;
                }
            }
            if (imap_n > 1) {
                qsort(imap, (size_t)imap_n, sizeof(opf_id_map_t), cmp_opf_id);
            }
        }
    }
    for (int i = 0; i < idref_count; i++) {
        if (!linear[i]) {
            continue;
        }
        int idx = imap ? opf_id_map_find(imap, imap_n, idrefs[i])
                       : opf_find_item(opf, idrefs[i]);
        if (idx < 0) {
            ESP_LOGW(TAG, "opf: itemref idref=%s khong co trong manifest",
                     idrefs[i]);
            continue;
        }
        opf->spine[opf->spine_count++] = idx;
    }
    heap_caps_free(imap);
    heap_caps_free(idrefs);
    heap_caps_free(linear);
    ESP_LOGI(TAG, "opf: %d item manifest, %d muc spine, title=\"%s\", "
                  "author=\"%s\", cover_id=\"%s\", ncx_id=\"%s\"",
             opf->item_count, opf->spine_count, opf->title, opf->author,
             opf->cover_id, opf->ncx_id);
    if (opf->spine_count == 0) {
        return ESP_ERR_NOT_FOUND;
    }
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* TOC (NCX / nav): cac cap (src da resolve, nhan) theo thu tu doc     */
/* ------------------------------------------------------------------ */
typedef struct {
    char *src;
    char *label;
} toc_entry_t;

static void toc_free(toc_entry_t *toc, int n) {
    if (!toc) {
        return;
    }
    for (int i = 0; i < n; i++) {
        heap_caps_free(toc[i].src);
        heap_caps_free(toc[i].label);
    }
    heap_caps_free(toc);
}

static bool toc_push(toc_entry_t **toc_ptr, int *cap_ptr, int *n_ptr,
                     const char *src, const char *label) {
    if (*n_ptr >= *cap_ptr) {
        if (*cap_ptr >= EPUB_MAX_TOC_LIMIT) {
            return false;
        }
        int ncap = (*cap_ptr > 0) ? (*cap_ptr * 2) : 256;
        if (ncap > EPUB_MAX_TOC_LIMIT) ncap = EPUB_MAX_TOC_LIMIT;
        toc_entry_t *g = heap_caps_realloc(
            *toc_ptr, (size_t)ncap * sizeof(toc_entry_t), MEM_PSRAM);
        if (!g) {
            return false;
        }
        *toc_ptr = g;
        *cap_ptr = ncap;
    }
    char *s = xstrdup(src);
    char *l = xstrdup(label);
    if (!s || !l) {
        heap_caps_free(s);
        heap_caps_free(l);
        return false;
    }
    (*toc_ptr)[*n_ptr].src = s;
    (*toc_ptr)[*n_ptr].label = l;
    (*n_ptr)++;
    return true;
}

static int toc_parse_ncx(const char *text, size_t len, const char *ncx_dir,
                         toc_entry_t **toc_ptr, int *toc_cap) {
    int n = 0;
    char pending_label[EPUB_CHAPTER_NAME_MAX] = "";
    const char *end = text + len;
    const char *cur = text;
    xml_tag_t t;
    uint32_t tag_cnt = 0;
    while (xml_next_tag(&cur, end, &t)) {
        if ((++tag_cnt & 511u) == 0) {
            vTaskDelay(1);
        }
        if (t.closing) {
            continue;
        }
        if (tag_is(&t, "text")) {
            xml_element_text(t.after, end, "text", pending_label,
                             sizeof(pending_label));
        } else if (tag_is(&t, "content")) {
            char src[LIB_PATH_MAX];
            if (pending_label[0] &&
                xml_tag_attr(&t, "src", src, sizeof(src))) {
                char resolved[LIB_PATH_MAX];
                resolve_href(ncx_dir, src, resolved, sizeof(resolved));
                toc_push(toc_ptr, toc_cap, &n, resolved, pending_label);
            }
            pending_label[0] = '\0';
        }
    }
    return n;
}

static int toc_parse_nav(const char *text, size_t len, const char *nav_dir,
                         toc_entry_t **toc_ptr, int *toc_cap) {
    int n = 0;
    const char *end = text + len;
    const char *cur = text;
    xml_tag_t t;
    uint32_t tag_cnt = 0;
    while (xml_next_tag(&cur, end, &t)) {
        if ((++tag_cnt & 511u) == 0) {
            vTaskDelay(1);
        }
        if (t.closing || !tag_is(&t, "a")) {
            continue;
        }
        char href[LIB_PATH_MAX];
        if (!xml_tag_attr(&t, "href", href, sizeof(href))) {
            continue;
        }
        char label[EPUB_CHAPTER_NAME_MAX];
        xml_element_text(t.after, end, "a", label, sizeof(label));
        if (!label[0]) {
            continue;
        }
        char resolved[LIB_PATH_MAX];
        resolve_href(nav_dir, href, resolved, sizeof(resolved));
        if (!toc_push(toc_ptr, toc_cap, &n, resolved, label) &&
            n >= EPUB_MAX_TOC_LIMIT) {
            break;
        }
    }
    return n;
}

typedef struct {
    const char *src;
    int idx;
} toc_map_t;

static int cmp_toc_map(const void *a, const void *b) {
    const toc_map_t *ta = (const toc_map_t *)a;
    const toc_map_t *tb = (const toc_map_t *)b;
    int c = strcmp(ta->src, tb->src);
    if (c != 0) {
        return c;
    }
    return ta->idx - tb->idx;
}

static int toc_map_find(const toc_map_t *map, int n, const char *href) {
    int lo = 0, hi = n - 1, ans = -1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c = strcmp(map[mid].src, href);
        if (c == 0) {
            ans = mid;
            hi = mid - 1; /* giu muc co chi so goc nho nhat */
        } else if (c < 0) {
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans >= 0 ? map[ans].idx : -1;
}

/* ------------------------------------------------------------------ */
/* Luong van ban cho 1 chuong: sink cho xhtml_stream                   */
/* ------------------------------------------------------------------ */
typedef struct {
    char *buf;
    size_t len;
    size_t cap;
    bool truncated;
    bool oom;
} stream_ctx_t;

static bool stream_ensure(stream_ctx_t *s, size_t need) {
    if (need <= s->cap) {
        return true;
    }
    size_t ncap = s->cap ? s->cap : (16 * 1024);
    while (ncap < need) {
        size_t half = ncap / 2;
        ncap += half > 0 ? half : 1;
    }
    if (ncap > EPUB_CHAPTER_MAX_BYTES + 1) {
        ncap = EPUB_CHAPTER_MAX_BYTES + 1;
    }
    char *grown = heap_caps_realloc(s->buf, ncap, MEM_PSRAM);
    if (!grown && ncap > need) {
        size_t step = need + (64 * 1024);
        if (step > EPUB_CHAPTER_MAX_BYTES + 1 || step < need) {
            step = EPUB_CHAPTER_MAX_BYTES + 1;
        }
        grown = heap_caps_realloc(s->buf, step, MEM_PSRAM);
        if (grown) {
            ncap = step;
        }
    }
    if (!grown && ncap > need) {
        grown = heap_caps_realloc(s->buf, need, MEM_PSRAM);
        if (grown) {
            ncap = need;
        }
    }
    if (!grown) {
        return false;
    }
    s->buf = grown;
    s->cap = ncap;
    return true;
}

static bool stream_append(void *vctx, const char *data, size_t n) {
    stream_ctx_t *s = (stream_ctx_t *)vctx;
    if (s->truncated || s->oom) {
        return false;
    }
    if (n == 0) {
        return true;
    }
    if (s->len + n > EPUB_CHAPTER_MAX_BYTES) {
        size_t room = EPUB_CHAPTER_MAX_BYTES - s->len;
        if (room > 0 && stream_ensure(s, s->len + room + 1)) {
            memcpy(s->buf + s->len, data, room);
            s->len += room;
        }
        s->truncated = true;
        ESP_LOGW(TAG, "epub: chuong cham tran %d byte — cat bot",
                 EPUB_CHAPTER_MAX_BYTES);
        return false;
    }
    if (!stream_ensure(s, s->len + n + 1)) {
        if (s->len > 0) {
            s->truncated = true;
            ESP_LOGW(TAG, "epub: het PSRAM cho chuong — cat tai %u byte",
                     (unsigned)s->len);
        } else {
            s->oom = true;
        }
        return false;
    }
    memcpy(s->buf + s->len, data, n);
    s->len += n;
    return true;
}

static int stream_last_byte(void *vctx) {
    stream_ctx_t *s = (stream_ctx_t *)vctx;
    return s->len ? (uint8_t)s->buf[s->len - 1] : -1;
}

static bool on_xhtml_chunk(void *ctx, const uint8_t *data, size_t len) {
    return xhtml_stream_feed((xhtml_stream_t *)ctx, (const char *)data, len);
}

/* Trich text thuan cua 1 chuong `chap_idx` thanh buffer PSRAM moi (NUL-end,
 * da thay NUL giua than va ghep NFC). `ic` co the tai dung qua nhieu chuong. */
static esp_err_t extract_chapter_plain_text(FILE *f, chap_inflate_ctx_t *ic,
                                            int chap_idx, char **out_buf,
                                            size_t *out_len) {
    *out_buf = NULL;
    *out_len = 0;
    if (chap_idx < 0 || chap_idx >= s_chapter_count) {
        return ESP_ERR_INVALID_ARG;
    }
    int zi = s_chapters[chap_idx].zip_idx;
    if (zi < 0) {
        char *empty = heap_caps_malloc(1, MEM_PSRAM);
        if (!empty) return ESP_ERR_NO_MEM;
        empty[0] = '\0';
        *out_buf = empty;
        *out_len = 0;
        return ESP_OK;
    }
    const zip_entry_t *e = &s_za.entries[zi];
    stream_ctx_t stream = {0};
    size_t est = (size_t)((uint64_t)e->uncomp_size * 3u / 4u) + 256;
    if (est < 4096) est = 4096;
    if (est > EPUB_CHAPTER_MAX_BYTES + 1) est = EPUB_CHAPTER_MAX_BYTES + 1;
    while (est >= 4096) {
        stream.buf = heap_caps_malloc(est, MEM_PSRAM);
        if (stream.buf) {
            stream.cap = est;
            break;
        }
        est /= 2;
    }
    if (!stream.buf) {
        return ESP_ERR_NO_MEM;
    }

    xhtml_sink_t sink = {.ctx = &stream,
                         .append = stream_append,
                         .last_byte = stream_last_byte};
    xhtml_stream_t *xs = heap_caps_malloc(sizeof(xhtml_stream_t), MEM_PSRAM);
    if (!xs) {
        heap_caps_free(stream.buf);
        return ESP_ERR_NO_MEM;
    }
    xhtml_stream_init(xs, &sink);
    esp_err_t zerr = zip_stream_entry(f, zi, ic, on_xhtml_chunk, xs);
    if (zerr == ESP_OK) {
        xhtml_stream_finish(xs);
    }
    heap_caps_free(xs);

    if (zerr != ESP_OK && stream.len == 0) {
        heap_caps_free(stream.buf);
        return zerr;
    }
    if (stream.oom) {
        heap_caps_free(stream.buf);
        return ESP_ERR_NO_MEM;
    }
    for (size_t i = 0; i < stream.len;) {
        char *hit = memchr(stream.buf + i, '\0', stream.len - i);
        if (!hit) break;
        *hit = ' ';
        i = (size_t)(hit - stream.buf) + 1;
    }
    stream.buf[stream.len] = '\0';
    text_utf8_compose_nfc_in_place(stream.buf);
    stream.len = strlen(stream.buf);
    if (stream.cap > stream.len + 65536) {
        char *trimmed = heap_caps_realloc(stream.buf, stream.len + 1, MEM_PSRAM);
        if (trimmed) {
            stream.buf = trimmed;
            stream.cap = stream.len + 1;
        }
    }
    *out_buf = stream.buf;
    *out_len = stream.len;
    return ESP_OK;
}

static bool is_blank_text(const char *s, size_t len) {
    for (size_t i = 0; i < len; i++) {
        char c = s[i];
        if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
            return false;
        }
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Dong/mo file ZIP (dong giua cac lan nap chuong de an toan SDMMC)    */
/* ------------------------------------------------------------------ */
static void close_archive_file(void) {
    if (s_za.file) {
        fclose(s_za.file);
        s_za.file = NULL;
    }
}

static bool open_archive_file(void) {
    if (s_za.file) {
        return true;
    }
    s_za.file = fopen(s_path, "rb");
    if (!s_za.file) {
        return false;
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Dong/mo sach                                                        */
/* ------------------------------------------------------------------ */
void epub_close(void) {
    zip_free_table();
    close_archive_file();
    heap_caps_free(s_chapters);
    s_chapters = NULL;
    s_chapter_count = 0;
    s_cur_chap = -1;
    s_total_xhtml_bytes = 0;
    heap_caps_free(s_cover_data);
    s_cover_data = NULL;
    s_cover_len = 0;
    s_cover_fmt = COVER_FMT_NONE;
    heap_caps_free(s_cover_gray);
    s_cover_gray = NULL;
    s_cover_w = s_cover_h = 0;
    s_cover_decode_tried = false;
    s_cover_fail[0] = '\0';
    s_author[0] = '\0';
    s_open = false;
}

bool epub_is_open(void) {
    return s_open;
}

const char *epub_author(void) {
    return s_open ? s_author : "";
}

static int sniff_image_fmt(const uint8_t *d, size_t n) {
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) {
        return COVER_FMT_JPEG;
    }
    if (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' &&
        d[3] == 'G') {
        return COVER_FMT_PNG;
    }
    return COVER_FMT_OTHER;
}

static bool extract_opf_path(const uint8_t *xml, size_t xml_len,
                             char *opf_path, size_t cap) {
    opf_path[0] = '\0';
    const char *cur = (const char *)xml;
    const char *end = (const char *)xml + xml_len;
    xml_tag_t t;
    while (xml_next_tag(&cur, end, &t)) {
        if (!t.closing && tag_is(&t, "rootfile") &&
            xml_tag_attr(&t, "full-path", opf_path, cap)) {
            return opf_path[0] != '\0';
        }
    }
    return false;
}

static int opf_find_cover_item(const opf_t *opf) {
    int cover_idx = -1;
    if (opf->cover_id[0]) {
        cover_idx = opf_find_item(opf, opf->cover_id);
    }
    if (cover_idx < 0) {
        for (int i = 0; i < opf->item_count; i++) {
            if (opf->items[i].props &&
                strstr(opf->items[i].props, "cover-image")) {
                cover_idx = i;
                break;
            }
        }
    }
    if (cover_idx < 0) {
        for (int i = 0; i < opf->item_count; i++) {
            const opf_item_t *it = &opf->items[i];
            if (it->mtype && strncmp(it->mtype, "image/", 6) == 0 &&
                ((it->id && (strcasestr(it->id, "cover") ||
                             strcasestr(it->id, "bia"))) ||
                 (it->href && (strcasestr(it->href, "cover") ||
                               strcasestr(it->href, "bia"))))) {
                cover_idx = i;
                break;
            }
        }
    }
    return cover_idx;
}

static bool str_ends_ci(const char *s, const char *suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    return sl >= fl && strcasecmp(s + sl - fl, suf) == 0;
}

/* Tim va trich anh bia tu OPF, du phong quet ten entry cover/bia (y tu LeafHome). */
static esp_err_t zip_extract_cover_ctx(zip_archive_t *za, const opf_t *opf,
                                       uint8_t **data_out, size_t *len_out,
                                       int *fmt_out, const char **href_out) {
    *data_out = NULL;
    *len_out = 0;
    *fmt_out = COVER_FMT_NONE;
    if (href_out) *href_out = NULL;

    int zi = -1;
    int cover_idx = opf_find_cover_item(opf);
    if (cover_idx >= 0) {
        zi = zip_find_ctx(za, opf->items[cover_idx].href);
    }
    if (zi < 0) {
        for (int i = 0; i < za->count; i++) {
            const char *nm = za->entries[i].name;
            if (!nm) continue;
            if ((strcasestr(nm, "cover") || strcasestr(nm, "bia")) &&
                (str_ends_ci(nm, ".jpg") || str_ends_ci(nm, ".jpeg") ||
                 str_ends_ci(nm, ".png"))) {
                zi = i;
                break;
            }
        }
    }
    if (zi < 0) {
        return ESP_ERR_NOT_FOUND;
    }
    if (href_out) *href_out = za->entries[zi].name;
    if (za->entries[zi].uncomp_size > EPUB_COVER_MAX_BYTES) {
        return ESP_ERR_INVALID_SIZE;
    }
    esp_err_t err = zip_extract_ctx(za, zi, data_out, len_out);
    if (err == ESP_OK) {
        *fmt_out = sniff_image_fmt(*data_out, *len_out);
    }
    return err;
}

static void make_book_pos(int chap_idx, reader_book_pos_t *out) {
    out->chapter_idx = chap_idx;
    out->chapter_count = s_chapter_count;
    out->chap_cum_bytes = s_chapters[chap_idx].cum_bytes;
    out->chap_bytes = s_chapters[chap_idx].uncomp_size;
    out->book_total_bytes = s_total_xhtml_bytes;
}

static esp_err_t open_chapter_buf(int chap_idx, char *buf, size_t len,
                                  uint32_t local_off, bool to_last_page,
                                  bool preserve_turns, int64_t t_extract_ms) {
    if (!buf || len == 0) {
        heap_caps_free(buf);
        buf = heap_caps_malloc(2, MEM_PSRAM);
        if (!buf) {
            return ESP_ERR_NO_MEM;
        }
        buf[0] = ' ';
        buf[1] = '\0';
        len = 1;
        local_off = 0;
    }
    reader_book_pos_t bpos;
    make_book_pos(chap_idx, &bpos);
    const char *title_arg = s_title[0] ? s_title : NULL;
    int font_idx = reader_is_open() ? reader_font_index() : s_init_font_idx;
    int64_t t_pag0 = esp_timer_get_time();
    esp_err_t err = reader_open_chapter(s_path, title_arg, buf, len, local_off,
                                        font_idx, to_last_page, preserve_turns,
                                        &bpos);
    if (err != ESP_OK) {
        return err;
    }
    int64_t pag_ms = (esp_timer_get_time() - t_pag0) / 1000;
    reader_set_book_features(s_chapter_count > 0, s_cover_data != NULL);
    s_cur_chap = chap_idx;
    ESP_LOGI(TAG, "NAP CHUONG %d/%d \"%s\": giai_nen=%lld ms phan_trang=%lld "
                  "ms tong=%lld ms (%u byte, %d trang)",
             chap_idx + 1, s_chapter_count, s_chapters[chap_idx].name,
             (long long)t_extract_ms, (long long)pag_ms,
             (long long)(t_extract_ms + pag_ms), (unsigned)len,
             reader_total_pages());
    return ESP_OK;
}

static esp_err_t load_chapter_into_reader(int chap_idx, uint32_t local_off,
                                          bool to_last_page,
                                          bool preserve_turns, int skip_dir) {
    if (chap_idx < 0 || chap_idx >= s_chapter_count) {
        return ESP_ERR_INVALID_ARG;
    }
    int64_t t0 = esp_timer_get_time();
    bool opened_here = (s_za.file == NULL);
    if (opened_here && !open_archive_file()) {
        ESP_LOGE(TAG, "epub: khong mo lai duoc file %s", s_path);
        return ESP_FAIL;
    }
    chap_inflate_ctx_t ic = {0};
    char *buf = NULL;
    size_t len = 0;
    int chosen = chap_idx;
    int visited = 0;
    esp_err_t err = ESP_ERR_NOT_FOUND;

    int c = chap_idx;
    while (c >= 0 && c < s_chapter_count) {
        char *cbuf = NULL;
        size_t clen = 0;
        err = extract_chapter_plain_text(s_za.file, &ic, c, &cbuf, &clen);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "epub: trich chuong %d/%d loi %s", c + 1,
                     s_chapter_count, esp_err_to_name(err));
            break;
        }
        if (skip_dir != 0 && is_blank_text(cbuf, clen)) {
            heap_caps_free(cbuf);
            c += skip_dir;
            visited++;
            if ((visited & 15) == 0) {
                vTaskDelay(1);
            }
            continue;
        }
        buf = cbuf;
        len = clen;
        chosen = c;
        err = ESP_OK;
        break;
    }

    chap_inflate_free(&ic);
    if (opened_here) {
        close_archive_file();
    }
    if (err != ESP_OK) {
        return err;
    }
    int64_t t_ext_ms = (esp_timer_get_time() - t0) / 1000;
    return open_chapter_buf(chosen, buf, len, local_off, to_last_page,
                            preserve_turns, t_ext_ms);
}

/* Chuyen doi 1 lan vi tri doc (va bookmark) tu offset toan sach kieu cu
 * sang (chuong, offset trong chuong). Neu tim thay chuong chua
 * start_offset, giu lai buffer cua chuong do qua out_chap / out_buf. */
static esp_err_t migrate_legacy_offsets(
    const char *path, bool need_pos, uint32_t legacy_pos_off, bool need_bm,
    uint32_t legacy_bm_off, int *out_chap, uint32_t *out_local_off,
    char **out_buf, size_t *out_len) {
    chap_inflate_ctx_t ic = {0};
    uint64_t cum_len = 0;
    int prev_last = -1;
    bool pos_done = !need_pos || (legacy_pos_off == 0);
    bool bm_done = !need_bm || (legacy_bm_off == 0);
    int pos_chap = 0;
    uint32_t pos_local = 0;
    int bm_chap = 0;
    uint32_t bm_local = 0;
    char *last_buf = NULL;
    size_t last_len = 0;
    int last_chap = 0;

    if (need_bm && legacy_bm_off == 0) {
        store_save_bookmark(path, 0, 0);
    }

    for (int c = 0; c < s_chapter_count && (!pos_done || !bm_done); c++) {
        if (cum_len > 0 && prev_last != '\n') {
            cum_len += 1;
        }
        uint64_t chap_start = cum_len;
        if (!bm_done && legacy_bm_off < chap_start) {
            bm_chap = c;
            bm_local = 0;
            bm_done = true;
        }
        if (!pos_done && legacy_pos_off < chap_start) {
            pos_chap = c;
            pos_local = 0;
            pos_done = true;
        }

        char *cbuf = NULL;
        size_t clen = 0;
        esp_err_t err =
            extract_chapter_plain_text(s_za.file, &ic, c, &cbuf, &clen);
        if (err != ESP_OK) {
            heap_caps_free(last_buf);
            chap_inflate_free(&ic);
            return err;
        }
        if (clen > 0) {
            prev_last = (uint8_t)cbuf[clen - 1];
        }
        cum_len += clen;

        if (!bm_done && legacy_bm_off < cum_len) {
            bm_chap = c;
            bm_local = (uint32_t)(legacy_bm_off - chap_start);
            bm_done = true;
        }
        if (!pos_done && legacy_pos_off < cum_len) {
            pos_chap = c;
            pos_local = (uint32_t)(legacy_pos_off - chap_start);
            pos_done = true;
            *out_buf = cbuf;
            *out_len = clen;
            cbuf = NULL;
            heap_caps_free(last_buf);
            last_buf = NULL;
        }
        if (cbuf) {
            heap_caps_free(last_buf);
            last_buf = cbuf;
            last_len = clen;
            last_chap = c;
        }
        if ((c & 3) == 3) {
            vTaskDelay(1);
        }
    }

    chap_inflate_free(&ic);
    if (need_bm) {
        if (!bm_done) {
            bm_chap = last_chap;
            bm_local = last_len > 0 ? (uint32_t)(last_len - 1) : 0;
        }
        if (legacy_bm_off > 0) {
            store_save_bookmark(path, bm_chap, bm_local);
            ESP_LOGI(TAG, "chuyen doi bookmark cu off=%lu -> ch=%d off=%lu",
                     (unsigned long)legacy_bm_off, bm_chap,
                     (unsigned long)bm_local);
        }
    }
    if (need_pos && !pos_done) {
        pos_chap = last_chap;
        pos_local = last_len > 0 ? (uint32_t)(last_len - 1) : 0;
        *out_buf = last_buf;
        *out_len = last_len;
        last_buf = NULL;
    }
    heap_caps_free(last_buf);
    if (need_pos) {
        *out_chap = pos_chap;
        *out_local_off = pos_local;
        ESP_LOGI(TAG, "chuyen doi vi tri cu off=%lu -> ch=%d off=%lu",
                 (unsigned long)legacy_pos_off, pos_chap,
                 (unsigned long)pos_local);
    }
    return ESP_OK;
}

esp_err_t epub_open(const char *path, int start_chap, uint32_t start_offset,
                    int font_idx) {
    int64_t t0 = esp_timer_get_time();
    epub_close();
    /* Giai phong NGAY sach truoc de nhuong PSRAM cho sach moi. */
    reader_close();
    if (!path) {
        return ESP_ERR_INVALID_ARG;
    }
    snprintf(s_path, sizeof(s_path), "%s", path);
    s_init_font_idx = font_idx;
    if (!open_archive_file()) {
        ESP_LOGE(TAG, "mo epub: khong mo duoc file %s", path);
        return ESP_FAIL;
    }
    esp_err_t err = zip_open_table(s_za.file);
    if (err != ESP_OK) {
        epub_close();
        return err;
    }
    int64_t t_cd = esp_timer_get_time();

    /* --- container.xml -> OPF --- */
    uint8_t *xml = NULL;
    size_t xml_len = 0;
    err = zip_extract_by_name("META-INF/container.xml", &xml, &xml_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epub: thieu META-INF/container.xml (%s)",
                 esp_err_to_name(err));
        epub_close();
        return err;
    }
    char opf_path[LIB_PATH_MAX] = "";
    bool got_opf = extract_opf_path(xml, xml_len, opf_path, sizeof(opf_path));
    heap_caps_free(xml);
    xml = NULL;
    if (!got_opf) {
        ESP_LOGE(TAG, "epub: container.xml khong co rootfile full-path");
        epub_close();
        return ESP_ERR_NOT_FOUND;
    }
    char opf_dir[LIB_PATH_MAX];
    dir_of(opf_path, opf_dir, sizeof(opf_dir));
    err = zip_extract_by_name(opf_path, &xml, &xml_len);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epub: khong doc duoc OPF %s (%s)", opf_path,
                 esp_err_to_name(err));
        epub_close();
        return err;
    }
    opf_t opf;
    err = opf_parse((const char *)xml, xml_len, opf_dir, &opf);
    heap_caps_free(xml);
    xml = NULL;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epub: parse OPF %s loi %s (spine rong?)", opf_path,
                 esp_err_to_name(err));
        opf_free(&opf);
        epub_close();
        return err;
    }
    snprintf(s_title, sizeof(s_title), "%s", opf.title);
    text_utf8_compose_nfc_in_place(s_title);
    snprintf(s_author, sizeof(s_author), "%s", opf.author);
    text_utf8_compose_nfc_in_place(s_author);

    /* --- TOC: NCX truoc, nav.xhtml sau --- */
    int toc_cap = 256;
    toc_entry_t *toc = heap_caps_calloc((size_t)toc_cap, sizeof(toc_entry_t),
                                        MEM_PSRAM);
    int toc_n = 0;
    if (toc) {
        int ncx_idx = -1;
        for (int i = 0; i < opf.item_count; i++) {
            if (opf.items[i].mtype &&
                strcmp(opf.items[i].mtype,
                       "application/x-dtbncx+xml") == 0) {
                ncx_idx = i;
                break;
            }
        }
        if (ncx_idx < 0 && opf.ncx_id[0]) {
            ncx_idx = opf_find_item(&opf, opf.ncx_id);
        }
        if (ncx_idx >= 0) {
            uint8_t *ncx = NULL;
            size_t ncx_len = 0;
            if (zip_extract_by_name(opf.items[ncx_idx].href, &ncx,
                                    &ncx_len) == ESP_OK) {
                char ncx_dir[LIB_PATH_MAX];
                dir_of(opf.items[ncx_idx].href, ncx_dir,
                       sizeof(ncx_dir));
                toc_n = toc_parse_ncx((const char *)ncx, ncx_len,
                                      ncx_dir, &toc, &toc_cap);
                heap_caps_free(ncx);
                ESP_LOGI(TAG, "epub: NCX %s -> %d muc toc",
                         opf.items[ncx_idx].href, toc_n);
            }
        }
        if (toc_n == 0) {
            for (int i = 0; i < opf.item_count; i++) {
                if (opf.items[i].props &&
                    strstr(opf.items[i].props, "nav")) {
                    uint8_t *nav = NULL;
                    size_t nav_len = 0;
                    if (zip_extract_by_name(opf.items[i].href, &nav,
                                            &nav_len) == ESP_OK) {
                        char nav_dir[LIB_PATH_MAX];
                        dir_of(opf.items[i].href, nav_dir,
                               sizeof(nav_dir));
                        toc_n = toc_parse_nav((const char *)nav, nav_len,
                                              nav_dir, &toc, &toc_cap);
                        heap_caps_free(nav);
                        ESP_LOGI(TAG, "epub: nav %s -> %d muc toc",
                                 opf.items[i].href, toc_n);
                    }
                    break;
                }
            }
        }
    }
    int64_t t_meta = esp_timer_get_time();

    /* --- Lap bang chuong (khong giai nen toan bo sach) --- */
    int doc_count = 0;
    for (int i = 0; i < opf.spine_count; i++) {
        const opf_item_t *it = &opf.items[opf.spine[i]];
        bool is_doc = it->mtype &&
                      (strcmp(it->mtype, "application/xhtml+xml") == 0 ||
                       strcmp(it->mtype, "text/html") == 0);
        bool is_nav = it->props && strstr(it->props, "nav") != NULL;
        if (is_doc && !is_nav) {
            doc_count++;
        }
    }
    if (doc_count == 0) {
        ESP_LOGE(TAG, "epub: spine khong co muc XHTML nao doc duoc");
        toc_free(toc, toc_n);
        opf_free(&opf);
        epub_close();
        return ESP_ERR_NOT_FOUND;
    }
    s_chapters = heap_caps_calloc((size_t)doc_count,
                                  sizeof(epub_chapter_rec_t), MEM_PSRAM);
    if (!s_chapters) {
        toc_free(toc, toc_n);
        opf_free(&opf);
        epub_close();
        return ESP_ERR_NO_MEM;
    }
    toc_map_t *tmap = NULL;
    int tmap_n = 0;
    if (toc && toc_n > 0) {
        tmap = heap_caps_malloc((size_t)toc_n * sizeof(toc_map_t), MEM_PSRAM);
        if (tmap) {
            for (int k = 0; k < toc_n; k++) {
                if (toc[k].src) {
                    tmap[tmap_n].src = toc[k].src;
                    tmap[tmap_n].idx = k;
                    tmap_n++;
                }
            }
            if (tmap_n > 1) {
                qsort(tmap, (size_t)tmap_n, sizeof(toc_map_t), cmp_toc_map);
            }
        }
    }

    int chap = 0;
    uint64_t cum_bytes = 0;
    for (int i = 0; i < opf.spine_count; i++) {
        const opf_item_t *it = &opf.items[opf.spine[i]];
        bool is_doc = it->mtype &&
                      (strcmp(it->mtype, "application/xhtml+xml") == 0 ||
                       strcmp(it->mtype, "text/html") == 0);
        bool is_nav = it->props && strstr(it->props, "nav") != NULL;
        if (!is_doc || is_nav) {
            continue;
        }
        epub_chapter_rec_t *rec = &s_chapters[chap];
        int zi = zip_find(it->href);
        rec->zip_idx = zi;
        rec->uncomp_size = zi >= 0 ? s_za.entries[zi].uncomp_size : 0;
        rec->cum_bytes = cum_bytes;
        cum_bytes += rec->uncomp_size;
        rec->name[0] = '\0';
        if (tmap) {
            int mk = toc_map_find(tmap, tmap_n, it->href);
            if (mk >= 0) {
                snprintf(rec->name, sizeof(rec->name), "%s", toc[mk].label);
                text_utf8_compose_nfc_in_place(rec->name);
            }
        } else {
            for (int k = 0; k < toc_n; k++) {
                if (toc[k].src && strcmp(toc[k].src, it->href) == 0) {
                    snprintf(rec->name, sizeof(rec->name), "%s", toc[k].label);
                    text_utf8_compose_nfc_in_place(rec->name);
                    break;
                }
            }
        }
        if (!rec->name[0]) {
            snprintf(rec->name, sizeof(rec->name), "Phần %d", chap + 1);
        }
        chap++;
    }
    s_chapter_count = chap;
    s_total_xhtml_bytes = cum_bytes;
    heap_caps_free(tmap);
    toc_free(toc, toc_n);

    /* --- Anh bia: trich byte tho, giai ma luoi khi xem --- */
    const char *cov_href = NULL;
    esp_err_t cerr = zip_extract_cover_ctx(&s_za, &opf, &s_cover_data,
                                           &s_cover_len, &s_cover_fmt,
                                           &cov_href);
    if (cerr == ESP_OK) {
        ESP_LOGI(TAG, "epub: anh bia %s — %u byte, dinh dang %s",
                 cov_href ? cov_href : "?", (unsigned)s_cover_len,
                 s_cover_fmt == COVER_FMT_JPEG    ? "JPEG"
                 : s_cover_fmt == COVER_FMT_PNG   ? "PNG"
                 : s_cover_fmt == COVER_FMT_OTHER ? "khac (chua ho tro)"
                                                  : "khong ro");
    } else if (cerr == ESP_ERR_INVALID_SIZE) {
        ESP_LOGW(TAG, "epub: anh bia %s qua lon — bo bia",
                 cov_href ? cov_href : "?");
    } else if (cerr == ESP_ERR_NOT_FOUND) {
        ESP_LOGI(TAG, "epub: sach khong khai bao anh bia");
    } else {
        ESP_LOGW(TAG, "epub: khong trich duoc anh bia %s (%s)",
                 cov_href ? cov_href : "?", esp_err_to_name(cerr));
    }
    opf_free(&opf);
    int64_t t_cover = esp_timer_get_time();

    /* --- Chuyen doi 1 lan neu vi tri/bookmark la offset toan sach cu --- */
    int target_chap = start_chap;
    uint32_t target_local = start_offset;
    char *pre_buf = NULL;
    size_t pre_len = 0;

    int bm_chap = -1;
    uint32_t bm_off = 0;
    bool need_bm_mig =
        store_load_bookmark(path, &bm_chap, &bm_off) && bm_chap < 0;
    bool need_pos_mig = (start_chap < 0);
    if (need_pos_mig && start_offset == 0) {
        target_chap = 0;
        target_local = 0;
        need_pos_mig = false;
    }
    if (need_pos_mig || need_bm_mig) {
        err = migrate_legacy_offsets(path, need_pos_mig, start_offset,
                                     need_bm_mig, bm_off, &target_chap,
                                     &target_local, &pre_buf, &pre_len);
        if (err != ESP_OK && need_pos_mig) {
            heap_caps_free(pre_buf);
            epub_close();
            return err;
        }
    }
    if (target_chap < 0) target_chap = 0;
    if (target_chap >= s_chapter_count) {
        target_chap = s_chapter_count - 1;
        target_local = 0;
    }

    int64_t t_chap0 = esp_timer_get_time();
    if (pre_buf) {
        close_archive_file();
        err = open_chapter_buf(target_chap, pre_buf, pre_len, target_local,
                               false, false,
                               (esp_timer_get_time() - t_chap0) / 1000);
    } else {
        int skip_dir = (start_chap <= 0 && start_offset == 0) ? 1 : 0;
        err = load_chapter_into_reader(target_chap, target_local, false, false,
                                       skip_dir);
        if (err == ESP_ERR_NOT_FOUND && skip_dir != 0) {
            /* Tat ca chuong deu trong — mo chuong 0 voi 1 dau cach. */
            err = open_chapter_buf(0, NULL, 0, 0, false, false, 0);
        }
        close_archive_file();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "epub: nap chuong %d loi %s", target_chap + 1,
                 esp_err_to_name(err));
        epub_close();
        return err;
    }

    s_open = true;
    int64_t t_end = esp_timer_get_time();
    ESP_LOGI(TAG, "MO EPUB timing: cd=%lld ms meta=%lld ms cover=%lld ms "
                  "chap=%lld ms tong=%lld ms",
             (long long)((t_cd - t0) / 1000),
             (long long)((t_meta - t_cd) / 1000),
             (long long)((t_cover - t_meta) / 1000),
             (long long)((t_end - t_chap0) / 1000),
             (long long)((t_end - t0) / 1000));
    ESP_LOGI(TAG, "MO EPUB: \"%s\" (%s) — %d chuong, mo ch=%d, bia: %s, "
                  "mo xong trong %lld ms",
             s_title[0] ? s_title : "(khong tieu de)", path,
             s_chapter_count, s_cur_chap + 1,
             s_cover_data ? "co" : "khong",
             (long long)((t_end - t0) / 1000));
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Chuong: truy van + nhay + lat qua bien chuong                       */
/* ------------------------------------------------------------------ */
int epub_chapter_count(void) {
    return s_open ? s_chapter_count : 0;
}

const char *epub_chapter_name(int idx) {
    if (!s_open || idx < 0 || idx >= s_chapter_count) {
        return "";
    }
    return s_chapters[idx].name;
}

uint32_t epub_chapter_offset(int idx) {
    if (!s_open || idx < 0 || idx >= s_chapter_count) {
        return 0;
    }
    return (uint32_t)s_chapters[idx].cum_bytes;
}

int epub_current_chapter(void) {
    return s_open ? s_cur_chap : -1;
}

bool epub_goto_chapter_offset(int idx, uint32_t local_off) {
    if (!s_open || idx < 0 || idx >= s_chapter_count) {
        return false;
    }
    if (idx == s_cur_chap) {
        bool moved = reader_goto_offset(local_off);
        if (!moved) {
            reader_mark_jump_full();
        }
        return true;
    }
    ESP_LOGI(TAG, "nhay chuong %d/%d \"%s\" @ local_off=%lu", idx + 1,
             s_chapter_count, s_chapters[idx].name,
             (unsigned long)local_off);
    if (load_chapter_into_reader(idx, local_off, false, false, 0) != ESP_OK) {
        return false;
    }
    reader_mark_jump_full();
    return true;
}

bool epub_goto_chapter(int idx) {
    return epub_goto_chapter_offset(idx, 0);
}

bool epub_turn_page_across(int dir) {
    if (!s_open || s_chapter_count == 0 || dir == 0) {
        return false;
    }
    int step = dir > 0 ? 1 : -1;
    int target = s_cur_chap + step;
    if (target < 0 || target >= s_chapter_count) {
        return false;
    }
    int prev = s_cur_chap;
    int64_t t0 = esp_timer_get_time();
    if (load_chapter_into_reader(target, 0, step < 0, true, step) != ESP_OK) {
        return false;
    }
    ESP_LOGI(TAG, "LAT TRANG SANG CHUONG MOI: ch %d -> %d/%d (%lld ms)",
             prev + 1, s_cur_chap + 1, s_chapter_count,
             (long long)((esp_timer_get_time() - t0) / 1000));
    return true;
}

int epub_chapter_step(int dir) {
    if (!s_open || s_chapter_count == 0 || dir == 0) {
        return -1;
    }
    int step = dir > 0 ? 1 : -1;
    int target = s_cur_chap + step;
    if (target < 0 || target >= s_chapter_count) {
        ESP_LOGI(TAG, "nhay chuong: da o chuong %s (%d/%d)", step < 0
                     ? "dau"
                     : "cuoi",
                 s_cur_chap + 1, s_chapter_count);
        return -1;
    }
    if (load_chapter_into_reader(target, 0, false, false, step) != ESP_OK) {
        return -1;
    }
    reader_mark_jump_full();
    return s_cur_chap;
}

/* ------------------------------------------------------------------ */
/* Bia sach: giai ma (img_gray) + ve                                   */
/* ------------------------------------------------------------------ */
bool epub_has_cover(void) {
    return s_open && s_cover_data != NULL;
}

#define COVER_GRAY_MAX_W FB_W
#define COVER_GRAY_MAX_H FB_H

static esp_err_t cover_decode_jpeg(void) {
    return img_decode_jpeg_gray(s_cover_data, s_cover_len, COVER_GRAY_MAX_W,
                                COVER_GRAY_MAX_H, true, &s_cover_gray,
                                &s_cover_w, &s_cover_h);
}

static esp_err_t cover_decode_png(void) {
    return img_decode_png_gray(s_cover_data, s_cover_len, &s_cover_gray,
                               &s_cover_w, &s_cover_h);
}

static esp_err_t cover_decode(void) {
    if (s_cover_decode_tried) {
        return s_cover_gray ? ESP_OK : ESP_FAIL;
    }
    s_cover_decode_tried = true;
    esp_err_t err;
    if (s_cover_fmt == COVER_FMT_JPEG) {
        err = cover_decode_jpeg();
    } else if (s_cover_fmt == COVER_FMT_PNG) {
        err = cover_decode_png();
    } else {
        err = ESP_ERR_NOT_SUPPORTED;
        snprintf(s_cover_fail, sizeof(s_cover_fail),
                 "Định dạng ảnh bìa chưa hỗ trợ (chỉ JPEG/PNG).");
    }
    if (err != ESP_OK && !s_cover_fail[0]) {
        snprintf(s_cover_fail, sizeof(s_cover_fail),
                 "Không giải mã được ảnh bìa (%s).",
                 esp_err_to_name(err));
    }
    return err;
}

bool epub_draw_cover_thumb(fb_t *fb, ui_rect_t box) {
    if (!s_open || !s_cover_data || cover_decode() != ESP_OK ||
        !s_cover_gray || s_cover_w == 0 || s_cover_h == 0) {
        return false;
    }
    uint32_t sx0, sy0, sw, sh;
    img_crop_fill_region(s_cover_w, s_cover_h, box.w, box.h, &sx0, &sy0, &sw,
                         &sh);
    img_render_gray_fs4(s_cover_gray, s_cover_w, s_cover_h, sx0, sy0, sw, sh,
                        box.w, box.h, fb, box.x, box.y, NULL);
    fb_draw_rect(fb, box.x, box.y, box.w, box.h, 2, FB_GRAY_BLACK);
    return true;
}

static esp_err_t probe_opf_from_file(const char *path, FILE **f_out,
                                     zip_archive_t *za_out, opf_t *opf_out,
                                     char *title_out, size_t title_cap) {
    *f_out = NULL;
    memset(za_out, 0, sizeof(*za_out));
    memset(opf_out, 0, sizeof(*opf_out));

    FILE *f = fopen(path, "rb");
    if (!f) {
        return ESP_FAIL;
    }
    zip_archive_t za = {0};
    esp_err_t err = zip_open_table_ctx(&za, f);
    if (err != ESP_OK) {
        zip_free_table_ctx(&za);
        fclose(f);
        return err;
    }

    uint8_t *xml = NULL;
    size_t xml_len = 0;
    err = zip_extract_by_name_ctx(&za, "META-INF/container.xml", &xml,
                                  &xml_len);
    if (err != ESP_OK) {
        zip_free_table_ctx(&za);
        fclose(f);
        return err;
    }
    char opf_path[LIB_PATH_MAX] = "";
    bool got_opf = extract_opf_path(xml, xml_len, opf_path, sizeof(opf_path));
    heap_caps_free(xml);
    xml = NULL;
    if (!got_opf) {
        zip_free_table_ctx(&za);
        fclose(f);
        return ESP_ERR_NOT_FOUND;
    }

    char opf_dir[LIB_PATH_MAX];
    dir_of(opf_path, opf_dir, sizeof(opf_dir));
    err = zip_extract_by_name_ctx(&za, opf_path, &xml, &xml_len);
    if (err != ESP_OK) {
        zip_free_table_ctx(&za);
        fclose(f);
        return err;
    }
    opf_t opf;
    err = opf_parse((const char *)xml, xml_len, opf_dir, &opf);
    heap_caps_free(xml);
    xml = NULL;
    if (err != ESP_OK) {
        opf_free(&opf);
        zip_free_table_ctx(&za);
        fclose(f);
        return err;
    }
    if (title_out && title_cap > 0 && opf.title[0]) {
        snprintf(title_out, title_cap, "%.*s", (int)(title_cap - 1), opf.title);
        text_utf8_compose_nfc_in_place(title_out);
    }
    *f_out = f;
    *za_out = za;
    *opf_out = opf;
    return ESP_OK;
}

esp_err_t epub_probe_title(const char *path, char *title_out, size_t title_cap) {
    if (title_out && title_cap > 0) title_out[0] = '\0';
    if (!path || !title_out || title_cap == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    FILE *f = NULL;
    zip_archive_t za = {0};
    opf_t opf = {0};
    esp_err_t err = probe_opf_from_file(path, &f, &za, &opf, title_out,
                                        title_cap);
    if (err == ESP_OK) {
        opf_free(&opf);
        zip_free_table_ctx(&za);
        fclose(f);
    }
    return err;
}

esp_err_t epub_probe_cover_thumb(const char *path, int dst_w, int dst_h,
                                 uint8_t *out_4bpp, char *title_out,
                                 size_t title_cap, bool *has_cover_out) {
    if (has_cover_out) *has_cover_out = false;
    if (title_out && title_cap > 0) title_out[0] = '\0';
    if (!path || dst_w <= 0 || dst_h <= 0 || !out_4bpp || !has_cover_out) {
        return ESP_ERR_INVALID_ARG;
    }

    FILE *f = NULL;
    zip_archive_t za = {0};
    opf_t opf = {0};
    esp_err_t err = probe_opf_from_file(path, &f, &za, &opf, title_out,
                                        title_cap);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t *cov_data = NULL;
    size_t cov_len = 0;
    int cov_fmt = COVER_FMT_NONE;
    (void)zip_extract_cover_ctx(&za, &opf, &cov_data, &cov_len, &cov_fmt,
                                NULL);
    opf_free(&opf);
    zip_free_table_ctx(&za);
    fclose(f);

    if (!cov_data) {
        return ESP_OK; /* EPUB hop le nhung khong co anh bia */
    }
    uint8_t *gray = NULL;
    uint32_t gw = 0, gh = 0;
    esp_err_t derr = ESP_ERR_NOT_SUPPORTED;
    if (cov_fmt == COVER_FMT_JPEG) {
        derr = img_decode_jpeg_gray(cov_data, cov_len, (uint32_t)dst_w,
                                    (uint32_t)dst_h, true, &gray, &gw, &gh);
    } else if (cov_fmt == COVER_FMT_PNG) {
        derr = img_decode_png_gray(cov_data, cov_len, &gray, &gw, &gh);
    }
    heap_caps_free(cov_data);

    if (derr == ESP_ERR_NO_MEM) {
        return ESP_ERR_NO_MEM;
    }
    if (derr == ESP_OK && gray && gw > 0 && gh > 0) {
        uint32_t sx0, sy0, sw, sh;
        img_crop_fill_region(gw, gh, dst_w, dst_h, &sx0, &sy0, &sw, &sh);
        img_render_gray_fs4(gray, gw, gh, sx0, sy0, sw, sh, dst_w, dst_h,
                            NULL, 0, 0, out_4bpp);
        *has_cover_out = true;
    }
    heap_caps_free(gray);
    return ESP_OK;
}

esp_err_t epub_render_cover(fb_t *fb) {
    fb_clear(fb, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_21, 24, 30, "Bìa sách", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    char tbuf[LIB_TITLE_MAX];
    text_truncate(&vi_bold_17, reader_title(), tbuf, sizeof(tbuf),
                  FB_W - 48);
    text_draw_top(fb, &vi_bold_17, 24, 88, tbuf, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, 24, 140, FB_W - 48, 2, 8);
    if (!s_open || !s_cover_data) {
        text_draw_top(fb, &vi_bold_17, 24, 220,
                      "Sách không có ảnh bìa.", FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = cover_decode();
    if (err != ESP_OK) {
        text_draw_wrapped(fb, &vi_bold_17, 24, 220, FB_W - 48,
                          vi_bold_17.advance_y, 4,
                          s_cover_fail[0] ? s_cover_fail
                                          : "Không giải mã được ảnh bìa.",
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
        return err;
    }
    ui_rect_t box = {44, 170, FB_W - 88, FB_H - 260};
    img_render_gray_fit(fb, s_cover_gray, s_cover_w, s_cover_h, box, false,
                        true);
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 64,
                       "Chạm để quay lại", 5, FB_GRAY_WHITE, 0);
    return ESP_OK;
}

esp_err_t epub_render_cover_fullscreen(fb_t *fb) {
    if (!fb) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!s_open || !s_cover_data) {
        return ESP_ERR_NOT_FOUND;
    }
    esp_err_t err = cover_decode();
    if (err != ESP_OK || !s_cover_gray || s_cover_w == 0 || s_cover_h == 0) {
        return err != ESP_OK ? err : ESP_FAIL;
    }
    fb_clear(fb, FB_GRAY_WHITE);
    ui_rect_t box = {0, 0, FB_W, FB_H};
    img_render_gray_fit(fb, s_cover_gray, s_cover_w, s_cover_h, box, true,
                        false);
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Trang Muc luc (bo cuc cung ngon ngu voi library.c)                  */
/* ------------------------------------------------------------------ */
#define T_MARGIN 24
#define T_DIVIDER_Y 120
#define T_ROW_TOP 140
#define T_ROW_H 94
#define T_ROW_BOTTOM (FB_H - 110)
#define T_ROWS_PER_PAGE ((T_ROW_BOTTOM - T_ROW_TOP) / T_ROW_H)
#define T_EDGE_W 64

static int s_toc_page;
static int s_toc_jump = -1;

static int toc_pages(void) {
    if (s_chapter_count <= 0) {
        return 1;
    }
    return (s_chapter_count + T_ROWS_PER_PAGE - 1) / T_ROWS_PER_PAGE;
}

void epub_toc_enter(void) {
    int cur = epub_current_chapter();
    s_toc_page = cur > 0 ? cur / T_ROWS_PER_PAGE : 0;
    s_toc_jump = -1;
    ESP_LOGI(TAG, "muc luc: vao trang — %d chuong, chuong hien tai %d, "
                  "trang danh sach %d/%d",
             s_chapter_count, cur + 1, s_toc_page + 1, toc_pages());
}

void epub_render_toc(fb_t *fb) {
    fb_clear(fb, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_21, T_MARGIN, 30, "←", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    text_draw_top(fb, &vi_bold_21, 96, 30, "Mục lục", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, T_MARGIN, T_DIVIDER_Y, FB_W - 2 * T_MARGIN, 2, 8);
    if (!s_open || s_chapter_count == 0) {
        text_draw_top(fb, &vi_bold_17, T_MARGIN, 200,
                      "Sách không có mục lục.", FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        return;
    }
    int cur = epub_current_chapter();
    int start = s_toc_page * T_ROWS_PER_PAGE;
    for (int r = 0; r < T_ROWS_PER_PAGE; r++) {
        int idx = start + r;
        if (idx >= s_chapter_count) {
            break;
        }
        int y = T_ROW_TOP + r * T_ROW_H;
        if (idx == cur) {
            fb_fill_rect(fb, T_MARGIN, y + 6, FB_W - 2 * T_MARGIN,
                         T_ROW_H - 12, 13);
        }
        char line[EPUB_CHAPTER_NAME_MAX + 16];
        snprintf(line, sizeof(line), "%d. %s", idx + 1,
                 s_chapters[idx].name);
        char tbuf[EPUB_CHAPTER_NAME_MAX + 16];
        text_truncate(&vi_bold_17, line, tbuf, sizeof(tbuf),
                      FB_W - 2 * T_MARGIN - 24);
        text_draw_top(fb, &vi_bold_17, T_MARGIN + 12,
                      y + (T_ROW_H - 41) / 2, tbuf, FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        if (idx + 1 < s_chapter_count) {
            fb_fill_rect(fb, T_MARGIN, y + T_ROW_H - 1,
                         FB_W - 2 * T_MARGIN, 1, 12);
        }
    }
    char foot[48];
    snprintf(foot, sizeof(foot), "Trang %d / %d", s_toc_page + 1,
             toc_pages());
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 58, foot,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

bool epub_toc_turn_page(int dir) {
    int np = s_toc_page + dir;
    if (np < 0) np = 0;
    if (np > toc_pages() - 1) np = toc_pages() - 1;
    if (np == s_toc_page) {
        return false;
    }
    s_toc_page = np;
    ESP_LOGI(TAG, "muc luc: sang trang danh sach %d/%d", np + 1,
             toc_pages());
    return true;
}

epub_toc_action_t epub_toc_handle_tap(int x, int y) {
    s_toc_jump = -1;
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        ESP_LOGI(TAG, "muc luc TAP (%d,%d) -> BACK", x, y);
        return EPUB_TOC_BACK;
    }
    if (y >= T_ROW_TOP) {
        if (x >= FB_W - T_EDGE_W) {
            ESP_LOGI(TAG, "muc luc TAP (%d,%d) -> canh phai: trang sau",
                     x, y);
            return epub_toc_turn_page(1) ? EPUB_TOC_PAGE_CHANGED
                                         : EPUB_TOC_NONE;
        }
        if (x < T_EDGE_W) {
            ESP_LOGI(TAG, "muc luc TAP (%d,%d) -> canh trai: trang "
                          "truoc",
                     x, y);
            return epub_toc_turn_page(-1) ? EPUB_TOC_PAGE_CHANGED
                                          : EPUB_TOC_NONE;
        }
        int row = (y - T_ROW_TOP) / T_ROW_H;
        if (row < T_ROWS_PER_PAGE) {
            int idx = s_toc_page * T_ROWS_PER_PAGE + row;
            if (idx < s_chapter_count) {
                s_toc_jump = idx;
                ESP_LOGI(TAG, "muc luc TAP (%d,%d) -> chuong %d \"%s\"",
                         x, y, idx + 1, s_chapters[idx].name);
                return EPUB_TOC_JUMP;
            }
        }
    }
    ESP_LOGI(TAG, "muc luc TAP (%d,%d) -> (khong trung)", x, y);
    return EPUB_TOC_NONE;
}

int epub_toc_jump_index(void) {
    return s_toc_jump;
}
