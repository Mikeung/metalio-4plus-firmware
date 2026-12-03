// img_gray.c — xem img_gray.h.
//
// Nguon goc: tach tu epub.c cua du an. Chi dung API cua miniz/tinfl ROM
// (MIT), TJpgDec ROM (ChaN), png_gray (tu viet) va prog_jpeg (port C
// tu FreeInk SDK, MIT). Moi bo dem lon nam trong PSRAM.
#include "img_gray.h"

#include <math.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "miniz.h"
#include "png_gray.h"
#include "prog_jpeg.h"
#include "rom/tjpgd.h"

static const char *TAG = "img_gray";

#define MEM_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define JPG_POOL_BYTES 8192
// Tran pixel cho anh JPEG sau ha mau de tranh OOM PSRAM voi anh qua rong/cao.
#define IMG_GRAY_MAX_PIXELS (4u * 1024u * 1024u)

bool img_fread_psram(FILE *f, void *dst, size_t len) {
    uint8_t io[1024];
    uint8_t *out = (uint8_t *)dst;
    size_t off = 0;
    while (off < len) {
        size_t want = len - off;
        if (want > sizeof(io)) {
            want = sizeof(io);
        }
        if (fread(io, 1, want, f) != want) {
            return false;
        }
        memcpy(out + off, io, want);
        off += want;
    }
    return true;
}

