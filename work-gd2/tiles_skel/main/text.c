// text.c — xem text.h. Thuần C, không phụ thuộc nền tảng.
#include "text.h"

#include <stddef.h>
#include <string.h>

uint32_t text_utf8_next(const char **p) {
    const uint8_t *s = (const uint8_t *)*p;
    if (*s == 0) {
        return 0;
    }
    uint32_t cp;
    int extra;
    if (*s < 0x80) {
        cp = *s;
        extra = 0;
    } else if ((*s & 0xE0) == 0xC0) {
        cp = *s & 0x1F;
        extra = 1;
    } else if ((*s & 0xF0) == 0xE0) {
        cp = *s & 0x0F;
        extra = 2;
    } else if ((*s & 0xF8) == 0xF0) {
        cp = *s & 0x07;
        extra = 3;
    } else {
        *p += 1;  // byte lỗi: bỏ qua
        return 0xFFFD;
    }
    for (int i = 1; i <= extra; i++) {
        if ((s[i] & 0xC0) != 0x80) {
            *p += 1;
            return 0xFFFD;
        }
        cp = (cp << 6) | (s[i] & 0x3F);
    }
    *p += extra + 1;
    return cp;
}

const EpdGlyph *text_get_glyph(const EpdFont *font, uint32_t code_point) {
    // Bám epd_get_glyph (font.c của epdiy): các khoảng đã sắp tăng dần.
    for (uint32_t i = 0; i < font->interval_count; i++) {
        const EpdUnicodeInterval *iv = &font->intervals[i];
        if (code_point >= iv->first && code_point <= iv->last) {
            return &font->glyph[iv->offset + (code_point - iv->first)];
        }
        if (code_point < iv->first) {
            return NULL;
        }
    }
    return NULL;
}

static const EpdGlyph *glyph_or_fallback(const EpdFont *font, uint32_t cp) {
    const EpdGlyph *g = text_get_glyph(font, cp);
    if (!g) {
        if (text_is_combining_mark(cp)) {
            return NULL;
        }
        g = text_get_glyph(font, 0x3F);  // '?'
    }
    return g;
}

int text_width_tracked(const EpdFont *font, const char *str, int tracking) {
    int w = 0;
    const char *p = str;
    uint32_t cp;
    while ((cp = text_utf8_next(&p)) != 0) {
        const EpdGlyph *g = glyph_or_fallback(font, cp);
        if (g) {
            w += g->advance_x + tracking;
        }
    }
    return w;
}

int text_width(const EpdFont *font, const char *str) {
    return text_width_tracked(font, str, 0);
}

static void text_draw_impl(fb_t *fb, const EpdFont *font, int x, int baseline_y,
                           const char *str, uint8_t fg, uint8_t bg,
                           int draw_bg, int tracking) {
    // LUT trộn màu như draw_char của epdiy (fg/bg ở thang 0..15).
    uint8_t lut[16];
    for (int c = 0; c < 16; c++) {
        int v = (int)bg + c * ((int)fg - (int)bg) / 15;
        if (v < 0) v = 0;
        if (v > 15) v = 15;
        lut[c] = (uint8_t)v;
    }

    int cursor_x = x;
    const char *p = str;
    uint32_t cp;
    while ((cp = text_utf8_next(&p)) != 0) {
        const EpdGlyph *g = glyph_or_fallback(font, cp);
        if (!g) {
            continue;
        }
        if (!font->compressed && g->width > 0 && g->height > 0) {
            const uint8_t *bitmap = &font->bitmap[g->data_offset];
            int byte_width = g->width / 2 + g->width % 2;
            for (int gy = 0; gy < g->height; gy++) {
                int yy = baseline_y - g->top + gy;
                for (int gx = 0; gx < g->width; gx++) {
                    uint8_t bm = bitmap[gy * byte_width + gx / 2];
                    bm = (gx & 1) ? (uint8_t)(bm >> 4) : (uint8_t)(bm & 0x0F);
                    if (draw_bg || bm) {
                        fb_set_pixel(fb, cursor_x + g->left + gx, yy, lut[bm]);
                    }
                }
            }
        }
        cursor_x += g->advance_x + tracking;
    }
}

void text_draw(fb_t *fb, const EpdFont *font, int x, int baseline_y, const char *str,
               uint8_t fg, uint8_t bg, int draw_bg) {
    text_draw_impl(fb, font, x, baseline_y, str, fg, bg, draw_bg, 0);
}

