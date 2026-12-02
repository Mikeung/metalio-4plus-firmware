// prog_jpeg.c — xem prog_jpeg.h.
//
// Port C thuan tu FreeInk SDK ProgressiveJpeg (MIT License).
// Copyright (c) 2026 FreeInk — toan van MIT trong THIRD_PARTY_NOTICES.md.
// Tat ca bo dem lon nam o PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT).
#include "prog_jpeg.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "prog_jpeg";

#define MEM_PSRAM (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
// Gioi han tran bang he so DCT full trong PSRAM (6 MB, chua cho cho fb/he thong).
#define PJ_FULL_STORE_CAP (6u * 1024u * 1024u)
#define PJ_PSRAM_HEADROOM (512u * 1024u)
#define PJ_OUT_MAX_W 1024u
#define PJ_OUT_MAX_H 1536u

static const uint8_t k_natural[64] = {
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63,
};

typedef struct {
    int32_t max_code[18];
    int32_t val_ptr[17];
    int32_t min_code[17];
    uint8_t symbols[256];
    bool ready;
} pj_huff_t;

typedef struct {
    uint8_t id;
    uint8_t h;
    uint8_t v;
    uint8_t tq;
    uint16_t blocks_w;
    uint16_t blocks_h;
} pj_comp_t;

typedef struct {
    const uint8_t *data;
    size_t len;
    size_t pos;
    uint32_t bits;
    int bit_count;
    int marker;
} pj_reader_t;

typedef struct {
    pj_huff_t dc[4];
    pj_huff_t ac[4];
    uint16_t qt[4][64];
    pj_comp_t comps[4];
    float idct_tbl[64];
    uint16_t width;
    uint16_t height;
    uint16_t blocks_w;
    uint16_t blocks_h;
    uint8_t luma_tq;
    uint8_t hmax;
    uint8_t vmax;
    int16_t *coef;   // full DCT luma (PSRAM), hoac NULL neu dung DC-only
    uint8_t *dc_img; // 1/8 DC-only luma (PSRAM)
    bool dc_only;
} pj_ctx_t;

static void idct_table_init(float t[64]) {
    for (int x = 0; x < 8; x++) {
        for (int u = 0; u < 8; u++) {
            double c = (u == 0) ? (0.5 / sqrt(2.0)) : 0.5;
            t[x * 8 + u] = (float)(c * cos((2 * x + 1) * u *
                                           3.14159265358979323846 / 16.0));
        }
    }
}

static void idct_block(const float idct_tbl[64], const int16_t *coef,
                       const uint16_t *qt, uint8_t *out, uint32_t stride) {
    float f[64], tmp[64];
    for (int k = 0; k < 64; k++) {
        f[k_natural[k]] = (float)coef[k] * (float)qt[k];
    }
    for (int v = 0; v < 8; v++) {
        for (int x = 0; x < 8; x++) {
            float s = 0.0f;
            for (int u = 0; u < 8; u++) {
                s += f[v * 8 + u] * idct_tbl[x * 8 + u];
            }
            tmp[v * 8 + x] = s;
        }
    }
    for (int y = 0; y < 8; y++) {
        for (int x = 0; x < 8; x++) {
            float s = 128.5f;
            for (int v = 0; v < 8; v++) {
                s += tmp[v * 8 + x] * idct_tbl[y * 8 + v];
            }
            if (s <= 0.0f) {
                out[y * stride + x] = 0;
            } else if (s >= 255.0f) {
                out[y * stride + x] = 255;
            } else {
                out[y * stride + x] = (uint8_t)s;
            }
        }
    }
}

static void huff_build(pj_huff_t *h, const uint8_t counts[16]) {
    int32_t code = 0;
    int32_t index = 0;
    for (int len = 1; len <= 16; len++) {
        uint8_t n = counts[len - 1];
        h->val_ptr[len] = index;
        h->min_code[len] = code;
        code += n;
        index += n;
        h->max_code[len] = n ? (code - 1) : -1;
        code <<= 1;
    }
    h->max_code[17] = 0x7FFFFFFF;
    h->ready = true;
}

static inline int rd_raw(pj_reader_t *r) {
    if (r->pos >= r->len) {
        return -1;
    }
    return r->data[r->pos++];
}

