/* ui_themes.inc — các kiểu màn chính (Mike 03/12/2026: "4-5 kiểu giao
 * diện cài sẵn để chọn, hoặc random mỗi lần mở máy sau deep sleep";
 * thêm PalmOS + BlackBerry). Được #include giữa ui.c để dùng chung các
 * hàm vẽ tĩnh — không biên dịch riêng.
 *
 * Kiểu chỉ đổi: thanh trạng thái, tab Đọc, thanh đáy. Các tab khác và
 * trang con giữ một kiểu chung (đổi theo kiểu thì mỗi trang con phải
 * vẽ 7 lần — không đáng). Kiểu Tối đảo cả trang chính, trừ ảnh bìa.
 *
 * Kiểu CrossPoint lấy bố cục + số đo của theme Lyra / Lyra3Covers trong
 * CrossPoint Reader (MIT, (c) 2025 CrossPoint Reader organization):
 * thẻ "đọc tiếp" bìa trái chữ giữa dọc, hàng 3 bìa, danh sách nút hàng
 * cao không viền, chọn = nền xám nhạt bo 6. Vẽ lại bằng fb/text máy
 * này, không chép mã. */

/* ------------------------------------------------------------ tiện ích */

static ui_rect_t inset(ui_rect_t r, int k) {
    ui_rect_t o = {r.x + k, r.y + k, r.w - 2 * k, r.h - 2 * k};
    return o;
}

static void invert_rect(fb_t *fb, ui_rect_t r) {
    for (int y = r.y; y < r.y + r.h; y++) {
        for (int x = r.x; x < r.x + r.w; x++) {
            fb_set_pixel(fb, x, y, (uint8_t)(15 - fb_get_pixel(fb, x, y)));
        }
    }
}

static void invert_all(fb_t *fb) {
    size_t n = (size_t)fb->w * fb->h / 2;
    for (size_t i = 0; i < n; i++) fb->data[i] ^= 0xFF;
}

/* Chữ phóng to nguyên lần (đồng hồ lớn kiểu BlackBerry / Phòng tranh):
 * vẽ vào bộ đệm nhỏ rồi nhân điểm. Font máy chỉ tới cỡ 21. */
static void text_draw_scaled(fb_t *fb, const EpdFont *font, int x, int top,
                             const char *s, int k, uint8_t fg, uint8_t bg) {
    int w = text_width(font, s) + 2;
    int h = font->advance_y;
    w = (w + 1) & ~1;
    uint8_t *buf = malloc((size_t)w * h / 2);
    if (!buf) {
        text_draw_top(fb, font, x, top, s, fg, bg, 0);
        return;
    }
    fb_t t = {buf, w, h};
    memset(buf, bg | (bg << 4), (size_t)w * h / 2);
    text_draw_top(&t, font, 0, 0, s, fg, bg, 0);
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            uint8_t v = fb_get_pixel(&t, xx, yy);
            if (v == bg) continue;
            fb_fill_rect(fb, x + xx * k, top + yy * k, k, k, v);
        }
    }
    free(buf);
}

static int text_width_scaled(const EpdFont *font, const char *s, int k) {
    return text_width(font, s) * k;
}

/* Pin dạng hình: thân w x h, núm bên phải, ruột theo %. */
static void draw_battery(fb_t *fb, int x, int y, int pct, uint8_t fg,
                         uint8_t bg) {
    const int w = 34, h = 18;
    fb_fill_rect(fb, x, y, w, h, bg);
    fb_draw_rect(fb, x, y, w, h, 2, fg);
    fb_fill_rect(fb, x + w, y + 5, 3, h - 10, fg);
    if (pct > 0) {
        int fw = (w - 6) * (pct > 100 ? 100 : pct) / 100;
        if (fw < 2) fw = 2;
        fb_fill_rect(fb, x + 3, y + 3, fw, h - 6, fg);
    }
}

/* Pin + % canh phải tại `right`; trả mép trái đã dùng. */
static int draw_battery_right(fb_t *fb, const ui_state_t *st, int right,
                              int top, uint8_t fg, uint8_t bg) {
    char p[16];
    if (st->battery_pct >= 0) {
        snprintf(p, sizeof(p), "%d%%", st->battery_pct);
    } else {
        snprintf(p, sizeof(p), "--");
    }
    int bx = right - 37;
    draw_battery(fb, bx, top + 7, st->battery_pct, fg, bg);
    int tw = text_width(&vi_regular_14, p);
    text_draw_top(fb, &vi_regular_14, bx - 8 - tw, top, p, fg, bg, 0);
    return bx - 8 - tw;
}

/* Biểu tượng vẽ bằng nét (không cần thêm ảnh): cỡ s px, tâm (cx, cy). */
typedef enum { GL_LIB, GL_WIFI, GL_LIGHT, GL_MARK, GL_TOC, GL_BOOK } glyph_t;

static void fill_tri_down(fb_t *fb, int cx, int y, int half, int hgt,
                          uint8_t g) {
    /* tam giác đỉnh hướng lên, đáy dưới (dùng khoét đuôi đánh dấu) */
    for (int i = 0; i < hgt; i++) {
        int hw = half * i / (hgt > 1 ? hgt - 1 : 1);
        fb_hline(fb, cx - hw, y + i, 2 * hw + 1, g);
    }
}

static void draw_glyph(fb_t *fb, glyph_t k, int cx, int cy, int s,
                       uint8_t g, uint8_t bg) {
    /* 03/12: dùng bộ icon của kiểu; nét tự vẽ chỉ còn cho cỡ quá lớn
     * (bìa trống 200 px của Phòng tranh). */
    if (s <= 144) {
        static const int SL[] = {IS_LIBRARY, IS_WIFI, IS_LIGHT,
                                 IS_BOOKMARK, IS_TOC, IS_BOOK};
        icon_slot_draw(fb, SL[k], false, cx, cy, s, g);
        (void)bg;
        return;
    }
    int t = s / 12 > 2 ? s / 12 : 2;
    switch (k) {
        case GL_LIB: { /* 3 gáy sách + 1 cuốn nghiêng */
            int bw = s / 6, x = cx - s / 2 + 2, base = cy + s / 2;
            fb_fill_rect(fb, x, base - s * 9 / 10, bw, s * 9 / 10, g);
            fb_fill_rect(fb, x + bw + t, base - s * 3 / 4, bw, s * 3 / 4, g);
            fb_fill_rect(fb, x + 2 * (bw + t), base - s * 17 / 20, bw,
                         s * 17 / 20, g);
            fb_draw_line(fb, x + 3 * (bw + t) + bw / 2, base - s * 4 / 5,
                         cx + s / 2 - 2, base - 2, bw - 2, g);
            fb_fill_rect(fb, cx - s / 2, base - t, s, t, g);
            break;
        }
        case GL_WIFI: {
            int by = cy + s * 3 / 8;
            fb_fill_circle(fb, cx, by, t + 1, g);
            for (int i = 1; i <= 3; i++) {
                fb_draw_arc(fb, cx, by, s * i / 4 + 2, 225, 315, t, g);
            }
            break;
        }
        case GL_LIGHT: {
            int r = s / 5;
            fb_fill_circle(fb, cx, cy, r, g);
            for (int a = 0; a < 360; a += 45) {
                double rad = a * 3.141592653589793 / 180.0;
                int x0 = cx + (int)((r + t + 3) * cos(rad));
                int y0 = cy + (int)((r + t + 3) * sin(rad));
                int x1 = cx + (int)((s / 2 - 1) * cos(rad));
                int y1 = cy + (int)((s / 2 - 1) * sin(rad));
                fb_draw_line(fb, x0, y0, x1, y1, t, g);
            }
            break;
        }
        case GL_MARK: {
            int w = s * 9 / 20, h = s * 3 / 4;
            int x = cx - w / 2, y = cy - h / 2;
            fb_fill_rect(fb, x, y, w, h, g);
            fill_tri_down(fb, cx, y + h - w / 2, w / 2, w / 2 + 1, bg);
            break;
        }
        case GL_TOC: {
            int x = cx - s / 2 + 2, w = s - 4;
            for (int i = 0; i < 4; i++) {
                int y = cy - s * 3 / 8 + i * s / 4;
                fb_fill_rect(fb, x, y, t + 2, t + 2, g);
                fb_fill_rect(fb, x + t + 8, y, w - t - 8, t, g);
            }
            break;
        }
        case GL_BOOK:
        default: {
            int w = s * 2 / 3, h = s * 7 / 8;
            fb_draw_rect(fb, cx - w / 2, cy - h / 2, w, h, t, g);
            fb_fill_rect(fb, cx - w / 2 + t + 3, cy - h / 2, t, h, g);
            break;
        }
    }
}