void text_draw_tracked(fb_t *fb, const EpdFont *font, int x, int baseline_y,
                       const char *str, uint8_t fg, uint8_t bg, int draw_bg,
                       int tracking) {
    text_draw_impl(fb, font, x, baseline_y, str, fg, bg, draw_bg, tracking);
}

void text_draw_top(fb_t *fb, const EpdFont *font, int x, int top, const char *str,
                   uint8_t fg, uint8_t bg, int draw_bg) {
    text_draw(fb, font, x, top + font->ascender, str, fg, bg, draw_bg);
}

void text_draw_centered(fb_t *fb, const EpdFont *font, int cx, int top, const char *str,
                        uint8_t fg, uint8_t bg, int draw_bg) {
    text_draw_top(fb, font, cx - text_width(font, str) / 2, top, str, fg, bg, draw_bg);
}

void text_draw_right(fb_t *fb, const EpdFont *font, int right, int top, const char *str,
                     uint8_t fg, uint8_t bg, int draw_bg) {
    text_draw_top(fb, font, right - text_width(font, str), top, str, fg, bg, draw_bg);
}

void text_truncate(const EpdFont *font, const char *in, char *out, size_t out_size,
                   int max_width) {
    if (out_size == 0) {
        return;
    }
    if (text_width(font, in) <= max_width) {
        size_t n = 0;
        while (in[n] && n + 1 < out_size) {
            out[n] = in[n];
            n++;
        }
        out[n] = '\0';
        return;
    }
    // Chừa chỗ cho "…" (U+2026, có trong cả 3 font).
    const EpdGlyph *ge = text_get_glyph(font, 0x2026);
    int ew = ge ? ge->advance_x : 0;
    int budget = max_width - ew;
    if (budget < 0) {
        budget = 0;
    }
    size_t n = 0;
    int w = 0;
    const char *p = in;
    while (*p) {
        const char *save = p;
        uint32_t cp = text_utf8_next(&p);
        if (cp == 0) {
            break;
        }
        const EpdGlyph *g = glyph_or_fallback(font, cp);
        int cw = g ? g->advance_x : 0;
        size_t clen = (size_t)(p - save);
        if (w + cw > budget || n + clen + 4 > out_size) {
            break;  // +4: "…" chiếm 3 byte + NUL
        }
        for (size_t i = 0; i < clen; i++) {
            out[n++] = save[i];
        }
        w += cw;
    }
    // Thêm "…" dạng byte UTF-8 trực tiếp (E2 80 A6).
    if (n + 4 <= out_size) {
        out[n++] = (char)0xE2;
        out[n++] = (char)0x80;
        out[n++] = (char)0xA6;
    }
    out[n] = '\0';
}

#include "fonts.h"

int text_draw_wrapped(fb_t *fb, const EpdFont *font, int x, int top,
                      int max_width, int step_y, int max_lines,
                      const char *str, uint8_t fg, uint8_t bg) {
    if (!font || !str || !*str || max_width <= 0) {
        return top;
    }
    if (step_y <= 0) {
        step_y = font->advance_y;
    }
    const char *p = str;
    int lines = 0;
    int y = top;
    while (*p) {
        if (max_lines > 0 && lines + 1 == max_lines) {
            char line[256];
            text_truncate(font, p, line, sizeof(line), max_width);
            if (fb) {
                text_draw_top(fb, font, x, y, line, fg, bg, 0);
            }
            y += step_y;
            break;
        }
        char line[256];
        const char *q = p;
        const char *last_space = NULL;
        int w = 0;
        bool hit_nl = false;
        while (*q) {
            const char *cur = q;
            uint32_t cp = text_utf8_next(&q);
            if (cp == 0) {
                break;
            }
            if (cp == '\n') {
                q = cur;
                hit_nl = true;
                break;
            }
            const EpdGlyph *g = glyph_or_fallback(font, cp);
            int cw = g ? g->advance_x : 0;
            if (cur > p &&
                (w + cw > max_width || (size_t)(q - p) >= sizeof(line))) {
                q = (last_space && last_space > p) ? last_space : cur;
                break;
            }
            w += cw;
            if (cp == ' ') {
                last_space = cur;
            }
        }
        size_t len = (size_t)(q - p);
        if (len >= sizeof(line)) {
            len = sizeof(line) - 1;
        }
        memcpy(line, p, len);
        line[len] = '\0';
        if (fb && line[0]) {
            text_draw_top(fb, font, x, y, line, fg, bg, 0);
        }
        y += step_y;
        lines++;
        p = q;
        if (hit_nl && *p == '\n') {
            p++;
        } else {
            while (*p == ' ') {
                p++;
            }
        }
    }
    return y;
}