static bool rd_bytes(pj_reader_t *r, uint8_t *dst, uint32_t n) {
    if (r->pos + n > r->len) {
        r->pos = r->len;
        return false;
    }
    memcpy(dst, r->data + r->pos, n);
    r->pos += n;
    return true;
}

static bool rd_skip(pj_reader_t *r, uint32_t n) {
    if (r->pos + n > r->len) {
        r->pos = r->len;
        return false;
    }
    r->pos += n;
    return true;
}

static void rd_start_entropy(pj_reader_t *r) {
    r->bits = 0;
    r->bit_count = 0;
    r->marker = 0;
}

static inline int rd_bit(pj_reader_t *r) {
    if (r->bit_count == 0) {
        int b = 0;
        if (!r->marker) {
            b = rd_raw(r);
            if (b < 0) {
                b = 0;
            } else if (b == 0xFF) {
                int m = rd_raw(r);
                while (m == 0xFF) {
                    m = rd_raw(r);
                }
                if (m > 0) {
                    r->marker = m;
                    b = 0;
                } else if (m < 0) {
                    b = 0;
                }
            }
        }
        r->bits = (uint32_t)b;
        r->bit_count = 8;
    }
    r->bit_count--;
    return (int)((r->bits >> r->bit_count) & 1u);
}

static inline int32_t rd_get(pj_reader_t *r, int n) {
    int32_t v = 0;
    for (int i = 0; i < n; i++) {
        v = (v << 1) | rd_bit(r);
    }
    return v;
}

static inline int32_t rd_extend(int32_t v, int s) {
    return (s > 0 && v < (1 << (s - 1))) ? (v - (1 << s) + 1) : v;
}

static inline int rd_huff(pj_reader_t *r, const pj_huff_t *h) {
    int32_t code = 0;
    for (int len = 1; len <= 16; len++) {
        code = (code << 1) | rd_bit(r);
        if (code <= h->max_code[len]) {
            int32_t i = h->val_ptr[len] + code - h->min_code[len];
            return (i >= 0 && i < 256) ? h->symbols[i] : -1;
        }
    }
    return -1;
}

static int rd_next_marker(pj_reader_t *r) {
    r->bit_count = 0;
    if (r->marker && (r->marker < 0xD0 || r->marker > 0xD7)) {
        int m = r->marker;
        r->marker = 0;
        return m;
    }
    r->marker = 0;
    for (;;) {
        int b = rd_raw(r);
        if (b < 0) return 0;
        if (b != 0xFF) continue;
        do {
            b = rd_raw(r);
        } while (b == 0xFF);
        if (b < 0) return 0;
        if (b != 0x00 && (b < 0xD0 || b > 0xD7)) return b;
    }
}

static bool rd_restart(pj_reader_t *r) {
    r->bit_count = 0;
    if (r->marker >= 0xD0 && r->marker <= 0xD7) {
        r->marker = 0;
        return true;
    }
    if (r->marker) {
        return false;
    }
    for (;;) {
        int b = rd_raw(r);
        if (b < 0) return false;
        if (b != 0xFF) continue;
        do {
            b = rd_raw(r);
        } while (b == 0xFF);
        if (b < 0) return false;
        if (b >= 0xD0 && b <= 0xD7) return true;
        if (b != 0x00) {
            r->marker = b;
            return false;
        }
    }
}

bool prog_jpeg_is_sof2(const uint8_t *data, size_t len) {
    if (!data || len < 4 || data[0] != 0xFF || data[1] != 0xD8) {
        return false;
    }
    pj_reader_t r = {.data = data, .len = len, .pos = 2};
    for (;;) {
        int b = rd_raw(&r);
        while (b >= 0 && b != 0xFF) b = rd_raw(&r);
        while (b == 0xFF) b = rd_raw(&r);
        if (b < 0 || b == 0xD9 || b == 0xDA) return false;
        if (b == 0xC2) return true;
        if (b == 0xD8 || b == 0x01 || (b >= 0xD0 && b <= 0xD7)) continue;
        uint8_t lb[2];
        if (!rd_bytes(&r, lb, 2)) return false;
        uint32_t seglen = ((uint32_t)lb[0] << 8) | lb[1];
        if (seglen < 2 || !rd_skip(&r, seglen - 2)) return false;
    }
}