esp_err_t img_inflate_tinfl(const uint8_t *in, size_t in_len,
                            uint8_t *out, size_t out_len, bool zlib) {
    tinfl_decompressor *dec =
        heap_caps_malloc(sizeof(tinfl_decompressor), MEM_PSRAM);
    if (!dec) {
        return ESP_ERR_NO_MEM;
    }
    tinfl_init(dec);
    size_t in_sz = in_len;
    size_t out_sz = out_len;
    mz_uint32 flags = TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF |
                      (zlib ? TINFL_FLAG_PARSE_ZLIB_HEADER : 0);
    tinfl_status st = tinfl_decompress(dec, in, &in_sz, out, out,
                                       &out_sz, flags);
    heap_caps_free(dec);
    if (st != TINFL_STATUS_DONE) {
        ESP_LOGE(TAG, "tinfl: status=%d (zlib=%d, in=%u, out=%u/%u)",
                 (int)st, zlib, (unsigned)in_len, (unsigned)out_sz,
                 (unsigned)out_len);
        return ESP_FAIL;
    }
    if (out_sz != out_len) {
        ESP_LOGE(TAG, "tinfl: ra %u byte, ky vong %u", (unsigned)out_sz,
                 (unsigned)out_len);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* --- JPEG qua TJpgDec ROM (fallback sang prog_jpeg cho SOF2) --- */
typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    uint8_t *gray;
    uint32_t w;
    uint32_t h;
} jpg_io_t;

static UINT jpg_in_cb(JDEC *jd, BYTE *buf, UINT nbytes) {
    jpg_io_t *io = (jpg_io_t *)jd->device;
    size_t avail = io->len - io->pos;
    size_t n = nbytes < avail ? nbytes : avail;
    if (buf) {
        memcpy(buf, io->data + io->pos, n);
    }
    io->pos += n;
    return (UINT)n;
}

static UINT jpg_out_cb(JDEC *jd, void *bitmap, JRECT *rect) {
    jpg_io_t *io = (jpg_io_t *)jd->device;
    const uint8_t *px = (const uint8_t *)bitmap;
    for (uint32_t y = rect->top; y <= rect->bottom && y < io->h; y++) {
        for (uint32_t x = rect->left; x <= rect->right && x < io->w; x++) {
            int r = px[0], g = px[1], b = px[2];
            io->gray[(size_t)y * io->w + x] =
                (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
            px += 3;
        }
    }
    return 1;
}

esp_err_t img_decode_jpeg_gray(const uint8_t *data, size_t len,
                               uint32_t target_w, uint32_t target_h,
                               bool prefer_ge, uint8_t **gray_out,
                               uint32_t *w_out, uint32_t *h_out) {
    if (!data || len == 0 || !gray_out || !w_out || !h_out) {
        return ESP_ERR_INVALID_ARG;
    }
    *gray_out = NULL;
    *w_out = *h_out = 0;
    jpg_io_t io = {.data = data, .len = len, .pos = 0};
    JDEC *jd = heap_caps_malloc(sizeof(JDEC), MEM_PSRAM);
    void *pool = heap_caps_malloc(JPG_POOL_BYTES, MEM_PSRAM);
    if (!jd || !pool) {
        heap_caps_free(jd);
        heap_caps_free(pool);
        return ESP_ERR_NO_MEM;
    }
    JRESULT r = jd_prepare(jd, jpg_in_cb, pool, JPG_POOL_BYTES, &io);
    if (r != JDR_OK) {
        heap_caps_free(jd);
        heap_caps_free(pool);
        if (r == JDR_FMT3 && prog_jpeg_is_sof2(data, len)) {
            ESP_LOGI(TAG, "JPEG: SOF2 progressive — chuyen bo giai PSRAM");
            return prog_jpeg_decode_gray(data, len, target_w, target_h,
                                         prefer_ge, gray_out, w_out, h_out);
        }
        ESP_LOGE(TAG, "JPEG: jd_prepare loi %d", (int)r);
        return ESP_FAIL;
    }
    BYTE scale = 0;
    if (prefer_ge) {
        while (scale < 3 &&
               ((jd->width >> (scale + 1)) >= target_w &&
                (jd->height >> (scale + 1)) >= target_h)) {
            scale++;
        }
    } else {
        while (scale < 3 &&
               ((jd->width >> scale) > target_w ||
                (jd->height >> scale) > target_h)) {
            scale++;
        }
    }
    while (scale < 3 &&
           (uint64_t)(jd->width >> scale) * (uint64_t)(jd->height >> scale) >
               IMG_GRAY_MAX_PIXELS) {
        scale++;
    }
    io.w = jd->width >> scale;
    io.h = jd->height >> scale;
    if (io.w == 0 || io.h == 0 ||
        (uint64_t)io.w * (uint64_t)io.h > IMG_GRAY_MAX_PIXELS) {
        heap_caps_free(jd);
        heap_caps_free(pool);
        return ESP_ERR_INVALID_SIZE;
    }
    io.gray = heap_caps_malloc((size_t)io.w * io.h, MEM_PSRAM);
    if (!io.gray) {
        heap_caps_free(jd);
        heap_caps_free(pool);
        return ESP_ERR_NO_MEM;
    }
    memset(io.gray, 0xFF, (size_t)io.w * io.h);
    r = jd_decomp(jd, jpg_out_cb, scale);
    heap_caps_free(jd);
    heap_caps_free(pool);
    if (r != JDR_OK) {
        ESP_LOGE(TAG, "JPEG: jd_decomp loi %d", (int)r);
        heap_caps_free(io.gray);
        return ESP_FAIL;
    }
    *gray_out = io.gray;
    *w_out = io.w;
    *h_out = io.h;
    ESP_LOGI(TAG, "JPEG: giai ma OK %lux%lu (scale 1/%d)",
             (unsigned long)io.w, (unsigned long)io.h, 1 << scale);
    return ESP_OK;
}

/* --- PNG qua png_gray (inflate = tinfl ROM, cap phat = PSRAM) --- */
static int img_png_inflate(void *ctx, const uint8_t *in, size_t in_len,
                           uint8_t *out, size_t out_len) {
    (void)ctx;
    return img_inflate_tinfl(in, in_len, out, out_len, true) == ESP_OK ? 0
                                                                       : -1;
}

static void *img_png_alloc(void *ctx, size_t n) {
    (void)ctx;
    return heap_caps_malloc(n, MEM_PSRAM);
}

static void img_png_free(void *ctx, void *p) {
    (void)ctx;
    heap_caps_free(p);
}

esp_err_t img_decode_png_gray(const uint8_t *data, size_t len,
                              uint8_t **gray_out, uint32_t *w_out,
                              uint32_t *h_out) {
    if (!data || len == 0 || !gray_out || !w_out || !h_out) {
        return ESP_ERR_INVALID_ARG;
    }
    *gray_out = NULL;
    *w_out = *h_out = 0;
    png_gray_t img;
    png_err_t err = png_decode_gray(data, len, img_png_inflate, NULL,
                                    img_png_alloc, img_png_free, NULL, &img);
    if (err != PNG_OK) {
        ESP_LOGE(TAG, "PNG: giai ma loi %s", png_err_name(err));
        if (err == PNG_ERR_INTERLACED) return ESP_ERR_NOT_SUPPORTED;
        if (err == PNG_ERR_NOMEM) return ESP_ERR_NO_MEM;
        return ESP_FAIL;
    }
    *gray_out = img.gray;
    *w_out = img.w;
    *h_out = img.h;
    ESP_LOGI(TAG, "PNG: giai ma OK %lux%lu",
             (unsigned long)img.w, (unsigned long)img.h);
    return ESP_OK;
}

/* 03/12: mem dùng ảnh .bmp làm màn hình ngủ. BMP không nén (BI_RGB)
 * 1/4/8 bit có bảng màu, 24/32 bit; BI_BITFIELDS 32 bit coi như BGRA.
 * Chiều cao âm = dòng lưu từ trên xuống. RLE/16 bit không hỗ trợ. */
static uint32_t le32(const uint8_t *p) {
    return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint8_t bgr_gray(const uint8_t *q) {
    return (uint8_t)((q[2] * 77 + q[1] * 150 + q[0] * 29) >> 8);
}

esp_err_t img_decode_bmp_gray(const uint8_t *data, size_t len,
                              uint8_t **gray_out, uint32_t *w_out,
                              uint32_t *h_out) {
    if (!data || !gray_out || !w_out || !h_out) return ESP_ERR_INVALID_ARG;
    *gray_out = NULL;
    *w_out = *h_out = 0;
    if (len < 54 || data[0] != 'B' || data[1] != 'M') return ESP_FAIL;
    uint32_t off = le32(data + 10);
    uint32_t hsz = le32(data + 14);
    if (hsz < 40 || 14 + hsz > len) return ESP_ERR_NOT_SUPPORTED;
    int32_t w = (int32_t)le32(data + 18);
    int32_t h = (int32_t)le32(data + 22);
    uint16_t bpp = data[28] | (data[29] << 8);
    uint32_t comp = le32(data + 30);
    uint32_t ncol = le32(data + 46);
    bool top_down = h < 0;
    if (top_down) h = -h;
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) return ESP_ERR_NOT_SUPPORTED;
    if (!(comp == 0 || (comp == 3 && bpp == 32)) ||
        !(bpp == 1 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32)) {
        ESP_LOGW(TAG, "BMP: khong ho tro %u bit, nen %lu", bpp,
                 (unsigned long)comp);
        return ESP_ERR_NOT_SUPPORTED;
    }
    uint8_t pal[256];
    if (bpp <= 8) {
        uint32_t maxc = 1u << bpp;
        if (ncol == 0 || ncol > maxc) ncol = maxc;
        const uint8_t *pp = data + 14 + hsz;
        if (pp + ncol * 4 > data + len) return ESP_FAIL;
        for (uint32_t i = 0; i < 256; i++) {
            pal[i] = i < ncol ? bgr_gray(pp + i * 4) : 0;
        }
    }
    size_t stride = (((size_t)w * bpp + 31) / 32) * 4;
    if (off > len || stride * (size_t)h > len - off) return ESP_FAIL;
    uint8_t *g = heap_caps_malloc((size_t)w * h, MEM_PSRAM);
    if (!g) return ESP_ERR_NO_MEM;
    for (int32_t y = 0; y < h; y++) {
        const uint8_t *row = data + off +
                             stride * (size_t)(top_down ? y : h - 1 - y);
        uint8_t *o = g + (size_t)y * w;
        for (int32_t x = 0; x < w; x++) {
            switch (bpp) {
            case 1: o[x] = pal[(row[x >> 3] >> (7 - (x & 7))) & 1]; break;
            case 4: o[x] = pal[(row[x >> 1] >> ((x & 1) ? 0 : 4)) & 15]; break;
            case 8: o[x] = pal[row[x]]; break;
            case 24: o[x] = bgr_gray(row + x * 3); break;
            default: o[x] = bgr_gray(row + x * 4); break;
            }
        }
    }
    *gray_out = g;
    *w_out = (uint32_t)w;
    *h_out = (uint32_t)h;
    ESP_LOGI(TAG, "BMP: giai ma OK %ldx%ld %u bit", (long)w, (long)h, bpp);
    return ESP_OK;
}

static int sample_gray_pixel(const uint8_t *src, uint32_t w, uint32_t h,
                             uint32_t sx0, uint32_t sy0,
                             uint32_t sw, uint32_t sh,
                             int ow, int oh, int x, int y) {
    if (sw >= (uint32_t)ow && sh >= (uint32_t)oh) {
        uint32_t ix0 = sx0 + (uint32_t)((uint64_t)x * sw / (uint32_t)ow);
        uint32_t ix1 = sx0 + (uint32_t)((uint64_t)(x + 1) * sw / (uint32_t)ow);
        uint32_t iy0 = sy0 + (uint32_t)((uint64_t)y * sh / (uint32_t)oh);
        uint32_t iy1 = sy0 + (uint32_t)((uint64_t)(y + 1) * sh / (uint32_t)oh);
        if (ix1 <= ix0) ix1 = ix0 + 1;
        if (iy1 <= iy0) iy1 = iy0 + 1;
        if (ix1 > w) ix1 = w;
        if (iy1 > h) iy1 = h;
        uint32_t sum = 0;
        uint32_t cnt = 0;
        for (uint32_t sy = iy0; sy < iy1; sy++) {
            const uint8_t *row = src + (size_t)sy * w;
            for (uint32_t sx = ix0; sx < ix1; sx++) {
                sum += row[sx];
                cnt++;
            }
        }
        return cnt ? (int)(sum / cnt) : 255;
    }
    uint64_t gx256 = ((uint64_t)sx0 << 8) +
                     (ow > 1 && sw > 1
                          ? (uint64_t)x * ((sw - 1) << 8) / (uint32_t)(ow - 1)
                          : 0);
    uint64_t gy256 = ((uint64_t)sy0 << 8) +
                     (oh > 1 && sh > 1
                          ? (uint64_t)y * ((sh - 1) << 8) / (uint32_t)(oh - 1)
                          : 0);
    uint32_t px0 = (uint32_t)(gx256 >> 8);
    uint32_t py0 = (uint32_t)(gy256 >> 8);
    if (px0 >= w) px0 = w - 1;
    if (py0 >= h) py0 = h - 1;
    uint32_t px1 = (px0 + 1 < w) ? px0 + 1 : px0;
    uint32_t py1 = (py0 + 1 < h) ? py0 + 1 : py0;
    int fx = (int)(gx256 & 0xFF);
    int fy = (int)(gy256 & 0xFF);
    int v00 = src[(size_t)py0 * w + px0];
    int v10 = src[(size_t)py0 * w + px1];
    int v01 = src[(size_t)py1 * w + px0];
    int v11 = src[(size_t)py1 * w + px1];
    int top = v00 * (256 - fx) + v10 * fx;
    int bot = v01 * (256 - fx) + v11 * fx;
    return (top * (256 - fy) + bot * fy + 32768) >> 16;
}

/* 03/12 Mike: bìa sách và hình nền lên E-Ink nhạt, bạc. Ảnh màu
 * chuyển xám thường dồn vào khoảng giữa, panel 16 mức lại sáng hơn
 * màn LCD ở vùng tối-trung. Dựng bảng 256 mức cho vùng ảnh sẽ vẽ:
 *  1. kéo dãn mức: điểm 1% tối nhất -> 0, 1% sáng nhất -> 255 (chỉ
 *     kéo khi ảnh thật sự bị nén — khoảng còn lại >= 48 mức, và kéo
 *     tối đa x2 để ảnh phẳng không nổi hạt);
 *  2. gamma 1.35 làm đậm vùng trung tính (giấy trắng vẫn trắng). */
#define IMG_LEVELS_GAMMA 1.35f
static void build_tone_lut(const uint8_t *src, uint32_t w, uint32_t h,
                           uint32_t sx0, uint32_t sy0, uint32_t sw,
                           uint32_t sh, uint8_t lut[256]) {
    uint32_t hist[256] = {0};
    uint32_t n = 0;
    if (sw == 0 || sx0 + sw > w) sw = w - sx0;
    if (sh == 0 || sy0 + sh > h) sh = h - sy0;
    uint32_t step = 1;
    while ((uint64_t)(sw / step) * (sh / step) > 40000) step++;
    for (uint32_t y = sy0; y < sy0 + sh; y += step) {
        const uint8_t *row = src + (size_t)y * w;
        for (uint32_t x = sx0; x < sx0 + sw; x += step) {
            hist[row[x]]++;
            n++;
        }
    }
    int lo = 0, hi = 255;
    if (n > 0) {
        uint32_t cut = n / 100, acc = 0;
        for (lo = 0; lo < 255; lo++) {
            acc += hist[lo];
            if (acc > cut) break;
        }
        acc = 0;
        for (hi = 255; hi > 0; hi--) {
            acc += hist[hi];
            if (acc > cut) break;
        }
    }
    if (hi - lo < 48) { lo = 0; hi = 255; }
    if (hi - lo < 128) {           /* kéo tối đa x2, giữ tâm */
        int mid = (lo + hi) / 2;
        lo = mid - 64; hi = mid + 64;
        if (lo < 0) { hi -= lo; lo = 0; }
        if (hi > 255) { lo -= hi - 255; hi = 255; }
    }
    for (int v = 0; v < 256; v++) {
        float t = (float)(v - lo) / (float)(hi - lo);
        if (t < 0) t = 0;
        if (t > 1) t = 1;
        lut[v] = (uint8_t)(powf(t, IMG_LEVELS_GAMMA) * 255.0f + 0.5f);
    }
}

void img_render_gray_fs4(const uint8_t *src, uint32_t w, uint32_t h,
                         uint32_t sx0, uint32_t sy0,
                         uint32_t sw, uint32_t sh,
                         int ow, int oh,
                         fb_t *fb, int ox, int oy,
                         uint8_t *out_4bpp) {
    if (!src || w == 0 || h == 0 || ow <= 0 || oh <= 0) {
        return;
    }
    uint8_t tone[256];
    build_tone_lut(src, w, h, sx0, sy0, sw, sh, tone);
    int16_t *err_buf = heap_caps_calloc((size_t)(ow + 2) * 2,
                                        sizeof(int16_t), MEM_PSRAM);
    int16_t *err_cur = err_buf;
    int16_t *err_next = err_buf ? err_buf + (ow + 2) : NULL;
    size_t row_stride = (size_t)(ow + 1) / 2;
    if (out_4bpp) {
        memset(out_4bpp, 0xFF, row_stride * (size_t)oh);
    }

    for (int y = 0; y < oh; y++) {
        if (err_next) {
            memset(err_next, 0, (size_t)(ow + 2) * sizeof(int16_t));
        }
        bool ltr = (y & 1) == 0;
        int x_start = ltr ? 0 : ow - 1;
        int x_end = ltr ? ow : -1;
        int dir = ltr ? 1 : -1;
        for (int x = x_start; x != x_end; x += dir) {
            int s = tone[sample_gray_pixel(src, w, h, sx0, sy0, sw, sh, ow,
                                            oh, x, y)];
            int v = s + (err_cur ? err_cur[x + 1] : 0);
            if (v < 0) v = 0;
            if (v > 255) v = 255;
            int q = (v * 15 + 127) / 255;
            if (err_cur && err_next) {
                int e = v - q * 17;
                int e7 = (e * 7) / 16;
                int e3 = (e * 3) / 16;
                int e5 = (e * 5) / 16;
                int e1 = e - e7 - e3 - e5;
                err_cur[x + dir + 1] += (int16_t)e7;
                err_next[x - dir + 1] += (int16_t)e3;
                err_next[x + 1] += (int16_t)e5;
                err_next[x + dir + 1] += (int16_t)e1;
            }
            if (fb) {
                fb_set_pixel(fb, ox + x, oy + y, (uint8_t)q);
            }
            if (out_4bpp) {
                uint8_t *p = &out_4bpp[(size_t)y * row_stride + (size_t)x / 2];
                if (x & 1) {
                    *p = (uint8_t)((*p & 0x0F) | ((q & 0x0F) << 4));
                } else {
                    *p = (uint8_t)((*p & 0xF0) | (q & 0x0F));
                }
            }
        }
        if (err_buf) {
            int16_t *tmp = err_cur;
            err_cur = err_next;
            err_next = tmp;
        }
    }
    heap_caps_free(err_buf);
}

void img_crop_fill_region(uint32_t w, uint32_t h, int bw, int bh,
                          uint32_t *sx0, uint32_t *sy0,
                          uint32_t *sw, uint32_t *sh) {
    uint64_t cw = w, ch = h, cx0 = 0, cy0 = 0;
    if ((uint64_t)w * (uint32_t)bh > (uint64_t)h * (uint32_t)bw) {
        cw = (uint64_t)h * (uint32_t)bw / (uint32_t)bh;
        if (cw == 0) cw = 1;
        cx0 = (w - cw) / 2;
    } else {
        ch = (uint64_t)w * (uint32_t)bh / (uint32_t)bw;
        if (ch == 0) ch = 1;
        cy0 = (h - ch) / 2;
    }
    *sx0 = (uint32_t)cx0;
    *sy0 = (uint32_t)cy0;
    *sw = (uint32_t)cw;
    *sh = (uint32_t)ch;
}

void img_render_gray_fit(fb_t *fb, const uint8_t *gray, uint32_t w,
                         uint32_t h, ui_rect_t box, bool allow_upscale,
                         bool draw_border) {
    if (!fb || !gray || w == 0 || h == 0 || box.w <= 0 || box.h <= 0) {
        return;
    }
    uint32_t ow = w, oh = h;
    if (allow_upscale || ow > (uint32_t)box.w || oh > (uint32_t)box.h) {
        if ((uint64_t)w * (uint32_t)box.h > (uint64_t)h * (uint32_t)box.w) {
            ow = (uint32_t)box.w;
            oh = (uint32_t)((uint64_t)h * (uint32_t)box.w / w);
        } else {
            oh = (uint32_t)box.h;
            ow = (uint32_t)((uint64_t)w * (uint32_t)box.h / h);
        }
        if (ow == 0) ow = 1;
        if (oh == 0) oh = 1;
    }
    int ox = box.x + (box.w - (int)ow) / 2;
    int oy = box.y + (box.h - (int)oh) / 2;
    img_render_gray_fs4(gray, w, h, 0, 0, w, h, (int)ow, (int)oh, fb, ox, oy,
                        NULL);
    if (draw_border) {
        fb_draw_rect(fb, ox - 1, oy - 1, (int)ow + 2, (int)oh + 2, 1, 8);
    }
}