void text_draw_in_box_pad(fb_t *fb, int x, int y, int w, int h, int pad,
                          const char *label, uint8_t fg, uint8_t bg) {
    int maxw = w - 2 * pad;
    if (maxw < 8) {
        maxw = 8;
    }
    const int cx = x + w / 2;
    const EpdFont *big = &vi_bold_17, *small = &vi_regular_14;
    if (text_width(big, label) <= maxw) {
        text_draw_centered(fb, big, cx, y + (h - big->advance_y) / 2, label,
                           fg, bg, 0);
        return;
    }
    if (text_width(small, label) <= maxw) {
        text_draw_centered(fb, small, cx, y + (h - small->advance_y) / 2,
                           label, fg, bg, 0);
        return;
    }
    /* Hai dòng: chọn dấu cách cho dòng dài hơn ngắn nhất mà cả hai vừa. */
    char a[96], b[96];
    size_t n = strlen(label);
    int best = -1, best_w = 1 << 30;
    if (n < sizeof(a) && h >= 2 * small->advance_y) {
        for (size_t i = 1; i + 1 < n; i++) {
            if (label[i] != ' ') continue;
            memcpy(a, label, i); a[i] = '\0';
            strcpy(b, label + i + 1);
            int wa = text_width(small, a), wb = text_width(small, b);
            int m = wa > wb ? wa : wb;
            if (wa <= maxw && wb <= maxw && m < best_w) {
                best_w = m;
                best = (int)i;
            }
        }
    }
    if (best > 0) {
        memcpy(a, label, best); a[best] = '\0';
        strcpy(b, label + best + 1);
        int top = y + (h - 2 * small->advance_y) / 2;
        text_draw_centered(fb, small, cx, top, a, fg, bg, 0);
        text_draw_centered(fb, small, cx, top + small->advance_y, b, fg, bg, 0);
        return;
    }
    char out[96];
    text_truncate(small, label, out, sizeof(out), maxw);
    text_draw_centered(fb, small, cx, y + (h - small->advance_y) / 2, out, fg,
                       bg, 0);
}

void text_draw_in_box(fb_t *fb, int x, int y, int w, int h, const char *label,
                      uint8_t fg, uint8_t bg) {
    text_draw_in_box_pad(fb, x, y, w, h, 12, label, fg, bg);
}

int text_draw_2lines(fb_t *fb, const EpdFont *font, int x, int top,
                     int max_width, const char *str, uint8_t fg, uint8_t bg) {
    if (!str || !str[0]) {
        return 0;
    }
    char l1[128], rest[128];
    size_t n = strlen(str), cut = n;
    if (text_width(font, str) > max_width) {
        cut = 0;
        for (size_t i = 1; i <= n && i < sizeof(l1); i++) {
            if (i == n || str[i] == ' ') {
                memcpy(l1, str, i);
                l1[i] = '\0';
                if (text_width(font, l1) > max_width) {
                    break;
                }
                cut = i;
            }
        }
        if (cut == 0) {
            text_truncate(font, str, l1, sizeof(l1), max_width);
            text_draw_top(fb, font, x, top, l1, fg, bg, 0);
            return 1;
        }
    }
    if (cut >= sizeof(l1)) {
        cut = sizeof(l1) - 1;
    }
    memcpy(l1, str, cut);
    l1[cut] = '\0';
    text_draw_top(fb, font, x, top, l1, fg, bg, 0);
    const char *r2 = str + cut;
    while (*r2 == ' ') {
        r2++;
    }
    if (!*r2) {
        return 1;
    }
    text_truncate(font, r2, rest, sizeof(rest), max_width);
    text_draw_top(fb, font, x, top + (int)font->advance_y, rest, fg, bg, 0);
    return 2;
}

