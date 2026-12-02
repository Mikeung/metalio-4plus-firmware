// png_gray.c — xem png_gray.h. Viết mới cho dự án (định dạng PNG theo
// RFC 2083; thuật toán unfilter Paeth là công thức chuẩn của spec).
#include "png_gray.h"

#include <stdbool.h>
#include <string.h>

#define PNG_MAX_DIM 8192u
#define PNG_MAX_PIXELS (16u * 1024u * 1024u)
#define PNG_MAX_RAW (64u * 1024u * 1024u)

static uint32_t rd32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

const char *png_err_name(png_err_t err) {
    switch (err) {
        case PNG_OK: return "PNG_OK";
        case PNG_ERR_ARG: return "PNG_ERR_ARG";
        case PNG_ERR_FORMAT: return "PNG_ERR_FORMAT";
        case PNG_ERR_INTERLACED: return "PNG_ERR_INTERLACED";
        case PNG_ERR_UNSUPPORTED: return "PNG_ERR_UNSUPPORTED";
        case PNG_ERR_TOO_BIG: return "PNG_ERR_TOO_BIG";
        case PNG_ERR_INFLATE: return "PNG_ERR_INFLATE";
        case PNG_ERR_NOMEM: return "PNG_ERR_NOMEM";
        default: return "PNG_ERR_?";
    }
}

void png_gray_release(png_gray_t *img, png_free_fn free_fn, void *alloc_ctx) {
    if (!img) {
        return;
    }
    if (img->gray) {
        free_fn(alloc_ctx, img->gray);
    }
    img->gray = NULL;
    img->w = img->h = 0;
}

static int channels_of(int color_type) {
    switch (color_type) {
        case 0: return 1;
        case 2: return 3;
        case 3: return 1;
        case 4: return 2;
        case 6: return 4;
        default: return 0;
    }
}

static int paeth(int a, int b, int c) {
    int p = a + b - c;
    int pa = p > a ? p - a : a - p;
    int pb = p > b ? p - b : b - p;
    int pc = p > c ? p - c : c - p;
    if (pa <= pb && pa <= pc) {
        return a;
    }
    if (pb <= pc) {
        return b;
    }
    return c;
}

