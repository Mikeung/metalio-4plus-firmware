// fb.c — xem fb.h. Thuần C, không phụ thuộc nền tảng.
#include "fb.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

void fb_init(fb_t *fb, uint8_t *buffer) {
    fb->data = buffer;
    fb->w = FB_W;
    fb->h = FB_H;
}

uint32_t fb_buffer_size(const fb_t *fb) {
    return (uint32_t)(fb->w * fb->h / 2);
}

void fb_clear(fb_t *fb, uint8_t gray) {
    uint8_t pair = (uint8_t)((gray & 0x0F) | ((gray & 0x0F) << 4));
    memset(fb->data, pair, fb_buffer_size(fb));
}

void fb_set_pixel(fb_t *fb, int x, int y, uint8_t gray) {
    if (x < 0 || x >= fb->w || y < 0 || y >= fb->h) {
        return;
    }
    uint8_t *p = &fb->data[y * fb->w / 2 + x / 2];
    if (x & 1) {
        *p = (uint8_t)((*p & 0x0F) | ((gray & 0x0F) << 4));
    } else {
        *p = (uint8_t)((*p & 0xF0) | (gray & 0x0F));
    }
}

uint8_t fb_get_pixel(const fb_t *fb, int x, int y) {
    if (x < 0 || x >= fb->w || y < 0 || y >= fb->h) {
        return FB_GRAY_WHITE;
    }
    uint8_t b = fb->data[y * fb->w / 2 + x / 2];
    return (x & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
}

void fb_fill_rect(fb_t *fb, int x, int y, int w, int h, uint8_t gray) {
    for (int yy = y; yy < y + h; yy++) {
        for (int xx = x; xx < x + w; xx++) {
            fb_set_pixel(fb, xx, yy, gray);
        }
    }
}

void fb_draw_rect(fb_t *fb, int x, int y, int w, int h, int thickness, uint8_t gray) {
    for (int t = 0; t < thickness; t++) {
        fb_hline(fb, x, y + t, w, gray);
        fb_hline(fb, x, y + h - 1 - t, w, gray);
        fb_vline(fb, x + t, y, h, gray);
        fb_vline(fb, x + w - 1 - t, y, h, gray);
    }
}

void fb_hline(fb_t *fb, int x, int y, int w, uint8_t gray) {
    for (int xx = x; xx < x + w; xx++) {
        fb_set_pixel(fb, xx, y, gray);
    }
}

void fb_vline(fb_t *fb, int x, int y, int h, uint8_t gray) {
    for (int yy = y; yy < y + h; yy++) {
        fb_set_pixel(fb, x, yy, gray);
    }
}

void fb_draw_line(fb_t *fb, int x0, int y0, int x1, int y1, int thickness, uint8_t gray) {
    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    int r = thickness / 2;
    for (;;) {
        fb_fill_circle(fb, x0, y0, r, gray);
        if (x0 == x1 && y0 == y1) {
            break;
        }
        int e2 = 2 * err;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

void fb_fill_circle(fb_t *fb, int cx, int cy, int r, uint8_t gray) {
    if (r < 0) {
        return;
    }
    for (int yy = -r; yy <= r; yy++) {
        for (int xx = -r; xx <= r; xx++) {
            if (xx * xx + yy * yy <= r * r) {
                fb_set_pixel(fb, cx + xx, cy + yy, gray);
            }
        }
    }
}

void fb_draw_circle(fb_t *fb, int cx, int cy, int r, int thickness, uint8_t gray) {
    // Quét vòng theo góc cho đều nét ở mọi bán kính dùng trong UI.
    for (int a = 0; a < 360; a++) {
        double rad = a * 3.141592653589793 / 180.0;
        double px = r * cos(rad);
        double py = r * sin(rad);
        int x = cx + (int)(px + (px >= 0 ? 0.5 : -0.5));
        int y = cy + (int)(py + (py >= 0 ? 0.5 : -0.5));
        fb_fill_circle(fb, x, y, thickness / 2, gray);
    }
}

void fb_draw_arc(fb_t *fb, int cx, int cy, int r, int a0_deg, int a1_deg, int thickness, uint8_t gray) {
    for (int a = a0_deg; a <= a1_deg; a++) {
        double rad = a * 3.141592653589793 / 180.0;
        double px = r * cos(rad);
        double py = r * sin(rad);
        int x = cx + (int)(px + (px >= 0 ? 0.5 : -0.5));
        int y = cy + (int)(py + (py >= 0 ? 0.5 : -0.5));
        fb_fill_circle(fb, x, y, thickness / 2, gray);
    }
}

/* Nae 30/11: khung bo góc cho giao diện "nổi" (Mike chê UI phẳng lỳ).
 * Góc là cung tròn bán kính r, tính theo khoảng cách tới tâm góc. */
static int round_inside(int px, int py, int x, int y, int w, int h, int r) {
    int cx = px < x + r ? x + r : (px >= x + w - r ? x + w - r - 1 : px);
    int cy = py < y + r ? y + r : (py >= y + h - r ? y + h - r - 1 : py);
    int dx = px - cx, dy = py - cy;
    return dx * dx + dy * dy <= r * r;
}

void fb_fill_round_rect(fb_t *fb, int x, int y, int w, int h, int r, uint8_t gray) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    fb_fill_rect(fb, x, y + r, w, h - 2 * r, gray);
    for (int py = y; py < y + r; py++) {
        for (int px = x; px < x + w; px++) {
            if (round_inside(px, py, x, y, w, h, r)) fb_set_pixel(fb, px, py, gray);
        }
    }
    for (int py = y + h - r; py < y + h; py++) {
        for (int px = x; px < x + w; px++) {
            if (round_inside(px, py, x, y, w, h, r)) fb_set_pixel(fb, px, py, gray);
        }
    }
}

void fb_draw_round_rect(fb_t *fb, int x, int y, int w, int h, int r, int t, uint8_t gray) {
    if (r * 2 > w) r = w / 2;
    if (r * 2 > h) r = h / 2;
    int ri = r - t < 0 ? 0 : r - t;
    for (int py = y; py < y + h; py++) {
        bool edge_row = (py < y + r) || (py >= y + h - r);
        for (int px = x; px < x + w; px++) {
            if (!edge_row && px >= x + t && px < x + w - t) {
                px = x + w - t - 1;  // nhảy qua lòng khung
                continue;
            }
            if (round_inside(px, py, x, y, w, h, r) &&
                !round_inside(px, py, x + t, y + t, w - 2 * t, h - 2 * t, ri)) {
                fb_set_pixel(fb, px, py, gray);
            } else if (!edge_row) {
                fb_set_pixel(fb, px, py, gray);
            }
        }
    }
}