static size_t calc_store_bytes(uint16_t w, uint16_t h, uint8_t hmax,
                               uint8_t vmax) {
    uint64_t bw = ((uint64_t)w + 8u * hmax - 1u) / (8u * hmax) * hmax;
    uint64_t bh = ((uint64_t)h + 8u * vmax - 1u) / (8u * vmax) * vmax;
    uint64_t bytes = bw * bh * 64u * sizeof(int16_t);
    if (bytes > PJ_FULL_STORE_CAP) {
        return 0;
    }
    return (size_t)bytes;
}

static void run_scan(pj_ctx_t *ctx, pj_reader_t *r, uint8_t ns,
                     const uint8_t *idx, const pj_huff_t *ac_tbl,
                     const uint8_t *td, uint8_t ss, uint8_t se, uint8_t ah,
                     uint8_t al, uint16_t restart_interval, uint16_t mcus_x,
                     uint16_t mcus_y) {
    bool interleaved = ns > 1;
    uint32_t units_w = interleaved ? mcus_x : ctx->comps[idx[0]].blocks_w;
    uint32_t units_h = interleaved ? mcus_y : ctx->comps[idx[0]].blocks_h;
    bool luma_ac = ss > 0;
    if (luma_ac && (!ac_tbl || !ac_tbl->ready)) {
        return;
    }
    for (uint8_t i = 0; i < ns; i++) {
        if (!luma_ac && ah == 0 && !ctx->dc[td[i]].ready) {
            return;
        }
    }
    if (ctx->dc_only && (luma_ac || ah > 0 || (ns == 1 && idx[0] != 0))) {
        return;
    }

    int32_t pred[4] = {0, 0, 0, 0};
    uint32_t eobrun = 0;
    uint32_t since_restart = 0;
    int32_t p1 = 1 << al;
    uint32_t yield_cnt = 0;

    for (uint32_t uy = 0; uy < units_h; uy++) {
        for (uint32_t ux = 0; ux < units_w; ux++) {
            if ((++yield_cnt & 4095u) == 0) {
                vTaskDelay(1);
            }
            if (restart_interval && since_restart == restart_interval) {
                if (!rd_restart(r)) {
                    return;
                }
                pred[0] = pred[1] = pred[2] = pred[3] = 0;
                eobrun = 0;
                since_restart = 0;
            }
            since_restart++;

            for (uint8_t i = 0; i < ns; i++) {
                const pj_comp_t *c = &ctx->comps[idx[i]];
                uint8_t bh = interleaved ? c->h : 1;
                uint8_t bv = interleaved ? c->v : 1;
                for (uint8_t by = 0; by < bv; by++) {
                    for (uint8_t bx = 0; bx < bh; bx++) {
                        int16_t scratch[64];
                        scratch[0] = 0;
                        int16_t *blk = scratch;
                        uint32_t col = interleaved ? (ux * c->h + bx) : ux;
                        uint32_t row = interleaved ? (uy * c->v + by) : uy;
                        bool store_luma =
                            (idx[i] == 0) &&
                            (col < ctx->blocks_w && row < ctx->blocks_h);
                        if (!ctx->dc_only && store_luma) {
                            blk = ctx->coef +
                                  ((size_t)row * ctx->blocks_w + col) * 64u;
                        }

                        if (!luma_ac) {
                            if (ah == 0) {
                                int t = rd_huff(r, &ctx->dc[td[i]]);
                                if (t < 0 || t > 15) return;
                                pred[i] += rd_extend(rd_get(r, t), t);
                                int16_t dc = (int16_t)(pred[i] * p1);
                                if (ctx->dc_only) {
                                    if (store_luma) {
                                        int32_t qt0 =
                                            (int32_t)ctx->qt[ctx->luma_tq][0];
                                        int32_t v =
                                            128 + ((int32_t)dc * qt0 + 4) / 8;
                                        if (v < 0) v = 0;
                                        if (v > 255) v = 255;
                                        ctx->dc_img[(size_t)row * ctx->blocks_w +
                                                    col] = (uint8_t)v;
                                    }
                                } else {
                                    blk[0] = dc;
                                }
                            } else if (rd_bit(r)) {
                                blk[0] = (int16_t)(blk[0] | p1);
                            }
                            continue;
                        }

                        if (ah == 0) {
                            if (eobrun) {
                                eobrun--;
                                continue;
                            }
                            for (int k = ss; k <= se;) {
                                int rs = rd_huff(r, ac_tbl);
                                if (rs < 0) return;
                                int run = rs >> 4;
                                int s = rs & 15;
                                if (s == 0) {
                                    if (run < 15) {
                                        eobrun = (1u << run) - 1u;
                                        if (run) {
                                            eobrun +=
                                                (uint32_t)rd_get(r, run);
                                        }
                                        break;
                                    }
                                    k += 16;
                                    continue;
                                }
                                k += run;
                                if (k > 63) return;
                                blk[k++] = (int16_t)(rd_extend(rd_get(r, s), s) *
                                                     p1);
                            }
                            continue;
                        }

                        /* AC refinement pass */
                        int k = ss;
                        if (eobrun) {
                            for (; k <= se; k++) {
                                if (blk[k]) {
                                    if (rd_bit(r) && (blk[k] & p1) == 0) {
                                        blk[k] = (int16_t)(
                                            blk[k] + (blk[k] > 0 ? p1 : -p1));
                                    }
                                }
                            }
                            eobrun--;
                            continue;
                        }
                        while (k <= se) {
                            int rs = rd_huff(r, ac_tbl);
                            if (rs < 0) return;
                            int run = rs >> 4;
                            int s = rs & 15;
                            int value = 0;
                            if (s == 0) {
                                if (run < 15) {
                                    eobrun = (1u << run) - 1u;
                                    if (run) {
                                        eobrun += (uint32_t)rd_get(r, run);
                                    }
                                    run = 64;
                                }
                            } else {
                                if (s != 1) return;
                                value = rd_bit(r) ? p1 : -p1;
                            }
                            while (k <= se) {
                                int16_t *coef = &blk[k++];
                                if (*coef) {
                                    if (rd_bit(r) && (*coef & p1) == 0) {
                                        *coef = (int16_t)(
                                            *coef + (*coef > 0 ? p1 : -p1));
                                    }
                                } else {
                                    if (run == 0) {
                                        *coef = (int16_t)value;
                                        break;
                                    }
                                    run--;
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}

static esp_err_t parse_and_decode(pj_ctx_t *ctx, const uint8_t *data,
                                  size_t len) {
    pj_reader_t r = {.data = data, .len = len, .pos = 0};
    uint8_t soi[2];
    if (!rd_bytes(&r, soi, 2) || soi[0] != 0xFF || soi[1] != 0xD8) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t ncomp = 0;
    uint16_t mcus_x = 0, mcus_y = 0, restart_interval = 0;
    bool frame = false;
    int pending = 0;

    for (;;) {
        int m = pending;
        pending = 0;
        if (!m) {
            int b = rd_raw(&r);
            while (b >= 0 && b != 0xFF) b = rd_raw(&r);
            while (b == 0xFF) b = rd_raw(&r);
            if (b < 0) break;
            m = b;
        }
        if (m == 0xD9) break;
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) continue;

        uint8_t lb[2];
        if (!rd_bytes(&r, lb, 2)) return ESP_FAIL;
        uint32_t seglen = ((uint32_t)lb[0] << 8) | lb[1];
        if (seglen < 2) return ESP_FAIL;
        seglen -= 2;

        if (m == 0xC4) {
            while (seglen > 0) {
                uint8_t tcth, counts[16];
                if (seglen < 17 || !rd_bytes(&r, &tcth, 1) ||
                    !rd_bytes(&r, counts, 16)) {
                    return ESP_FAIL;
                }
                uint32_t total = 0;
                for (int i = 0; i < 16; i++) total += counts[i];
                uint8_t th = tcth & 0x0F;
                if (total > 256 || seglen < 17 + total || th > 3) {
                    return ESP_FAIL;
                }
                pj_huff_t *t = (tcth >> 4) ? &ctx->ac[th] : &ctx->dc[th];
                if (!rd_bytes(&r, t->symbols, total)) return ESP_FAIL;
                huff_build(t, counts);
                seglen -= 17 + total;
            }
        } else if (m == 0xDB) {
            while (seglen > 0) {
                uint8_t pqtq;
                if (!rd_bytes(&r, &pqtq, 1)) return ESP_FAIL;
                uint8_t pq = pqtq >> 4;
                uint8_t tq = pqtq & 0x0F;
                uint32_t n = pq ? 128u : 64u;
                if (tq > 3 || seglen < 1 + n) return ESP_FAIL;
                for (int k = 0; k < 64; k++) {
                    uint8_t q[2];
                    if (!rd_bytes(&r, q, pq ? 2 : 1)) return ESP_FAIL;
                    ctx->qt[tq][k] =
                        pq ? (uint16_t)(((uint16_t)q[0] << 8) | q[1]) : q[0];
                }
                seglen -= 1 + n;
            }
        } else if (m == 0xDD) {
            uint8_t d[2];
            if (seglen != 2 || !rd_bytes(&r, d, 2)) return ESP_FAIL;
            restart_interval = (uint16_t)(((uint16_t)d[0] << 8) | d[1]);
        } else if (m == 0xC2) {
            uint8_t sof[6];
            if (seglen < 6 || !rd_bytes(&r, sof, 6) || sof[0] != 8) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            uint16_t h = (uint16_t)(((uint16_t)sof[1] << 8) | sof[2]);
            uint16_t w = (uint16_t)(((uint16_t)sof[3] << 8) | sof[4]);
            ncomp = sof[5];
            if (!w || !h || !ncomp || ncomp > 4 ||
                seglen != 6u + 3u * ncomp) {
                return ESP_FAIL;
            }
            ctx->hmax = 1;
            ctx->vmax = 1;
            for (uint8_t c = 0; c < ncomp; c++) {
                uint8_t cc[3];
                if (!rd_bytes(&r, cc, 3)) return ESP_FAIL;
                ctx->comps[c].id = cc[0];
                ctx->comps[c].h = cc[1] >> 4;
                ctx->comps[c].v = cc[1] & 0x0F;
                ctx->comps[c].tq = cc[2] & 0x03;
                if (ctx->comps[c].h < 1 || ctx->comps[c].h > 4 ||
                    ctx->comps[c].v < 1 || ctx->comps[c].v > 4) {
                    return ESP_FAIL;
                }
                if (ctx->comps[c].h > ctx->hmax) ctx->hmax = ctx->comps[c].h;
                if (ctx->comps[c].v > ctx->vmax) ctx->vmax = ctx->comps[c].v;
            }
            if (ctx->comps[0].h != ctx->hmax || ctx->comps[0].v != ctx->vmax) {
                return ESP_ERR_NOT_SUPPORTED;
            }
            for (uint8_t c = 0; c < ncomp; c++) {
                ctx->comps[c].blocks_w = (uint16_t)(
                    ((w * ctx->comps[c].h + ctx->hmax - 1) / ctx->hmax + 7) /
                    8);
                ctx->comps[c].blocks_h = (uint16_t)(
                    ((h * ctx->comps[c].v + ctx->vmax - 1) / ctx->vmax + 7) /
                    8);
            }
            mcus_x = (uint16_t)((w + 8 * ctx->hmax - 1) / (8 * ctx->hmax));
            mcus_y = (uint16_t)((h + 8 * ctx->vmax - 1) / (8 * ctx->vmax));
            ctx->width = w;
            ctx->height = h;
            ctx->blocks_w = (uint16_t)(mcus_x * ctx->hmax);
            ctx->blocks_h = (uint16_t)(mcus_y * ctx->vmax);
            ctx->luma_tq = ctx->comps[0].tq;

            size_t store_bytes =
                calc_store_bytes(w, h, ctx->hmax, ctx->vmax);
            size_t avail =
                heap_caps_get_largest_free_block(MEM_PSRAM);
            if (store_bytes > 0 &&
                avail >= store_bytes + PJ_PSRAM_HEADROOM) {
                ctx->coef = heap_caps_calloc(1, store_bytes, MEM_PSRAM);
            }
            if (!ctx->coef) {
                /* Anh qua lon vuot ngan sach PSRAM: ha ve DC-only 1/8. */
                size_t dc_bytes = (size_t)ctx->blocks_w * ctx->blocks_h;
                ctx->dc_img = heap_caps_calloc(1, dc_bytes, MEM_PSRAM);
                if (!ctx->dc_img) {
                    return ESP_ERR_NO_MEM;
                }
                ctx->dc_only = true;
                ESP_LOGW(TAG, "anh %ux%u lon (coef=%u B, PSRAM max=%u B) — "
                              "giai DC-only 1/8 (%ux%u)",
                         w, h, (unsigned)store_bytes, (unsigned)avail,
                         ctx->blocks_w, ctx->blocks_h);
            }
            frame = true;
        } else if ((m >= 0xC0 && m <= 0xCF) && m != 0xC4 && m != 0xC8 &&
                   m != 0xCC) {
            return ESP_ERR_NOT_SUPPORTED;
        } else if (m == 0xDA) {
            if (!frame) return ESP_FAIL;
            uint8_t ns;
            if (!rd_bytes(&r, &ns, 1) || ns < 1 || ns > ncomp ||
                seglen != 1u + 2u * ns + 3u) {
                return ESP_FAIL;
            }
            uint8_t idx[4], td[4], ta[4];
            for (uint8_t i = 0; i < ns; i++) {
                uint8_t sc[2];
                if (!rd_bytes(&r, sc, 2)) return ESP_FAIL;
                idx[i] = 0xFF;
                for (uint8_t c = 0; c < ncomp; c++) {
                    if (ctx->comps[c].id == sc[0]) idx[i] = c;
                }
                if (idx[i] == 0xFF) return ESP_FAIL;
                td[i] = (sc[1] >> 4) & 3;
                ta[i] = sc[1] & 3;
            }
            uint8_t p[3];
            if (!rd_bytes(&r, p, 3)) return ESP_FAIL;
            uint8_t ss = p[0], se = p[1], ah = p[2] >> 4, al = p[2] & 0x0F;
            if (ss > se || se > 63 || (ss == 0 && se != 0) ||
                (ss > 0 && ns != 1)) {
                return ESP_FAIL;
            }
            rd_start_entropy(&r);
            if (idx[0] == 0 || ns > 1) {
                run_scan(ctx, &r, ns, idx, ss ? &ctx->ac[ta[0]] : NULL, td, ss,
                         se, ah, al, restart_interval, mcus_x, mcus_y);
            }
            pending = rd_next_marker(&r);
            if (ctx->dc_only && ss == 0 && ah == 0 && (ns > 1 || idx[0] == 0)) {
                /* Scan DC luma dau da xong — khong can doc cac scan AC sau. */
                break;
            }
            if (!pending) break;
        } else if (!rd_skip(&r, seglen)) {
            return ESP_FAIL;
        }
    }
    return frame ? ESP_OK : ESP_FAIL;
}

static void choose_output_dims(uint32_t src_w, uint32_t src_h,
                               uint32_t target_w, uint32_t target_h,
                               bool prefer_ge, uint32_t *out_w,
                               uint32_t *out_h) {
    uint32_t div = 1;
    if (target_w > 0 && target_h > 0) {
        if (prefer_ge) {
            while ((src_w / (div + 1)) >= target_w &&
                   (src_h / (div + 1)) >= target_h && div < 8) {
                div++;
            }
        } else {
            while (((src_w / div) > target_w || (src_h / div) > target_h) &&
                   div < 8) {
                div++;
            }
        }
    }
    uint32_t ow = src_w / div;
    uint32_t oh = src_h / div;
    while (ow > PJ_OUT_MAX_W || oh > PJ_OUT_MAX_H) {
        div++;
        ow = src_w / div;
        oh = src_h / div;
    }
    if (ow == 0) ow = 1;
    if (oh == 0) oh = 1;
    *out_w = ow;
    *out_h = oh;
}

static esp_err_t emit_scaled_gray(pj_ctx_t *ctx, uint32_t out_w,
                                  uint32_t out_h, uint8_t **gray_out) {
    uint8_t *out = heap_caps_malloc((size_t)out_w * out_h, MEM_PSRAM);
    if (!out) {
        return ESP_ERR_NO_MEM;
    }

    uint32_t stride = (uint32_t)ctx->blocks_w * 8u;
    uint8_t *strip = heap_caps_malloc((size_t)stride * 8u, MEM_PSRAM);
    uint32_t *acc_row = heap_caps_calloc(out_w, sizeof(uint32_t), MEM_PSRAM);
    uint16_t *cnt_row = heap_caps_calloc(out_w, sizeof(uint16_t), MEM_PSRAM);
    if (!strip || !acc_row || !cnt_row) {
        heap_caps_free(out);
        heap_caps_free(strip);
        heap_caps_free(acc_row);
        heap_caps_free(cnt_row);
        return ESP_ERR_NO_MEM;
    }

    const uint16_t *qt = ctx->qt[ctx->luma_tq];
    uint32_t cur_oy = 0;
    for (uint32_t by = 0; by * 8u < ctx->height; by++) {
        if ((by & 15u) == 0) {
            vTaskDelay(1);
        }
        for (uint32_t bx = 0; bx < ctx->blocks_w; bx++) {
            idct_block(ctx->idct_tbl,
                       ctx->coef +
                           ((size_t)by * ctx->blocks_w + bx) * 64u,
                       qt, strip + bx * 8u, stride);
        }
        for (uint32_t ry = 0; ry < 8u && by * 8u + ry < ctx->height; ry++) {
            uint32_t y = by * 8u + ry;
            const uint8_t *srow = strip + ry * stride;
            if (out_w == ctx->width && out_h == ctx->height) {
                memcpy(out + (size_t)y * out_w, srow, out_w);
                continue;
            }
            uint32_t oy = (uint32_t)((uint64_t)y * out_h / ctx->height);
            if (oy >= out_h) oy = out_h - 1;
            if (oy != cur_oy) {
                uint8_t *drow = out + (size_t)cur_oy * out_w;
                for (uint32_t ox = 0; ox < out_w; ox++) {
                    drow[ox] = cnt_row[ox]
                                   ? (uint8_t)(acc_row[ox] / cnt_row[ox])
                                   : 255;
                }
                while (cur_oy + 1 < oy) {
                    cur_oy++;
                    memcpy(out + (size_t)cur_oy * out_w, drow, out_w);
                }
                cur_oy = oy;
                memset(acc_row, 0, (size_t)out_w * sizeof(uint32_t));
                memset(cnt_row, 0, (size_t)out_w * sizeof(uint16_t));
            }
            for (uint32_t x = 0; x < ctx->width; x++) {
                uint32_t ox = (uint32_t)((uint64_t)x * out_w / ctx->width);
                if (ox >= out_w) ox = out_w - 1;
                acc_row[ox] += srow[x];
                cnt_row[ox]++;
            }
        }
    }
    if (out_w != ctx->width || out_h != ctx->height) {
        uint8_t *drow = out + (size_t)cur_oy * out_w;
        for (uint32_t ox = 0; ox < out_w; ox++) {
            drow[ox] =
                cnt_row[ox] ? (uint8_t)(acc_row[ox] / cnt_row[ox]) : 255;
        }
        while (cur_oy + 1 < out_h) {
            cur_oy++;
            memcpy(out + (size_t)cur_oy * out_w, drow, out_w);
        }
    }
    heap_caps_free(strip);
    heap_caps_free(acc_row);
    heap_caps_free(cnt_row);
    *gray_out = out;
    return ESP_OK;
}

esp_err_t prog_jpeg_decode_gray(const uint8_t *data, size_t len,
                                uint32_t target_w, uint32_t target_h,
                                bool prefer_ge, uint8_t **gray_out,
                                uint32_t *w_out, uint32_t *h_out) {
    if (!data || len < 4 || !gray_out || !w_out || !h_out) {
        return ESP_ERR_INVALID_ARG;
    }
    *gray_out = NULL;
    *w_out = *h_out = 0;

    pj_ctx_t *ctx = heap_caps_calloc(1, sizeof(pj_ctx_t), MEM_PSRAM);
    if (!ctx) {
        return ESP_ERR_NO_MEM;
    }
    idct_table_init(ctx->idct_tbl);

    esp_err_t err = parse_and_decode(ctx, data, len);
    if (err == ESP_OK) {
        if (ctx->dc_only) {
            *w_out = ctx->blocks_w;
            *h_out = ctx->blocks_h;
            *gray_out = ctx->dc_img;
            ctx->dc_img = NULL;
        } else {
            uint32_t ow = 0, oh = 0;
            choose_output_dims(ctx->width, ctx->height, target_w, target_h,
                               prefer_ge, &ow, &oh);
            err = emit_scaled_gray(ctx, ow, oh, gray_out);
            if (err == ESP_OK) {
                *w_out = ow;
                *h_out = oh;
            }
        }
    }

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "bia JPEG progressive: giai ma OK %ux%u -> %lux%lu (%s)",
                 ctx->width, ctx->height, (unsigned long)*w_out,
                 (unsigned long)*h_out,
                 ctx->dc_only ? "DC-only 1/8" : "full IDCT");
    } else {
        ESP_LOGE(TAG, "bia JPEG progressive: loi %s", esp_err_to_name(err));
    }

    heap_caps_free(ctx->coef);
    heap_caps_free(ctx->dc_img);
    heap_caps_free(ctx);
    return err;
}