static glyph_t glyph_of(home_tile_id_t id) {
    switch (id) {
        case HT_LIB_BTN: return GL_LIB;
        case HT_WIFI_MINI: return GL_WIFI;
        case HT_LIGHT_MINI: return GL_LIGHT;
        case HT_BOOKMARKS: return GL_MARK;
        case HT_TOC: return GL_TOC;
        default: return GL_BOOK;
    }
}

static void lib_status(const ui_state_t *st, char *o, size_t n) {
    if (st->book_count > 0) {
        snprintf(o, n, "%d cuốn", st->book_count);
    } else {
        snprintf(o, n, "Chưa quét thẻ");
    }
}

static void tile_line(const ui_state_t *st, const home_tile_t *d, char *o,
                      size_t n) {
    if (d->id == HT_LIB_BTN) {
        lib_status(st, o, n);
        return;
    }
    tile_status(st, d, o, n, NULL, 0);
}

static void progress_text(const ui_state_t *st, char *o, size_t n) {
    if (st->continue_sub[0]) {
        snprintf(o, n, "Đã đọc %d%% · %s", st->continue_pct, st->continue_sub);
    } else {
        snprintf(o, n, "Đã đọc %d%%", st->continue_pct);
    }
}

/* Ô bìa rỗng: nền xám nhạt + sách + (tuỳ) tên. */
static void cover_placeholder(fb_t *fb, ui_rect_t c, const char *title,
                              uint8_t border) {
    fb_fill_rect(fb, c.x, c.y, c.w, c.h, 14);
    fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, border);
    if (title && title[0] && c.h > 140) {
        text_draw_in_box(fb, c.x + 6, c.y + 16, c.w - 12, c.h - 32, title,
                         FB_GRAY_BLACK, 14);
    } else {
        icon_book(fb, c.x + c.w / 2, c.y + c.h / 2, FB_GRAY_BLACK);
    }
}

/* Thanh đáy dạng phẳng dùng chung cho các kiểu (vị trí ô = tab_rect như
 * hit-test). style: 0 Kindle (trắng, vạch trên ô đang chọn), 1
 * CrossPoint (ô đang chọn nền xám nhạt bo góc), 2 khay đen (BlackBerry,
 * Phòng tranh), 3 PalmOS (silkscreen xám, icon trong vòng tròn). */
static void render_dock_flat(fb_t *fb, const ui_state_t *st, int style) {
    uint8_t bg = style == 2 ? FB_GRAY_BLACK : (style == 3 ? 14 : FB_GRAY_WHITE);
    uint8_t fg = style == 2 ? FB_GRAY_WHITE : FB_GRAY_BLACK;
    fb_fill_rect(fb, 0, DOCK_Y, FB_W, DOCK_H, bg);
    if (style == 0) fb_fill_rect(fb, 0, DOCK_Y, FB_W, 1, 8);
    if (style == 1) fb_fill_rect(fb, 0, DOCK_Y, FB_W, 3, FB_GRAY_BLACK);
    if (style == 3) fb_fill_rect(fb, 0, DOCK_Y, FB_W, 2, FB_GRAY_BLACK);
    for (int t = 0; t < TAB_COUNT; t++) {
        ui_rect_t r = tab_rect(t);
        bool on = (t == st->active_tab);
        int cx = r.x + r.w / 2;
        uint8_t cbg = bg, cfg = fg;
        if (style == 1 && on) {
            fb_fill_round_rect(fb, r.x + 8, r.y + 2, r.w - 16, r.h - 6, 6, 12);
            cbg = 12;
        }
        if (style == 3) {
            if (on) {
                fb_fill_circle(fb, cx, r.y + 36, 32, FB_GRAY_BLACK);
                dock_icon(fb, t, true, cx, r.y + 36, FB_GRAY_WHITE);
            } else {
                fb_draw_circle(fb, cx, r.y + 36, 32, 2, FB_GRAY_BLACK);
                dock_icon(fb, t, false, cx, r.y + 36, FB_GRAY_BLACK);
            }
            text_draw_centered(fb, on ? &vi_bold_17 : &vi_regular_14, cx,
                               r.y + 82, TAB_LABELS[t], FB_GRAY_BLACK, bg, 0);
            continue;
        }
        if (style == 0 && on) {
            fb_fill_rect(fb, r.x + 20, DOCK_Y, r.w - 40, 5, FB_GRAY_BLACK);
        }
        if (style == 2 && on) {
            fb_fill_rect(fb, r.x + 30, DOCK_Y + DOCK_H - 12, r.w - 60, 5,
                         FB_GRAY_WHITE);
        }
        dock_icon(fb, t, on, cx, r.y + 36, cfg);
        text_draw_centered(fb, on ? &vi_bold_17 : &vi_regular_14, cx,
                           r.y + (on ? 68 : 72), TAB_LABELS[t], cfg, cbg, 0);
    }
}

/* ---------------------------------------------------------- 1. Kindle */
/* Nền trắng phẳng, không bóng/không bo; tiêu đề mục chữ đậm lớn; bìa
 * lớn "Đọc tiếp" + hàng 3 bìa gần đây + 4 ô lối tắt viền mảnh. */