/* ------------------------------------------------------------------ */
/* Ghep NFC tai cho cho tieng Viet (port tu CrossPoint Reader - MIT)  */
/*                                                                    */
/* Nguon: lib/Utf8/Utf8.cpp (utf8ComposeNfcInPlace, utf8NextCodepoint)*/
/*        va lib/Utf8/Utf8ComposeTable.h                             */
/* Copyright (c) 2025 CrossPoint Reader organization (MIT License)    */
/* Bang ghep loc theo du lieu Unicode (Unicode License V3,            */
/* Copyright (c) 1991-2026 Unicode, Inc.) chi giu cac cap cho nguyen  */
/* am tieng Viet (A/E/I/O/U/Y + dau thanh + dau mu/moc/trang).        */
/* ------------------------------------------------------------------ */
typedef struct {
    uint16_t base;
    uint16_t mark;
    uint16_t composed;
} vn_compose_entry_t;

/* Sap tang dan theo (base, mark) de tim nhi phan. */
static const vn_compose_entry_t VN_COMPOSE_TABLE[] = {
    {0x0041, 0x0300, 0x00C0}, {0x0041, 0x0301, 0x00C1}, {0x0041, 0x0302, 0x00C2}, {0x0041, 0x0303, 0x00C3},
    {0x0041, 0x0306, 0x0102}, {0x0041, 0x0309, 0x1EA2}, {0x0041, 0x0323, 0x1EA0}, {0x0045, 0x0300, 0x00C8},
    {0x0045, 0x0301, 0x00C9}, {0x0045, 0x0302, 0x00CA}, {0x0045, 0x0303, 0x1EBC}, {0x0045, 0x0309, 0x1EBA},
    {0x0045, 0x0323, 0x1EB8}, {0x0049, 0x0300, 0x00CC}, {0x0049, 0x0301, 0x00CD}, {0x0049, 0x0303, 0x0128},
    {0x0049, 0x0309, 0x1EC8}, {0x0049, 0x0323, 0x1ECA}, {0x004F, 0x0300, 0x00D2}, {0x004F, 0x0301, 0x00D3},
    {0x004F, 0x0302, 0x00D4}, {0x004F, 0x0303, 0x00D5}, {0x004F, 0x0309, 0x1ECE}, {0x004F, 0x031B, 0x01A0},
    {0x004F, 0x0323, 0x1ECC}, {0x0055, 0x0300, 0x00D9}, {0x0055, 0x0301, 0x00DA}, {0x0055, 0x0303, 0x0168},
    {0x0055, 0x0309, 0x1EE6}, {0x0055, 0x031B, 0x01AF}, {0x0055, 0x0323, 0x1EE4}, {0x0059, 0x0300, 0x1EF2},
    {0x0059, 0x0301, 0x00DD}, {0x0059, 0x0303, 0x1EF8}, {0x0059, 0x0309, 0x1EF6}, {0x0059, 0x0323, 0x1EF4},
    {0x0061, 0x0300, 0x00E0}, {0x0061, 0x0301, 0x00E1}, {0x0061, 0x0302, 0x00E2}, {0x0061, 0x0303, 0x00E3},
    {0x0061, 0x0306, 0x0103}, {0x0061, 0x0309, 0x1EA3}, {0x0061, 0x0323, 0x1EA1}, {0x0065, 0x0300, 0x00E8},
    {0x0065, 0x0301, 0x00E9}, {0x0065, 0x0302, 0x00EA}, {0x0065, 0x0303, 0x1EBD}, {0x0065, 0x0309, 0x1EBB},
    {0x0065, 0x0323, 0x1EB9}, {0x0069, 0x0300, 0x00EC}, {0x0069, 0x0301, 0x00ED}, {0x0069, 0x0303, 0x0129},
    {0x0069, 0x0309, 0x1EC9}, {0x0069, 0x0323, 0x1ECB}, {0x006F, 0x0300, 0x00F2}, {0x006F, 0x0301, 0x00F3},
    {0x006F, 0x0302, 0x00F4}, {0x006F, 0x0303, 0x00F5}, {0x006F, 0x0309, 0x1ECF}, {0x006F, 0x031B, 0x01A1},
    {0x006F, 0x0323, 0x1ECD}, {0x0075, 0x0300, 0x00F9}, {0x0075, 0x0301, 0x00FA}, {0x0075, 0x0303, 0x0169},
    {0x0075, 0x0309, 0x1EE7}, {0x0075, 0x031B, 0x01B0}, {0x0075, 0x0323, 0x1EE5}, {0x0079, 0x0300, 0x1EF3},
    {0x0079, 0x0301, 0x00FD}, {0x0079, 0x0303, 0x1EF9}, {0x0079, 0x0309, 0x1EF7}, {0x0079, 0x0323, 0x1EF5},
    {0x00C2, 0x0300, 0x1EA6}, {0x00C2, 0x0301, 0x1EA4}, {0x00C2, 0x0303, 0x1EAA}, {0x00C2, 0x0309, 0x1EA8},
    {0x00C2, 0x0323, 0x1EAC}, {0x00CA, 0x0300, 0x1EC0}, {0x00CA, 0x0301, 0x1EBE}, {0x00CA, 0x0303, 0x1EC4},
    {0x00CA, 0x0309, 0x1EC2}, {0x00CA, 0x0323, 0x1EC6}, {0x00D2, 0x031B, 0x1EDC}, {0x00D3, 0x031B, 0x1EDA},
    {0x00D4, 0x0300, 0x1ED2}, {0x00D4, 0x0301, 0x1ED0}, {0x00D4, 0x0303, 0x1ED6}, {0x00D4, 0x0309, 0x1ED4},
    {0x00D4, 0x0323, 0x1ED8}, {0x00D5, 0x031B, 0x1EE0}, {0x00D9, 0x031B, 0x1EEA}, {0x00DA, 0x031B, 0x1EE8},
    {0x00E2, 0x0300, 0x1EA7}, {0x00E2, 0x0301, 0x1EA5}, {0x00E2, 0x0303, 0x1EAB}, {0x00E2, 0x0309, 0x1EA9},
    {0x00E2, 0x0323, 0x1EAD}, {0x00EA, 0x0300, 0x1EC1}, {0x00EA, 0x0301, 0x1EBF}, {0x00EA, 0x0303, 0x1EC5},
    {0x00EA, 0x0309, 0x1EC3}, {0x00EA, 0x0323, 0x1EC7}, {0x00F2, 0x031B, 0x1EDD}, {0x00F3, 0x031B, 0x1EDB},
    {0x00F4, 0x0300, 0x1ED3}, {0x00F4, 0x0301, 0x1ED1}, {0x00F4, 0x0303, 0x1ED7}, {0x00F4, 0x0309, 0x1ED5},
    {0x00F4, 0x0323, 0x1ED9}, {0x00F5, 0x031B, 0x1EE1}, {0x00F9, 0x031B, 0x1EEB}, {0x00FA, 0x031B, 0x1EE9},
    {0x0102, 0x0300, 0x1EB0}, {0x0102, 0x0301, 0x1EAE}, {0x0102, 0x0303, 0x1EB4}, {0x0102, 0x0309, 0x1EB2},
    {0x0102, 0x0323, 0x1EB6}, {0x0103, 0x0300, 0x1EB1}, {0x0103, 0x0301, 0x1EAF}, {0x0103, 0x0303, 0x1EB5},
    {0x0103, 0x0309, 0x1EB3}, {0x0103, 0x0323, 0x1EB7}, {0x0168, 0x031B, 0x1EEE}, {0x0169, 0x031B, 0x1EEF},
    {0x01A0, 0x0300, 0x1EDC}, {0x01A0, 0x0301, 0x1EDA}, {0x01A0, 0x0303, 0x1EE0}, {0x01A0, 0x0309, 0x1EDE},
    {0x01A0, 0x0323, 0x1EE2}, {0x01A1, 0x0300, 0x1EDD}, {0x01A1, 0x0301, 0x1EDB}, {0x01A1, 0x0303, 0x1EE1},
    {0x01A1, 0x0309, 0x1EDF}, {0x01A1, 0x0323, 0x1EE3}, {0x01AF, 0x0300, 0x1EEA}, {0x01AF, 0x0301, 0x1EE8},
    {0x01AF, 0x0303, 0x1EEE}, {0x01AF, 0x0309, 0x1EEC}, {0x01AF, 0x0323, 0x1EF0}, {0x01B0, 0x0300, 0x1EEB},
    {0x01B0, 0x0301, 0x1EE9}, {0x01B0, 0x0303, 0x1EEF}, {0x01B0, 0x0309, 0x1EED}, {0x01B0, 0x0323, 0x1EF1},
    {0x1EA0, 0x0302, 0x1EAC}, {0x1EA0, 0x0306, 0x1EB6}, {0x1EA1, 0x0302, 0x1EAD}, {0x1EA1, 0x0306, 0x1EB7},
    {0x1EB8, 0x0302, 0x1EC6}, {0x1EB9, 0x0302, 0x1EC7}, {0x1ECC, 0x0302, 0x1ED8}, {0x1ECC, 0x031B, 0x1EE2},
    {0x1ECD, 0x0302, 0x1ED9}, {0x1ECD, 0x031B, 0x1EE3}, {0x1ECE, 0x031B, 0x1EDE}, {0x1ECF, 0x031B, 0x1EDF},
    {0x1EE4, 0x031B, 0x1EF0}, {0x1EE5, 0x031B, 0x1EF1}, {0x1EE6, 0x031B, 0x1EEC}, {0x1EE7, 0x031B, 0x1EED},
};