png_err_t png_decode_gray(const uint8_t *data, size_t len,
                          png_inflate_fn inflate, void *inflate_ctx,
                          png_alloc_fn alloc, png_free_fn free_fn,
                          void *alloc_ctx, png_gray_t *out) {
    if (!data || !inflate || !alloc || !free_fn || !out) {
        return PNG_ERR_ARG;
    }
    out->gray = NULL;
    out->w = out->h = 0;
    static const uint8_t SIG[8] = {137, 80, 78, 71, 13, 10, 26, 10};
    if (len < 8 || memcmp(data, SIG, 8) != 0) {
        return PNG_ERR_FORMAT;
    }

    uint32_t w = 0, h = 0;
    int bit_depth = 0, color_type = -1, interlace = 0;
    uint8_t palette[256 * 3];
    int palette_n = 0;
    size_t idat_total = 0;
    bool have_ihdr = false, have_iend = false;

    /* Luot 1: doc IHDR/PLTE, cong don kich thuoc IDAT. */
    size_t pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = rd32(data + pos);
        const uint8_t *ctype = data + pos + 4;
        const uint8_t *cdata = data + pos + 8;
        if ((size_t)clen > len || pos + 12 + (size_t)clen > len) {
            return PNG_ERR_FORMAT;
        }
        if (memcmp(ctype, "IHDR", 4) == 0 && clen >= 13) {
            w = rd32(cdata);
            h = rd32(cdata + 4);
            bit_depth = cdata[8];
            color_type = cdata[9];
            interlace = cdata[12];
            have_ihdr = true;
        } else if (memcmp(ctype, "PLTE", 4) == 0) {
            if (clen > sizeof(palette)) {
                return PNG_ERR_FORMAT;
            }
            memcpy(palette, cdata, clen);
            palette_n = (int)(clen / 3);
        } else if (memcmp(ctype, "IDAT", 4) == 0) {
            idat_total += clen;
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            have_iend = true;
            break;
        }
        pos += 12 + (size_t)clen;
    }
    if (!have_ihdr || !have_iend || idat_total == 0) {
        return PNG_ERR_FORMAT;
    }
    if (interlace != 0) {
        return PNG_ERR_INTERLACED;
    }
    int channels = channels_of(color_type);
    if (channels == 0) {
        return PNG_ERR_UNSUPPORTED;
    }
    if (!(bit_depth == 1 || bit_depth == 2 || bit_depth == 4 ||
          bit_depth == 8 || bit_depth == 16)) {
        return PNG_ERR_UNSUPPORTED;
    }
    if (color_type == 3 && bit_depth == 16) {
        return PNG_ERR_UNSUPPORTED;
    }
    if ((color_type == 2 || color_type == 4 || color_type == 6) &&
        !(bit_depth == 8 || bit_depth == 16)) {
        return PNG_ERR_UNSUPPORTED;
    }
    if (w == 0 || h == 0 || w > PNG_MAX_DIM || h > PNG_MAX_DIM ||
        (uint64_t)w * h > PNG_MAX_PIXELS) {
        return PNG_ERR_TOO_BIG;
    }

    size_t row_bits = (size_t)w * (size_t)channels * (size_t)bit_depth;
    size_t row_bytes = (row_bits + 7) / 8;
    uint64_t raw_total64 = (uint64_t)h * (row_bytes + 1);
    if (raw_total64 > PNG_MAX_RAW) {
        return PNG_ERR_TOO_BIG;
    }
    size_t raw_total = (size_t)raw_total64;

    uint8_t *idat = alloc(alloc_ctx, idat_total);
    if (!idat) {
        return PNG_ERR_NOMEM;
    }
    uint8_t *raw = alloc(alloc_ctx, raw_total);
    if (!raw) {
        free_fn(alloc_ctx, idat);
        return PNG_ERR_NOMEM;
    }
    /* Luot 2: gom IDAT. */
    size_t off = 0;
    pos = 8;
    while (pos + 12 <= len) {
        uint32_t clen = rd32(data + pos);
        const uint8_t *ctype = data + pos + 4;
        if (memcmp(ctype, "IDAT", 4) == 0) {
            memcpy(idat + off, data + pos + 8, clen);
            off += clen;
        } else if (memcmp(ctype, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + (size_t)clen;
    }
    int ir = inflate(inflate_ctx, idat, idat_total, raw, raw_total);
    free_fn(alloc_ctx, idat);
    if (ir != 0) {
        free_fn(alloc_ctx, raw);
        return PNG_ERR_INFLATE;
    }

    uint8_t *gray = alloc(alloc_ctx, (size_t)w * h);
    if (!gray) {
        free_fn(alloc_ctx, raw);
        return PNG_ERR_NOMEM;
    }

    /* Unfilter tai cho tren raw, roi chuyen tung pixel sang xam 8-bit.
     * filter bpp: so byte cua 1 pixel day du, toi thieu 1. */
    size_t fbpp = ((size_t)channels * (size_t)bit_depth + 7) / 8;
    if (fbpp == 0) {
        fbpp = 1;
    }
    for (uint32_t y = 0; y < h; y++) {
        uint8_t *row = raw + (size_t)y * (row_bytes + 1) + 1;
        uint8_t *prev = y ? row - (row_bytes + 1) : NULL;
        int filter = row[-1];
        switch (filter) {
            case 0:
                break;
            case 1: /* Sub */
                for (size_t i = fbpp; i < row_bytes; i++) {
                    row[i] = (uint8_t)(row[i] + row[i - fbpp]);
                }
                break;
            case 2: /* Up */
                if (prev) {
                    for (size_t i = 0; i < row_bytes; i++) {
                        row[i] = (uint8_t)(row[i] + prev[i]);
                    }
                }
                break;
            case 3: /* Average */
                for (size_t i = 0; i < row_bytes; i++) {
                    int a = i >= fbpp ? row[i - fbpp] : 0;
                    int b = prev ? prev[i] : 0;
                    row[i] = (uint8_t)(row[i] + (a + b) / 2);
                }
                break;
            case 4: /* Paeth */
                for (size_t i = 0; i < row_bytes; i++) {
                    int a = i >= fbpp ? row[i - fbpp] : 0;
                    int b = prev ? prev[i] : 0;
                    int c = (prev && i >= fbpp) ? prev[i - fbpp] : 0;
                    row[i] = (uint8_t)(row[i] + paeth(a, b, c));
                }
                break;
            default:
                free_fn(alloc_ctx, raw);
                free_fn(alloc_ctx, gray);
                return PNG_ERR_FORMAT;
        }

        /* Chuyen doi pixel -> xam 8-bit. */
        uint8_t *grow = gray + (size_t)y * w;
        if (bit_depth == 8 || bit_depth == 16) {
            int step = channels * (bit_depth / 8);
            int comp = bit_depth / 8; /* byte/kenh */
            for (uint32_t x = 0; x < w; x++) {
                const uint8_t *px = row + (size_t)x * step;
                int r, g, b, a = 255;
                if (color_type == 0 || color_type == 4) {
                    r = g = b = px[0];
                    if (color_type == 4) {
                        a = px[comp];
                    }
                } else {
                    r = px[0];
                    g = px[comp];
                    b = px[2 * comp];
                    if (color_type == 6) {
                        a = px[3 * comp];
                    }
                }
                int lum = (r * 77 + g * 150 + b * 29) >> 8;
                if (a < 255) {
                    lum = (lum * a + 255 * (255 - a)) / 255;
                }
                grow[x] = (uint8_t)lum;
            }
        } else {
            /* bit_depth 1/2/4: chi color type 0 (xam) hoac 3 (palette) */
            int per_byte = 8 / bit_depth;
            uint32_t mask = (1u << bit_depth) - 1u;
            for (uint32_t x = 0; x < w; x++) {
                int idx_in_byte = (int)(x % (uint32_t)per_byte);
                int shift = 8 - bit_depth * (idx_in_byte + 1);
                uint32_t v = (row[x / (uint32_t)per_byte] >> shift) & mask;
                if (color_type == 3) {
                    if ((int)v >= palette_n) {
                        grow[x] = 255;
                    } else {
                        int r = palette[v * 3], g = palette[v * 3 + 1],
                            b = palette[v * 3 + 2];
                        grow[x] = (uint8_t)((r * 77 + g * 150 + b * 29) >> 8);
                    }
                } else {
                    /* xam thieu bit: nhan rong ve 8-bit */
                    uint32_t maxv = mask;
                    grow[x] = (uint8_t)((v * 255) / maxv);
                }
            }
        }
    }
    free_fn(alloc_ctx, raw);
    out->gray = gray;
    out->w = w;
    out->h = h;
    return PNG_OK;
}