static void kindle_status(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y + 2, FB_GRAY_WHITE);
    text_draw_centered(fb, &vi_bold_17, FB_W / 2, 12, st->clock_str,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    char l[24];
    snprintf(l, sizeof(l), "%s%s", st->wifi_on ? "WiFi " : "",
             st->bt_on ? "BT" : "");
    text_draw_top(fb, &vi_regular_14, MARGIN, 16, l, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    draw_battery_right(fb, st, FB_W - MARGIN, 16, FB_GRAY_BLACK,
                       FB_GRAY_WHITE);
    fb_fill_rect(fb, 0, STATUS_DIVIDER_Y, FB_W, 1, 10);
}

static void kindle_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                        ui_rect_t r, bool hl) {
    if (hl) fb_draw_rect(fb, r.x, r.y, r.w, r.h, 4, 0);
    if (d->id != HT_LIB_BTN && d->id < HT_WIFI_MINI) r = inset(r, 10);
    if (d->id == HT_CONTINUE) {
        ui_rect_t c = {r.x, r.y, 212, r.h};
        if (!paint_continue_cover(fb, st, c)) cover_placeholder(fb, c, NULL, 6);
        else fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 6);
        int lx = c.x + c.w + 24, tw = r.x + r.w - lx;
        if (st->continue_pct < 0) {
            text_draw_2lines(fb, &vi_bold_21, lx, r.y + 4, tw,
                             "Chưa có sách đang đọc", FB_GRAY_BLACK,
                             FB_GRAY_WHITE);
            text_draw_top(fb, &vi_regular_14, lx, r.y + 120,
                          "Chạm để mở Thư viện", FB_GRAY_BLACK,
                          FB_GRAY_WHITE, 0);
        } else {
            int nl = text_draw_2lines(fb, &vi_bold_21, lx, r.y + 4, tw,
                                      st->continue_title, FB_GRAY_BLACK,
                                      FB_GRAY_WHITE);
            char b[96];
            text_truncate(&vi_regular_14, st->continue_author, b, sizeof(b), tw);
            text_draw_top(fb, &vi_regular_14, lx, r.y + 8 + nl * 51, b,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            char p[96];
            progress_text(st, p, sizeof(p));
            text_truncate(&vi_regular_14, p, b, sizeof(b), tw);
            text_draw_top(fb, &vi_regular_14, lx, r.y + r.h - 70, b,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            fb_fill_rect(fb, lx, r.y + r.h - 26, tw, 6, 12);
            fb_fill_rect(fb, lx, r.y + r.h - 26, tw * st->continue_pct / 100,
                         6, FB_GRAY_BLACK);
        }
        return;
    }
    if (d->id == HT_LIB_BTN) {
        text_draw_right(fb, &vi_bold_17, r.x + r.w - 8, r.y + 4, "Thư viện →",
                        FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        return;
    }
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        int slot = d->id - HT_RECENT_0;
        const ui_recent_book_t *b = &st->recent[slot];
        ui_rect_t c = {r.x, r.y, r.w, 280};
        if (b->valid) {
            if (!paint_recent_cover(fb, slot, c)) cover_placeholder(fb, c, b->title, 6);
            else fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 6);
            char t[72];
            text_truncate(&vi_regular_14, b->title, t, sizeof(t), r.w);
            text_draw_top(fb, &vi_regular_14, r.x, r.y + 286, t,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            if (b->pct > 0) {
                char p[12];
                snprintf(p, sizeof(p), b->pct >= 100 ? "Xong" : "%d%%", b->pct);
                text_draw_top(fb, &vi_regular_14, r.x, r.y + 312, p,
                              FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            }
        } else if (slot == 0 && st->book_count == 0) {
            cover_placeholder(fb, c, "Chưa có sách trên thẻ", 6);
        }
        return;
    }
    /* 4 ô lối tắt */
    if (!hl) fb_draw_rect(fb, r.x, r.y, r.w, r.h, 1, 6);
    /* ô 150 px: "Đánh dấu" chữ đậm 17 đã tràn — Kindle chỉ icon + nhãn */
    draw_glyph(fb, glyph_of(d->id), r.x + r.w / 2, r.y + 50, 44,
               FB_GRAY_BLACK, FB_GRAY_WHITE);
    text_draw_centered(fb, &vi_regular_14, r.x + r.w / 2, r.y + 88, d->label,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

static void kindle_page(fb_t *fb, const ui_state_t *st) {
    text_draw_top(fb, &vi_bold_21, MARGIN, 70, "Đọc tiếp", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    text_draw_top(fb, &vi_bold_21, MARGIN, 462, "Sách gần đây",
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, MARGIN, 882, CONTENT_W, 1, 10);
}

/* ------------------------------------------------------ 2. CrossPoint */
static void cp_status(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y + 2, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_17, MARGIN, 12, st->clock_str, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    if (st->date_str[0]) {
        text_draw_top(fb, &vi_regular_14,
                      MARGIN + text_width(&vi_bold_17, st->clock_str) + 14, 16,
                      st->date_str, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
    draw_battery_right(fb, st, FB_W - MARGIN, 16, FB_GRAY_BLACK,
                       FB_GRAY_WHITE);
    fb_fill_rect(fb, MARGIN, 58, CONTENT_W, 3, FB_GRAY_BLACK);
}

static void cp_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                    ui_rect_t r, bool hl) {
    uint8_t bg = hl ? 13 : FB_GRAY_WHITE;
    if (hl) fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, 6, 13);
    if (d->id == HT_CONTINUE) {
        ui_rect_t c = {r.x + 12, r.y + 12, 212, r.h - 24};
        if (!paint_continue_cover(fb, st, c)) cover_placeholder(fb, c, NULL, 0);
        fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, FB_GRAY_BLACK);
        int lx = c.x + c.w + 22, tw = r.x + r.w - 12 - lx;
        if (st->continue_pct < 0) {
            text_draw_top(fb, &vi_bold_17, lx, r.y + r.h / 2 - 40,
                          "Chưa mở sách nào", FB_GRAY_BLACK, bg, 0);
            text_draw_top(fb, &vi_regular_14, lx, r.y + r.h / 2 + 6,
                          "Chọn sách trong Thư viện", FB_GRAY_BLACK, bg, 0);
            return;
        }
        int lh = vi_bold_21.advance_y - 8;
        int tl = text_draw_wrapped(NULL, &vi_bold_21, 0, 0, tw, lh, 3,
                                   st->continue_title, 0, 15);
        int block = tl + (st->continue_author[0] ? 40 : 0) + 40;
        int y = r.y + r.h / 2 - block / 2;
        y = text_draw_wrapped(fb, &vi_bold_21, lx, y, tw, lh, 3,
                              st->continue_title, FB_GRAY_BLACK, bg);
        char b[96];
        if (st->continue_author[0]) {
            text_truncate(&vi_regular_14, st->continue_author, b, sizeof(b), tw);
            text_draw_top(fb, &vi_regular_14, lx, y + 8, b, FB_GRAY_BLACK, bg, 0);
            y += 40;
        }
        snprintf(b, sizeof(b), "%d%%", st->continue_pct);
        fb_draw_rect(fb, lx, y + 14, tw - 70, 16, 1, FB_GRAY_BLACK);
        fb_fill_rect(fb, lx + 2, y + 16, (tw - 74) * st->continue_pct / 100,
                     12, FB_GRAY_BLACK);
        text_draw_right(fb, &vi_regular_14, lx + tw, y + 6, b, FB_GRAY_BLACK,
                        bg, 0);
        return;
    }
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        int slot = d->id - HT_RECENT_0;
        const ui_recent_book_t *b = &st->recent[slot];
        ui_rect_t c = {r.x + 8, r.y + 8, r.w - 16, 232};
        if (!b->valid) {
            if (slot == 0 && st->book_count == 0) {
                cover_placeholder(fb, c, "Chưa có sách trên thẻ", 0);
            }
            return;
        }
        if (!paint_recent_cover(fb, slot, c)) cover_placeholder(fb, c, b->title, 0);
        fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, FB_GRAY_BLACK);
        char t[72];
        text_truncate(&vi_regular_14, b->title, t, sizeof(t), c.w);
        text_draw_top(fb, &vi_regular_14, c.x, c.y + c.h + 8, t,
                      FB_GRAY_BLACK, bg, 0);
        return;
    }
    /* hàng nút menu (Lyra drawButtonMenu): icon + nhãn, phải là trạng thái */
    int lh17 = vi_bold_17.advance_y, lh14 = vi_regular_14.advance_y;
    draw_glyph(fb, glyph_of(d->id), r.x + 16 + 17, r.y + r.h / 2, 32,
               FB_GRAY_BLACK, bg);
    const char *lab = d->id == HT_LIB_BTN ? "Thư viện" : d->label;
    text_draw_top(fb, &vi_bold_17, r.x + 16 + 34 + 16, r.y + (r.h - lh17) / 2,
                  lab, FB_GRAY_BLACK, bg, 0);
    char s[64], t[64];
    tile_line(st, d, s, sizeof(s));
    text_truncate(&vi_regular_14, s, t, sizeof(t), 300);
    text_draw_right(fb, &vi_regular_14, r.x + r.w - 16, r.y + (r.h - lh14) / 2,
                    t, FB_GRAY_BLACK, bg, 0);
}

static void cp_page(fb_t *fb, const ui_state_t *st) {
    (void)st;
    fb_fill_rect(fb, MARGIN, 732, CONTENT_W, 1, 10);
}

/* ---------------------------------------------------- 3. Phòng tranh */
/* Bìa sách đang đọc phủ kín màn, đồng hồ + pin đè trên, thẻ tên sách
 * đè dưới — khoe 16 mức xám. */
static void gallery_tile(fb_t *fb, const ui_state_t *st,
                         const home_tile_t *d, ui_rect_t r, bool hl) {
    if (d->id == HT_LIB_BTN) {
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, r.h / 2, FB_GRAY_WHITE);
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, r.h / 2, hl ? 5 : 2, 0);
        text_draw_in_box(fb, r.x, r.y, r.w, r.h, "Thư viện", FB_GRAY_BLACK,
                         FB_GRAY_WHITE);
        return;
    }
    /* HT_CONTINUE: cả màn */
    if (!paint_continue_cover(fb, st, r)) {
        fb_fill_rect(fb, r.x, r.y, r.w, r.h, 13);
        draw_glyph(fb, GL_BOOK, FB_W / 2, r.h / 2 - 60, 200, FB_GRAY_BLACK, 13);
    }
    ui_rect_t card = {MARGIN, r.y + r.h - 24 - 150, CONTENT_W, 150};
    fb_fill_round_rect(fb, card.x, card.y, card.w, card.h, 14, FB_GRAY_WHITE);
    fb_draw_round_rect(fb, card.x, card.y, card.w, card.h, 14, hl ? 6 : 2, 0);
    int tw = card.w - 40;
    char b[96];
    if (st->continue_pct < 0) {
        text_draw_top(fb, &vi_bold_21, card.x + 20, card.y + 20,
                      "Chưa có sách đang đọc", 0, 15, 0);
        text_draw_top(fb, &vi_regular_14, card.x + 20, card.y + 84,
                      "Chạm Thư viện để chọn sách", 0, 15, 0);
    } else {
        text_truncate(&vi_bold_21, st->continue_title, b, sizeof(b), tw);
        text_draw_top(fb, &vi_bold_21, card.x + 20, card.y + 14, b, 0, 15, 0);
        char p[96];
        progress_text(st, p, sizeof(p));
        text_truncate(&vi_regular_14, p, b, sizeof(b), tw);
        text_draw_top(fb, &vi_regular_14, card.x + 20, card.y + 70, b, 0, 15, 0);
        fb_fill_rect(fb, card.x + 20, card.y + 116, tw, 8, 12);
        fb_fill_rect(fb, card.x + 20, card.y + 116, tw * st->continue_pct / 100,
                     8, 0);
    }
}