static uint32_t vn_compose_pair(uint32_t base, uint32_t mark) {
    if (!text_is_combining_mark(mark) || base > 0xFFFFu || mark > 0xFFFFu) {
        return 0;
    }
    int lo = 0;
    int hi = (int)(sizeof(VN_COMPOSE_TABLE) / sizeof(VN_COMPOSE_TABLE[0])) - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        const vn_compose_entry_t *e = &VN_COMPOSE_TABLE[mid];
        if (e->base < base || (e->base == base && e->mark < mark)) {
            lo = mid + 1;
        } else if (e->base > base || (e->base == base && e->mark > mark)) {
            hi = mid - 1;
        } else {
            return e->composed;
        }
    }
    return 0;
}

static int utf8_cp_len(uint8_t c) {
    if (c < 0x80) return 1;
    if ((c >> 5) == 0x6) return 2;
    if ((c >> 4) == 0xE) return 3;
    if ((c >> 3) == 0x1E) return 4;
    return 1;
}

static uint32_t utf8_next_cp(const uint8_t **p) {
    if (**p == 0) {
        return 0;
    }
    const uint8_t lead = **p;
    const int bytes = utf8_cp_len(lead);
    const uint8_t *chr = *p;
    if (bytes == 1 && lead >= 0x80) {
        (*p)++;
        return 0xFFFD;
    }
    if (bytes == 1) {
        (*p)++;
        return chr[0];
    }
    for (int i = 1; i < bytes; i++) {
        if ((chr[i] & 0xC0) != 0x80) {
            *p += i;
            return 0xFFFD;
        }
    }
    uint32_t cp = (uint32_t)(chr[0] & ((1u << (7 - bytes)) - 1u));
    for (int i = 1; i < bytes; i++) {
        cp = (cp << 6) | (chr[i] & 0x3F);
    }
    bool overlong = (bytes == 2 && cp < 0x80) ||
                    (bytes == 3 && cp < 0x800) ||
                    (bytes == 4 && cp < 0x10000);
    bool surrogate = (cp >= 0xD800 && cp <= 0xDFFF);
    if (overlong || surrogate || cp > 0x10FFFF) {
        (*p)++;
        return 0xFFFD;
    }
    *p += bytes;
    return cp;
}