static void gallery_overlay(fb_t *fb, const ui_state_t *st) {
    int cw = text_width_scaled(&vi_bold_21, st->clock_str, 2);
    ui_rect_t p = {MARGIN, 20, cw + 40, 116};
    fb_fill_round_rect(fb, p.x, p.y, p.w, p.h, 16, FB_GRAY_WHITE);
    fb_draw_round_rect(fb, p.x, p.y, p.w, p.h, 16, 2, 0);
    text_draw_scaled(fb, &vi_bold_21, p.x + 20, p.y + 8, st->clock_str, 2, 0,
                     15);
    ui_rect_t q = {MARGIN, 146, 200, 44};
    fb_fill_round_rect(fb, q.x, q.y, q.w, q.h, 22, FB_GRAY_WHITE);
    fb_draw_round_rect(fb, q.x, q.y, q.w, q.h, 22, 2, 0);
    draw_battery_right(fb, st, q.x + q.w - 18, q.y + 8, 0, 15);
}

/* ------------------------------------------- 4. PalmOS / 5. BlackBerry */
static void palm_status(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y + 2, FB_GRAY_WHITE);
    fb_fill_round_rect(fb, 0, 0, 260, 52, 14, FB_GRAY_BLACK);
    fb_fill_rect(fb, 0, 0, 30, 52, FB_GRAY_BLACK);
    fb_fill_rect(fb, 0, 38, 260, 14, FB_GRAY_BLACK);
    text_draw_top(fb, &vi_bold_17, 20, 8, "Trang chủ", FB_GRAY_WHITE,
                  FB_GRAY_BLACK, 0);
    int l = draw_battery_right(fb, st, FB_W - MARGIN, 12, 0, 15);
    text_draw_right(fb, &vi_bold_17, l - 18, 8, st->clock_str, 0, 15, 0);
    fb_fill_rect(fb, 0, 52, FB_W, 3, FB_GRAY_BLACK);
}

static void bb_status(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, 150, FB_GRAY_BLACK);
    text_draw_scaled(fb, &vi_bold_21, MARGIN, 14, st->clock_str, 2, 15, 0);
    if (st->date_str[0]) {
        text_draw_top(fb, &vi_regular_14,
                      MARGIN + text_width_scaled(&vi_bold_21, st->clock_str, 2) +
                          20,
                      60, st->date_str, 15, 0, 0);
    }
    draw_battery_right(fb, st, FB_W - MARGIN, 20, 15, 0);
    char l[24];
    snprintf(l, sizeof(l), "%s%s", st->wifi_on ? "WiFi  " : "",
             st->bt_on ? "BT" : "");
    text_draw_right(fb, &vi_regular_14, FB_W - MARGIN, 60, l, 15, 0, 0);
}

/* Thẻ "đang đọc": Palm = khung form có dải tiêu đề đen; BB = active
 * frame nền đen chữ trắng. */
static void handheld_hero(fb_t *fb, const ui_state_t *st, ui_rect_t r,
                          bool hl, bool bb) {
    uint8_t bg = bb ? 1 : FB_GRAY_WHITE, fg = bb ? FB_GRAY_WHITE : 0;
    int top = r.y;
    if (bb) {
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, 12, bg);
        if (hl) fb_draw_round_rect(fb, r.x + 4, r.y + 4, r.w - 8, r.h - 8, 10, 4, 15);
    } else {
        fb_draw_rect(fb, r.x, r.y, r.w, r.h, hl ? 5 : 2, 0);
        fb_fill_rect(fb, r.x, r.y, r.w, 42, 0);
        text_draw_top(fb, &vi_bold_17, r.x + 14, r.y + 4, "Đang đọc", 15, 0, 0);
        if (st->continue_pct >= 0) {
            char p[12];
            snprintf(p, sizeof(p), "%d%%", st->continue_pct);
            text_draw_right(fb, &vi_bold_17, r.x + r.w - 14, r.y + 4, p, 15, 0, 0);
        }
        top = r.y + 42;
    }
    int pad = 14;
    int ch = r.y + r.h - pad - (top + pad);
    ui_rect_t c = {r.x + pad + 2, top + pad, ch * 2 / 3, ch};
    if (!paint_continue_cover(fb, st, c)) cover_placeholder(fb, c, NULL, 0);
    else if (!bb) fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 0);
    int lx = c.x + c.w + 20, tw = r.x + r.w - pad - lx;
    char b[96];
    if (st->continue_pct < 0) {
        text_draw_2lines(fb, &vi_bold_21, lx, top + pad, tw,
                         "Chưa có sách đang đọc", fg, bg);
        text_draw_top(fb, &vi_regular_14, lx, top + pad + 110,
                      "Chạm để mở Thư viện", fg, bg, 0);
        return;
    }
    int nl = text_draw_2lines(fb, &vi_bold_21, lx, top + pad - 6, tw,
                              st->continue_title, fg, bg);
    text_truncate(&vi_regular_14, st->continue_author, b, sizeof(b), tw);
    text_draw_top(fb, &vi_regular_14, lx, top + pad + nl * 51 - 2, b, fg, bg, 0);
    char p[96];
    progress_text(st, p, sizeof(p));
    text_truncate(&vi_regular_14, p, b, sizeof(b), tw);
    int by = r.y + r.h - pad - 60;
    text_draw_top(fb, &vi_regular_14, lx, by - 40, b, fg, bg, 0);
    if (bb) {
        fb_fill_rect(fb, lx, by + 10, tw, 8, 6);
        fb_fill_rect(fb, lx, by + 10, tw * st->continue_pct / 100, 8, 15);
    } else {
        /* thanh kiểu Palm: khung 2 px, ruột đen */
        fb_draw_rect(fb, lx, by + 6, tw, 18, 2, 0);
        fb_fill_rect(fb, lx + 4, by + 10, (tw - 8) * st->continue_pct / 100,
                     10, 0);
    }
}