void text_utf8_compose_nfc_in_place(char *buf) {
    if (!buf) {
        return;
    }
    /* Duong nhanh: moi dau trong VN_COMPOSE_TABLE thuoc U+0300..U+0323
     * nen trong UTF-8 luon co byte dau 0xCC. */
    bool has_mark = false;
    for (const uint8_t *q = (const uint8_t *)buf; *q; q++) {
        if (*q == 0xCC) {
            has_mark = true;
            break;
        }
    }
    if (!has_mark) {
        return;
    }

    const uint8_t *read = (const uint8_t *)buf;
    char *write = buf;
    char *base_start = buf;
    uint32_t base = 0;
    while (*read) {
        const uint8_t *start = read;
        uint32_t cp = utf8_next_cp(&read);
        uint32_t composed = vn_compose_pair(base, cp);
        if (composed) {
            /* Moi ky tu sau ghep deu thuoc BMP (2 hoac 3 byte) va ngan
             * hon hoac bang cap byte da doc, nen write khong vuot read. */
            write = base_start;
            if (composed < 0x800) {
                *write++ = (char)(0xC0 | (composed >> 6));
            } else {
                *write++ = (char)(0xE0 | (composed >> 12));
                *write++ = (char)(0x80 | ((composed >> 6) & 0x3F));
            }
            *write++ = (char)(0x80 | (composed & 0x3F));
            base = composed;
        } else {
            base_start = write;
            size_t len = (size_t)(read - start);
            memmove(write, start, len);
            write += len;
            base = text_is_combining_mark(cp) ? 0 : cp;
        }
    }
    *write = '\0';
}