/* Ô lưới biểu tượng: vùng ảnh 168 px trên, nhãn dưới. */
static void handheld_cell(fb_t *fb, const ui_state_t *st,
                          const home_tile_t *d, ui_rect_t r, bool hl,
                          bool bb) {
    int cx = r.x + r.w / 2, iy = r.y + 6, ih = 170;
    const char *label = d->label;
    char t[72];
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        int slot = d->id - HT_RECENT_0;
        const ui_recent_book_t *b = &st->recent[slot];
        if (!b->valid) {
            if (hl) fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 12, 4, 0);
            return;
        }
        ui_rect_t c = {cx - 56, iy, 112, ih};
        if (!paint_recent_cover(fb, slot, c)) cover_placeholder(fb, c, b->title, 0);
        fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 0);
        label = b->title;
    } else if (bb) {
        fb_fill_round_rect(fb, cx - 62, iy + 22, 124, 124, 26, 0);
        draw_glyph(fb, glyph_of(d->id), cx, iy + 84, 64, 15, 0);
    } else {
        /* pixelarticons lưới 24: 72 = 3x, nét điểm còn sắc */
        draw_glyph(fb, glyph_of(d->id), cx, iy + 84, 72, 0, 15);
    }
    text_truncate(&vi_regular_14, label, t, sizeof(t), r.w - 12);
    int ty = r.y + ih + 16;
    if (hl && !bb) {
        int w = text_width(&vi_regular_14, t) + 16;
        fb_fill_rect(fb, cx - w / 2, ty - 2, w, 34, 0);
        text_draw_centered(fb, &vi_regular_14, cx, ty, t, 15, 0, 0);
    } else {
        text_draw_centered(fb, &vi_regular_14, cx, ty, t, 0, 15, 0);
    }
    if (hl && bb) fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 14, 4, 0);
}

static void palm_page(fb_t *fb, const ui_state_t *st) {
    (void)st;
    /* dòng nhóm kiểu Palm: tên nhóm trái, "▼ Tất cả" phải */
    text_draw_top(fb, &vi_bold_17, MARGIN, 382, "Ứng dụng", 0, 15, 0);
    int x = FB_W - MARGIN - 120;
    for (int i = 0; i < 9; i++) {
        fb_hline(fb, x + i, 396 + i, 18 - 2 * i, 0);
    }
    text_draw_top(fb, &vi_regular_14, x + 26, 386, "Tất cả", 0, 15, 0);
    fb_fill_rect(fb, MARGIN, 424, CONTENT_W, 2, 0);
}

/* ------------------------------------------- 6–10. Kiểu hub (03/12)
 * Mike 03/12: "không nhất thiết lúc nào cũng là dạng tab+tiles". Năm
 * kiểu dưới đây bỏ thanh đáy; trang chính dẫn sang Truyền sách / Thiết
 * bị / Cài đặt (ô HT_GO_*), mục con có dải "← Trang chính". Ý bố cục
 * lấy từ các loại máy nhỏ khác nhau (điện thoại tối giản, máy nghe nhạc
 * bánh xe, đồng hồ thông minh, trang nhất báo giấy, cửa sổ dòng lệnh);
 * vẽ lại hoàn toàn bằng fb/text của máy này. */

/* Dòng phụ của một ô trên trang hub. */
static void hub_line(const ui_state_t *st, const home_tile_t *d, char *o,
                     size_t n) {
    o[0] = '\0';
    switch (d->id) {
        case HT_CONTINUE:
            if (st->continue_pct >= 0) progress_text(st, o, n);
            else snprintf(o, n, "Chưa có sách đang đọc");
            break;
        case HT_LIB_BTN: lib_status(st, o, n); break;
        case HT_GO_TRUYEN:
            snprintf(o, n, st->wifi_on ? "Chép USB · WiFi đang bật"
                                       : "Chép USB · đồng bộ WiFi");
            break;
        case HT_GO_THIETBI:
            if (st->battery_pct >= 0) {
                snprintf(o, n, "Pin %d%% · đèn %d/%d", st->battery_pct,
                         st->brightness, UI_LEVEL_MAX);
            } else {
                snprintf(o, n, "Đèn %d/%d", st->brightness, UI_LEVEL_MAX);
            }
            break;
        case HT_GO_CAIDAT: snprintf(o, n, "Đọc sách · phím · giao diện"); break;
        default:
            if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
                const ui_recent_book_t *b = &st->recent[d->id - HT_RECENT_0];
                if (b->valid && b->pct >= 0) snprintf(o, n, "%d%%", b->pct);
                else if (b->valid) snprintf(o, n, "Chưa đọc");
            } else {
                tile_status(st, d, o, n, NULL, 0);
            }
            break;
    }
}

/* Nhãn chính: sách gần đây thì là tên sách, ô trống trả NULL. */
static const char *hub_label(const ui_state_t *st, const home_tile_t *d) {
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        const ui_recent_book_t *b = &st->recent[d->id - HT_RECENT_0];
        return b->valid ? b->title : NULL;
    }
    return d->label;
}

static int hub_slot(home_tile_id_t id) {
    switch (id) {
        case HT_LIB_BTN: return IS_LIBRARY;
        case HT_GO_TRUYEN: return IS_TRANSFER;
        case HT_GO_THIETBI: return IS_DEVICE;
        case HT_GO_CAIDAT: return IS_SETTINGS;
        case HT_WIFI_MINI: return IS_WIFI;
        case HT_LIGHT_MINI: return IS_LIGHT;
        case HT_BOOKMARKS: return IS_BOOKMARK;
        case HT_TOC: return IS_TOC;
        default: return IS_BOOK;
    }
}

/* Mũi nhọn "›" (font không có ký tự này): hai nét chéo. */
static void draw_chevron(fb_t *fb, int x, int cy, int h, uint8_t g) {
    fb_draw_line(fb, x, cy - h / 2, x + h / 2, cy, 3, g);
    fb_draw_line(fb, x + h / 2, cy, x, cy + h / 2, 3, g);
}

/* ---- 6. Danh sách: chỉ chữ, mỗi dòng một việc (điện thoại tối giản). */
static void list_page(fb_t *fb, const ui_state_t *st) {
    text_draw_top(fb, &vi_bold_17, MARGIN, 14, st->clock_str, 0, 15, 0);
    if (st->date_str[0]) {
        text_draw_top(fb, &vi_regular_14,
                      MARGIN + text_width(&vi_bold_17, st->clock_str) + 16,
                      18, st->date_str, 0, 15, 0);
    }
    draw_battery_right(fb, st, FB_W - MARGIN, 16, 0, 15);
}

static void list_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                      ui_rect_t r, bool hl) {
    uint8_t fg = hl ? 15 : 0, bg = hl ? 0 : 15;
    if (hl) fb_fill_rect(fb, r.x - 12, r.y, r.w + 24, r.h, 0);
    char b[96], t[96];
    hub_line(st, d, b, sizeof(b));
    if (d->id == HT_CONTINUE) {
        text_draw_top(fb, &vi_regular_14, r.x, r.y + 8, "Đọc tiếp", fg, bg, 0);
        const char *title = st->continue_pct >= 0 ? st->continue_title
                                                  : "Thư viện trống";
        int nl = text_draw_2lines(fb, &vi_bold_21, r.x, r.y + 40, r.w, title,
                                  fg, bg);
        text_truncate(&vi_regular_14, b, t, sizeof(t), r.w);
        text_draw_top(fb, &vi_regular_14, r.x, r.y + 44 + nl * 51, t, fg, bg, 0);
        return;
    }
    text_draw_top(fb, &vi_bold_21, r.x, r.y + 10, d->label, fg, bg, 0);
    text_truncate(&vi_regular_14, b, t, sizeof(t), r.w);
    text_draw_top(fb, &vi_regular_14, r.x, r.y + 58, t, fg, bg, 0);
}

/* ---- 7. Máy nhạc: dải tiêu đề, thẻ đang đọc, danh sách đi sâu. */
static void player_page(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y, 13);
    text_draw_top(fb, &vi_bold_17, MARGIN, 10, st->clock_str, 0, 13, 0);
    text_draw_centered(fb, &vi_bold_17, FB_W / 2, 10, "Sách", 0, 13, 0);
    draw_battery_right(fb, st, FB_W - MARGIN, 14, 0, 13);
    fb_fill_rect(fb, 0, STATUS_DIVIDER_Y, FB_W, 2, 0);
    fb_fill_rect(fb, 0, 362, FB_W, 2, 0);
}

static void player_now(fb_t *fb, const ui_state_t *st, ui_rect_t r, bool hl) {
    ui_rect_t c = {MARGIN, r.y + 22, 172, r.h - 44};
    if (!paint_continue_cover(fb, st, c)) cover_placeholder(fb, c, NULL, 0);
    fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 0);
    int lx = c.x + c.w + 24, tw = FB_W - MARGIN - lx;
    text_draw_top(fb, &vi_regular_14, lx, r.y + 22, "Đang đọc", 0, 15, 0);
    if (st->continue_pct < 0) {
        text_draw_2lines(fb, &vi_bold_21, lx, r.y + 60, tw,
                         "Chưa có sách đang đọc", 0, 15);
        return;
    }
    char b[96];
    int nl = text_draw_2lines(fb, &vi_bold_21, lx, r.y + 56, tw,
                              st->continue_title, 0, 15);
    text_truncate(&vi_regular_14, st->continue_author, b, sizeof(b), tw);
    text_draw_top(fb, &vi_regular_14, lx, r.y + 62 + nl * 51, b, 0, 15, 0);
    /* thanh tiến độ kiểu máy nhạc: ống mảnh, phần đã đọc đặc */
    int by = r.y + r.h - 74;
    fb_draw_round_rect(fb, lx, by, tw, 16, 8, 2, 0);
    int fw = (tw - 6) * st->continue_pct / 100;
    if (fw > 0) fb_fill_round_rect(fb, lx + 3, by + 3, fw, 10, 5, 0);
    char p[16];
    snprintf(p, sizeof(p), "%d%%", st->continue_pct);
    text_draw_top(fb, &vi_regular_14, lx, by + 24, p, 0, 15, 0);
    text_truncate(&vi_regular_14, st->continue_sub, b, sizeof(b), tw - 80);
    text_draw_right(fb, &vi_regular_14, lx + tw, by + 24, b, 0, 15, 0);
    if (hl) fb_draw_rect(fb, 6, r.y + 6, FB_W - 12, r.h - 12, 4, 0);
}

static void player_row(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                       ui_rect_t r, bool hl) {
    uint8_t fg = hl ? 15 : 0, bg = hl ? 0 : 15;
    if (hl) fb_fill_rect(fb, r.x, r.y, r.w, r.h, 0);
    else fb_hline(fb, MARGIN, r.y + r.h - 1, CONTENT_W, 11);
    const char *lab = hub_label(st, d);
    if (!lab) lab = "—";
    icon_slot_draw(fb, hub_slot(d->id), hl, MARGIN + 22, r.y + r.h / 2, 40, fg);
    char b[64], t[96];
    hub_line(st, d, b, sizeof(b));
    /* dòng phụ giữ tối đa 200 px, tên lấy phần còn lại; tên ngắn thì
     * dòng phụ được dài ra */
    int sw = text_width(&vi_regular_14, b);
    text_truncate(&vi_bold_17, lab, t, sizeof(t),
                  CONTENT_W - 112 - (sw < 200 ? sw : 200));
    text_draw_top(fb, &vi_bold_17, MARGIN + 62, r.y + 22, t, fg, bg, 0);
    int room = CONTENT_W - 62 - 30 - text_width(&vi_bold_17, t) - 20;
    text_truncate(&vi_regular_14, b, t, sizeof(t), room);
    text_draw_right(fb, &vi_regular_14, FB_W - MARGIN - 30, r.y + 26, t, fg,
                    bg, 0);
    draw_chevron(fb, FB_W - MARGIN - 14, r.y + r.h / 2, 18, fg);
}

/* ---- 8. Đồng hồ: mặt số lớn, 4 công tắc, 4 nút tròn. */
static void clock_page(fb_t *fb, const ui_state_t *st) {
    char l[24];
    snprintf(l, sizeof(l), "%s%s", st->wifi_on ? "WiFi " : "",
             st->bt_on ? "BT" : "");
    text_draw_top(fb, &vi_regular_14, MARGIN, 14, l, 0, 15, 0);
    draw_battery_right(fb, st, FB_W - MARGIN, 14, 0, 15);
    text_draw_centered(fb, &vi_digits_80, FB_W / 2, 36, st->clock_str, 0, 15, 0);
    text_draw_centered(fb, &vi_bold_17, FB_W / 2, 206, st->date_str, 0, 15, 0);
}

static void clock_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                       ui_rect_t r, bool hl) {
    char b[96], t[96];
    hub_line(st, d, b, sizeof(b));
    if (d->id == HT_CONTINUE) {
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 28, hl ? 6 : 3, 0);
        icon_slot_draw(fb, IS_BOOK, true, r.x + 64, r.y + r.h / 2, 64, 0);
        int lx = r.x + 120, tw = r.w - 150;
        const char *title = st->continue_pct >= 0 ? st->continue_title
                                                  : "Thư viện trống";
        text_truncate(&vi_bold_21, title, t, sizeof(t), tw);
        text_draw_top(fb, &vi_bold_21, lx, r.y + 24, t, 0, 15, 0);
        text_truncate(&vi_regular_14, b, t, sizeof(t), tw);
        text_draw_top(fb, &vi_regular_14, lx, r.y + 82, t, 0, 15, 0);
        if (st->continue_pct >= 0) {
            fb_fill_round_rect(fb, lx, r.y + 128, tw, 12, 6, 12);
            int fw = tw * st->continue_pct / 100;
            if (fw >= 12) fb_fill_round_rect(fb, lx, r.y + 128, fw, 12, 6, 0);
        }
        return;
    }
    if (d->id == HT_LIB_BTN || (d->id >= HT_GO_TRUYEN && d->id <= HT_GO_CAIDAT)) {
        int cx = r.x + r.w / 2, cy = r.y + 72;
        if (hl) fb_fill_circle(fb, cx, cy, 64, 0);
        else fb_draw_circle(fb, cx, cy, 64, 3, 0);
        icon_slot_draw(fb, hub_slot(d->id), hl, cx, cy, 60, hl ? 15 : 0);
        text_truncate(&vi_regular_14,
                      d->id == HT_GO_TRUYEN ? "Truyền" : d->label, t,
                      sizeof(t), r.w - 8);
        text_draw_centered(fb, &vi_regular_14, cx, r.y + 150, t, 0, 15, 0);
        return;
    }
    /* công tắc: đang bật thì đặc đen */
    bool on = (d->id == HT_WIFI_MINI && st->wifi_on) ||
              (d->id == HT_LIGHT_MINI && st->brightness > 0);
    uint8_t fg = on ? 15 : 0, bg = on ? 0 : 15;
    if (on) fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, 36, 0);
    else fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 36, 3, 0);
    if (hl) fb_draw_round_rect(fb, r.x - 8, r.y - 8, r.w + 16, r.h + 16, 42, 4, 0);
    icon_slot_draw(fb, hub_slot(d->id), on, r.x + 64, r.y + 64, 64, fg);
    text_draw_top(fb, &vi_bold_17, r.x + 28, r.y + 108, d->label, fg, bg, 0);
    text_truncate(&vi_regular_14, b, t, sizeof(t), r.w - 56);
    text_draw_top(fb, &vi_regular_14, r.x + 28, r.y + 146, t, fg, bg, 0);
}

/* ---- 9. Nhật báo: tên báo, bài chính = sách đang đọc, tin vắn, mục lục. */
static void news_page(fb_t *fb, const ui_state_t *st) {
    char l[64];
    text_draw_top(fb, &vi_serif_14, MARGIN, 12, st->date_str, 0, 15, 0);
    snprintf(l, sizeof(l), "%s", st->clock_str);
    text_draw_centered(fb, &vi_serif_14, FB_W / 2, 12, l, 0, 15, 0);
    draw_battery_right(fb, st, FB_W - MARGIN, 12, 0, 15);
    fb_fill_rect(fb, MARGIN, 52, CONTENT_W, 1, 0);
    text_draw_centered(fb, &vi_mast_34, FB_W / 2, 56, "Nhật Báo Sách", 0, 15, 0);
    fb_fill_rect(fb, MARGIN, 150, CONTENT_W, 4, 0);
    fb_fill_rect(fb, MARGIN, 158, CONTENT_W, 1, 0);
    if (st->book_count > 0) {
        snprintf(l, sizeof(l), "Thư viện %d cuốn · số ra hôm nay", st->book_count);
    } else {
        snprintf(l, sizeof(l), "Số ra hôm nay");
    }
    text_draw_centered(fb, &vi_serif_14, FB_W / 2, 162, l, 0, 15, 0);
    fb_fill_rect(fb, MARGIN, 198, CONTENT_W, 1, 0);
    fb_fill_rect(fb, MARGIN, 636, CONTENT_W, 2, 0);
    text_draw_top(fb, &vi_bold_17, MARGIN, 640, "TIN VẮN · SÁCH MỞ GẦN ĐÂY",
                  0, 15, 0);
    fb_vline(fb, 232, 684, 196, 0);
    fb_vline(fb, 448, 684, 196, 0);
    fb_fill_rect(fb, MARGIN, 898, CONTENT_W, 2, 0);
    text_draw_top(fb, &vi_bold_17, MARGIN, 902, "MỤC LỤC", 0, 15, 0);
    fb_vline(fb, FB_W / 2, 950, 228, 0);
}

static void news_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                      ui_rect_t r, bool hl) {
    char b[96], t[96];
    hub_line(st, d, b, sizeof(b));
    if (d->id == HT_CONTINUE) {
        text_draw_top(fb, &vi_bold_17, r.x, r.y + 4,
                      st->continue_pct >= 0 ? "ĐANG ĐỌC" : "THƯ VIỆN", 0, 15, 0);
        const char *title = st->continue_pct >= 0 ? st->continue_title
                                                  : "Chưa có sách đang đọc";
        int y = text_draw_wrapped(fb, &vi_serif_bold_21, r.x, r.y + 40, r.w,
                                  52, 2, title, 0, 15);
        ui_rect_t c = {r.x, y + 12, 170, r.y + r.h - y - 24};
        if (!paint_continue_cover(fb, st, c)) cover_placeholder(fb, c, NULL, 0);
        fb_draw_rect(fb, c.x, c.y, c.w, c.h, 1, 0);
        int lx = c.x + c.w + 20, tw = r.x + r.w - lx;
        char body[200], au[80] = "";
        if (st->continue_author[0]) {
            snprintf(au, sizeof(au), "Tác giả %s. ", st->continue_author);
        }
        if (st->continue_pct < 0) {
            snprintf(body, sizeof(body), "Chép sách vào thẻ rồi chạm vào "
                     "đây để mở Thư viện.");
        } else if (st->continue_sub[0]) {
            snprintf(body, sizeof(body), "%sBạn đang ở %s, đã đọc %d%%. "
                     "Chạm vào bài để đọc tiếp.", au, st->continue_sub,
                     st->continue_pct);
        } else {
            snprintf(body, sizeof(body), "%sBạn đã đọc %d%% cuốn này. "
                     "Chạm vào bài để đọc tiếp.", au, st->continue_pct);
        }
        text_draw_wrapped(fb, &vi_serif_14, lx, c.y, tw, 36,
                          (c.h) / 36, body, 0, 15);
        if (hl) fb_draw_rect(fb, r.x - 10, r.y - 4, r.w + 20, r.h + 4, 4, 0);
        return;
    }
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        const char *lab = hub_label(st, d);
        int x = r.x + 12, w = r.w - 24;
        if (hl) fb_draw_rect(fb, r.x + 2, r.y, r.w - 4, r.h, 4, 0);
        if (!lab) return;
        int y = text_draw_wrapped(fb, &vi_bold_17, x, r.y + 12, w, 40, 3,
                                  lab, 0, 15);
        text_draw_top(fb, &vi_serif_14, x, y + 4, b, 0, 15, 0);
        return;
    }
    /* mục lục: hai cột, mỗi mục một dòng tên + dòng phụ */
    uint8_t fg = hl ? 15 : 0, bg = hl ? 0 : 15;
    int x = r.x + (r.x > FB_W / 2 ? 16 : 0);
    if (hl) fb_fill_rect(fb, r.x, r.y, r.w, r.h - 4, 0);
    text_draw_top(fb, &vi_bold_17, x + 6, r.y + 2, d->label, fg, bg, 0);
    text_truncate(&vi_serif_14, b, t, sizeof(t), r.w - 22);
    text_draw_top(fb, &vi_serif_14, x + 6, r.y + 38, t, fg, bg, 0);
}

/* ---- 10. Terminal: nền đen, chữ đơn cách, dòng lệnh. */
#define TM_DIM 9
static void term_page(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, 0, FB_W, FB_H, 0);
    char l[96];
    snprintf(l, sizeof(l), "[%s] pin %d%%  wifi:%s  bt:%s", st->clock_str,
             st->battery_pct, st->wifi_on ? "bật" : "tắt",
             st->bt_on ? "bật" : "tắt");
    text_draw_top(fb, &vi_mono_14, MARGIN, 14, l, TM_DIM, 0, 0);
    fb_hline(fb, MARGIN, 56, CONTENT_W, 5);
    text_draw_top(fb, &vi_mono_bold_17, MARGIN, 80, "$ cat đang-đọc.txt", 15, 0, 0);
    text_draw_top(fb, &vi_mono_bold_17, MARGIN, 392, "$ ls ~/", 15, 0, 0);
    /* dấu nhắc chờ lệnh + con trỏ khối */
    int y = 440 + 9 * 70 + 24;
    text_draw_top(fb, &vi_mono_bold_17, MARGIN, y, "$", 15, 0, 0);
    fb_fill_rect(fb, MARGIN + 30, y + 4, 18, 36, 15);
}

static void term_tile(fb_t *fb, const ui_state_t *st, const home_tile_t *d,
                      ui_rect_t r, bool hl) {
    char b[96], t[96];
    hub_line(st, d, b, sizeof(b));
    if (d->id == HT_CONTINUE) {
        int x = MARGIN, w = CONTENT_W;
        if (hl) fb_draw_rect(fb, 8, r.y, FB_W - 16, r.h, 2, 15);
        const char *title = st->continue_pct >= 0 ? st->continue_title
                                                  : "(trống)";
        int y = text_draw_wrapped(fb, &vi_mono_bold_17, x, r.y + 10, w, 46, 2,
                                  title, 15, 0);
        snprintf(t, sizeof(t), "tác giả: %s",
                 st->continue_author[0] ? st->continue_author : "—");
        text_truncate(&vi_mono_14, t, b, sizeof(b), w);
        text_draw_top(fb, &vi_mono_14, x, y + 6, b, TM_DIM, 0, 0);
        if (st->continue_pct >= 0) {
            /* thanh tiến độ bằng ký tự: [#####.....] 37% */
            char bar[64];
            int nb = 28, k = nb * st->continue_pct / 100, i = 0;
            bar[i++] = '[';
            for (int j = 0; j < nb; j++) bar[i++] = j < k ? '#' : '.';
            snprintf(bar + i, sizeof(bar) - i, "] %d%%", st->continue_pct);
            text_draw_top(fb, &vi_mono_14, x, y + 46, bar, 15, 0, 0);
            if (st->continue_sub[0]) {
                text_truncate(&vi_mono_14, st->continue_sub, b, sizeof(b), w);
                text_draw_top(fb, &vi_mono_14, x, y + 86, b, TM_DIM, 0, 0);
            }
        }
        return;
    }
    static const char *const DIRS[] = {
        [HT_LIB_BTN] = "thư-viện/", [HT_GO_TRUYEN] = "truyền-sách/",
        [HT_GO_THIETBI] = "thiết-bị/", [HT_GO_CAIDAT] = "cài-đặt/",
        [HT_WIFI_MINI] = "wifi", [HT_LIGHT_MINI] = "đèn"};
    uint8_t fg = hl ? 0 : 15, bg = hl ? 15 : 0, dim = hl ? 0 : TM_DIM;
    if (hl) fb_fill_rect(fb, r.x + 12, r.y + 6, r.w - 24, r.h - 12, 15);
    const char *lab;
    char nm[96];
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        lab = hub_label(st, d);
        if (!lab) return;
        snprintf(nm, sizeof(nm), "gần-đây/%s", lab);
        lab = nm;
    } else {
        lab = (d->id < (int)(sizeof(DIRS) / sizeof(DIRS[0])) && DIRS[d->id])
                  ? DIRS[d->id] : d->label;
    }
    int sw = text_width(&vi_mono_14, b);
    text_truncate(&vi_mono_bold_17, lab, t, sizeof(t),
                  CONTENT_W - 40 - (sw < 200 ? sw : 200));
    text_draw_top(fb, &vi_mono_bold_17, MARGIN + 4, r.y + 13, t, fg, bg, 0);
    int room = CONTENT_W - 8 - text_width(&vi_mono_bold_17, t) - 24;
    text_truncate(&vi_mono_14, b, t, sizeof(t), room);
    text_draw_right(fb, &vi_mono_14, FB_W - MARGIN - 4, r.y + 18, t, dim, bg, 0);
}

/* Bộ icon của từng kiểu (ICON_PACK_* sinh trong icons_gen.h). */
static int theme_pack(int th) {
    switch (th) {
        case UI_THEME_KINDLE: return ICON_PACK_ICONOIR;
        case UI_THEME_CROSSPOINT: return ICON_PACK_LUCIDE; /* như CrossPoint */
        case UI_THEME_GALLERY: return ICON_PACK_MATSHARP;
        case UI_THEME_DARK: return ICON_PACK_BOOTSTRAP;
        case UI_THEME_PALM: return ICON_PACK_PIXEL;
        case UI_THEME_BLACKBERRY: return ICON_PACK_TABLER;
        case UI_THEME_LIST: return ICON_PACK_LUCIDE;    /* nét mảnh, tối giản */
        case UI_THEME_PLAYER: return ICON_PACK_MATROUND;
        case UI_THEME_CLOCK: return ICON_PACK_HERO;
        case UI_THEME_NEWS: return ICON_PACK_MATSHARP;  /* góc vuông như chữ in */
        case UI_THEME_TERM: return ICON_PACK_CARBON;
        default: return ICON_PACK_PHOSPHOR;
    }
}

/* ------------------------------------------------------- vẽ theo kiểu */
static int dock_style_of(int th) {
    switch (th) {
        case UI_THEME_KINDLE: return 0;
        case UI_THEME_CROSSPOINT: return 1;
        case UI_THEME_PALM: return 3;
        case UI_THEME_GALLERY:
        case UI_THEME_BLACKBERRY: return 2;
        default: return -1; /* Tenor / Tối: thanh đáy thẻ nổi gốc */
    }
}

/* Dải trên cùng ở mục con của kiểu hub: "← Trang chính" trái (vùng chạm
 * HUB_BACK), tên mục giữa, pin phải. Kiểu cụ thể có thể vẽ khác. */
static void theme_hub_header(fb_t *fb, const ui_state_t *st, int th) {
    (void)th;
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y + 2, FB_GRAY_WHITE);
    /* "← <tên mục>": một cụm, chạm vào là về (tên giữa đè lên chữ trái) */
    char t[48];
    snprintf(t, sizeof(t), "← %s", TAB_LABELS[st->active_tab]);
    text_draw_top(fb, &vi_bold_17, MARGIN, 12, t, 0, 15, 0);
    draw_battery_right(fb, st, FB_W - MARGIN, 16, 0, 15);
    fb_fill_rect(fb, 0, STATUS_DIVIDER_Y, FB_W, 2, 0);
}

/* Tab Đọc của các kiểu có bố cục riêng (Kindle, CrossPoint, Phòng tranh,
 * PalmOS, BlackBerry). Tenor/Tối đi đường cũ trong ui_render_home. */
static void theme_render_doc(fb_t *fb, const ui_state_t *st, int th) {
    int n = ui_home_tile_count(TAB_DOC);
    switch (th) {
        case UI_THEME_KINDLE: kindle_status(fb, st); kindle_page(fb, st); break;
        case UI_THEME_CROSSPOINT: cp_status(fb, st); cp_page(fb, st); break;
        case UI_THEME_PALM: palm_status(fb, st); palm_page(fb, st); break;
        case UI_THEME_BLACKBERRY: bb_status(fb, st); break;
        case UI_THEME_LIST: list_page(fb, st); break;
        case UI_THEME_PLAYER: player_page(fb, st); break;
        case UI_THEME_CLOCK: clock_page(fb, st); break;
        case UI_THEME_NEWS: news_page(fb, st); break;
        case UI_THEME_TERM: term_page(fb, st); break;
        default: break;
    }
    /* Phòng tranh: bìa (ô 1) phủ cả màn, vẽ trước; nút Thư viện (ô 0)
     * vẽ đè sau — thứ tự ô giữ Thư viện đứng trước để chạm trúng nó. */
    for (int k = 0; k < n; k++) {
        int idx = (th == UI_THEME_GALLERY) ? n - 1 - k : k;
        const home_tile_t *d = home_tile_at(TAB_DOC, idx);
        ui_rect_t r = home_tile_rect_of(d);
        bool hl = st->highlight == idx;
        switch (th) {
            case UI_THEME_KINDLE: kindle_tile(fb, st, d, r, hl); break;
            case UI_THEME_CROSSPOINT: cp_tile(fb, st, d, r, hl); break;
            case UI_THEME_GALLERY: gallery_tile(fb, st, d, r, hl); break;
            case UI_THEME_PALM:
            case UI_THEME_BLACKBERRY: {
                bool bb = th == UI_THEME_BLACKBERRY;
                if (d->id == HT_CONTINUE) handheld_hero(fb, st, r, hl, bb);
                else handheld_cell(fb, st, d, r, hl, bb);
                break;
            }
            case UI_THEME_LIST: list_tile(fb, st, d, r, hl); break;
            case UI_THEME_PLAYER:
                if (d->id == HT_CONTINUE) player_now(fb, st, r, hl);
                else player_row(fb, st, d, r, hl);
                break;
            case UI_THEME_CLOCK: clock_tile(fb, st, d, r, hl); break;
            case UI_THEME_NEWS: news_tile(fb, st, d, r, hl); break;
            case UI_THEME_TERM: term_tile(fb, st, d, r, hl); break;
            default: break;
        }
    }
    if (th == UI_THEME_GALLERY) gallery_overlay(fb, st);
}
