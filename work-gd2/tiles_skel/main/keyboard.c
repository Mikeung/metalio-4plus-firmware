// keyboard.c — xem keyboard.h.
#include "keyboard.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "fonts.h"
#include "nvs.h"
#include "text.h"
#include "vi_ime.h"

static const char *TAG = "keyboard";

#define KB_NVS_NS "kbui"
#define KB_NVS_KEY_LANG "lang"

#define MARGIN 24
#define TITLE_Y 28
#define FIELD_Y 84
#define FIELD_H 64
#define FIELD_BTN_Y 162
#define FIELD_BTN_H 52
#define KB_BOTTOM 1192 /* chan ban phim (cach day man 24) */
#define KEY_GAP 8

typedef enum {
    KA_NONE = 0,
    KA_CHAR,     /* feed ky tu c (ap dung shift neu la chu) */
    KA_SHIFT,
    KA_BACKSPACE,
    KA_SPACE,
    KA_LANG,     /* chuyen EN -> Telex -> VNI */
    KA_LAYER,    /* chuyen lop chu <-> so/ky hieu */
    KA_CLEAR,    /* xoa het (hang truong nhap) */
    KA_SHOW,     /* hien/an mat khau (hang truong nhap) */
    KA_CANCEL,
    KA_DONE,
} kb_act_id_t;

typedef struct {
    ui_rect_t rect;
    kb_act_id_t act;
    char c;          /* KA_CHAR: ky tu goc (thuong) */
    char label[10];  /* nhan hien thi (phim dac biet / ky hieu) */
} kb_key_t;

#define KB_MAX_KEYS 64

static struct {
    bool open;
    unsigned gen; /* tang moi lan keyboard_open — chong chain-open */
    char title[64];
    kb_field_t field;
    page_t return_page;
    keyboard_cb_t cb;
    void *ctx;
    vi_editor_t ed;
    vi_lang_t lang;      /* ngon ngu dang dung trong phien nay */
    bool symbols;        /* lop so/ky hieu (chi che do chu) */
    int shift;           /* 0 tat, 1 mot lan, 2 khoa */
    bool show;           /* hien mat khau that */
    kb_key_t keys[KB_MAX_KEYS];
    int key_count;
} s_kb;

/* ---------------- NVS ngon ngu ---------------- */

static vi_lang_t kb_load_lang(void) {
    nvs_handle_t h;
    uint8_t v = 0;
    if (nvs_open(KB_NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        (void)nvs_get_u8(h, KB_NVS_KEY_LANG, &v);
        nvs_close(h);
    }
    return v <= (uint8_t)VI_LANG_VNI ? (vi_lang_t)v : VI_LANG_EN;
}

static void kb_save_lang(vi_lang_t lang) {
    nvs_handle_t h;
    if (nvs_open(KB_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u8(h, KB_NVS_KEY_LANG, (uint8_t)lang);
        (void)nvs_commit(h);
        nvs_close(h);
    }
}

static const char *kb_lang_label(vi_lang_t lang) {
    switch (lang) {
        case VI_LANG_TELEX: return "Telex";
        case VI_LANG_VNI: return "VNI";
        default: return "EN";
    }
}

const char *keyboard_saved_lang_label(void) {
    return kb_lang_label(kb_load_lang());
}

void keyboard_cycle_saved_lang(void) {
    vi_lang_t cur = kb_load_lang();
    vi_lang_t next = (vi_lang_t)(((int)cur + 1) % 3);
    kb_save_lang(next);
    ESP_LOGI(TAG, "ban phim mac dinh: doi kieu go %s -> %s",
             kb_lang_label(cur), kb_lang_label(next));
}

/* ---------------- Dung bo cuc phim ---------------- */

static void kb_add_key(int x, int y, int w, int h, kb_act_id_t act,
                       char c, const char *label) {
    if (s_kb.key_count >= KB_MAX_KEYS) return;
    kb_key_t *k = &s_kb.keys[s_kb.key_count++];
    k->rect.x = x;
    k->rect.y = y;
    k->rect.w = w;
    k->rect.h = h;
    k->act = act;
    k->c = c;
    strlcpy(k->label, label ? label : "", sizeof(k->label));
}

/* Mot hang phim ky tu deu nhau: chars la chuoi ky tu, tra y tiep. */
static int kb_row_chars(int y, int h, const char *chars, int key_w) {
    int n = (int)strlen(chars);
    int total = n * key_w + (n - 1) * KEY_GAP;
    int x = (FB_W - total) / 2;
    for (int i = 0; i < n; i++) {
        char lbl[2] = {chars[i], '\0'};
        kb_add_key(x, y, key_w, h, KA_CHAR, chars[i], lbl);
        x += key_w + KEY_GAP;
    }
    return y + h + KEY_GAP;
}

/* Hang day: [phim trai][Space][,][.][Huy][Xong] — Space chiem phan
 * ngang con lai. phim trai = Lang + chuyen lop (2 phim) o lop chu,
 * 1 phim o lop ky hieu. */
static void kb_bottom_row(int y, int h) {
    int x = MARGIN;
    if (!s_kb.symbols) {
        kb_add_key(x, y, 96, h, KA_LANG, 0, kb_lang_label(s_kb.lang));
        x += 96 + KEY_GAP;
        kb_add_key(x, y, 80, h, KA_LAYER, 0, "123");
        x += 80 + KEY_GAP;
    } else {
        kb_add_key(x, y, 80, h, KA_LAYER, 0, "ABC");
        x += 80 + KEY_GAP;
        kb_add_key(x, y, 96, h, KA_LANG, 0, kb_lang_label(s_kb.lang));
        x += 96 + KEY_GAP;
    }
    const int fixed_right = 52 + KEY_GAP + 52 + KEY_GAP + 88 + KEY_GAP +
                            96; /* , . Huy Xong */
    int space_w = FB_W - MARGIN - fixed_right - x;
    kb_add_key(x, y, space_w, h, KA_SPACE, ' ', "");
    x += space_w + KEY_GAP;
    kb_add_key(x, y, 52, h, KA_CHAR, ',', ",");
    x += 52 + KEY_GAP;
    kb_add_key(x, y, 52, h, KA_CHAR, '.', ".");
    x += 52 + KEY_GAP;
    kb_add_key(x, y, 88, h, KA_CANCEL, 0, "Hủy");
    x += 88 + KEY_GAP;
    kb_add_key(x, y, 96, h, KA_DONE, 0, "Xong");
}

static void kb_build_layout(void) {
    s_kb.key_count = 0;

    /* Hang nut cua truong nhap (luon co mat trong hit-test). */
    kb_add_key(MARGIN, FIELD_BTN_Y, 150, FIELD_BTN_H, KA_CLEAR, 0,
               "Xoá hết");
    if (s_kb.field == KB_FIELD_PASSWORD) {
        kb_add_key(MARGIN + 150 + KEY_GAP, FIELD_BTN_Y, 190,
                   FIELD_BTN_H, KA_SHOW, 0,
                   s_kb.show ? "Ẩn MK" : "Hiện MK");
    }

    if (s_kb.field == KB_FIELD_NUMERIC) {
        /* Ban phim so 3x4 cho passkey BLE. */
        const int kw = 180, kh = 108, gap = 12;
        const int x0 = (FB_W - (3 * kw + 2 * gap)) / 2;
        int y = 470;
        const char *rows = "123456789";
        for (int r = 0; r < 3; r++) {
            for (int c = 0; c < 3; c++) {
                char ch = rows[r * 3 + c];
                char lbl[2] = {ch, '\0'};
                kb_add_key(x0 + c * (kw + gap), y, kw, kh, KA_CHAR, ch,
                           lbl);
            }
            y += kh + gap;
        }
        kb_add_key(x0, y, kw, kh, KA_CANCEL, 0, "Hủy");
        kb_add_key(x0 + kw + gap, y, kw, kh, KA_CHAR, '0', "0");
        kb_add_key(x0 + 2 * (kw + gap), y, kw, kh, KA_BACKSPACE, 0,
                   "Xoá");
        y += kh + gap;
        kb_add_key(x0, y + 8, 3 * kw + 2 * gap, 84, KA_DONE, 0, "Xong");
        return;
    }

    /* Che do chu: so hang = 4 (chu) / 5 (VNI them hang so). */
    int rows = s_kb.symbols ? 4 : (s_kb.lang == VI_LANG_VNI ? 5 : 4);
    int row_h = rows == 5 ? 92 : 104;
    int y = KB_BOTTOM - (rows * row_h + (rows - 1) * KEY_GAP);

    if (s_kb.symbols) {
        y = kb_row_chars(y, row_h, "1234567890", 56);
        y = kb_row_chars(y, row_h, "@#$%&*-=+/", 56);
        y = kb_row_chars(y, row_h, "_~:;()!?'\"", 56);
        kb_bottom_row(y, row_h);
        return;
    }
    if (s_kb.lang == VI_LANG_VNI) {
        y = kb_row_chars(y, row_h, "1234567890", 56);
    }
    y = kb_row_chars(y, row_h, "qwertyuiop", 56);
    y = kb_row_chars(y, row_h, "asdfghjkl", 64);
    /* Hang 3: Shift + zxcvbnm + Xoa. */
    {
        int x = 27;
        kb_add_key(x, y, 80, row_h, KA_SHIFT, 0,
                   s_kb.shift == 2 ? "SHIFT" : "Shift");
        x += 80 + KEY_GAP;
        const char *mid = "zxcvbnm";
        for (int i = 0; mid[i]; i++) {
            char lbl[2] = {mid[i], '\0'};
            kb_add_key(x, y, 58, row_h, KA_CHAR, mid[i], lbl);
            x += 58 + KEY_GAP;
        }
        kb_add_key(x, y, 80, row_h, KA_BACKSPACE, 0, "Xoá");
        y += row_h + KEY_GAP;
    }
    kb_bottom_row(y, row_h);
}

/* ---------------- Mo / dong ---------------- */

void keyboard_open(const char *title, const char *initial,
                   kb_field_t field, page_t return_page,
                   keyboard_cb_t cb, void *ctx) {
    memset(&s_kb.keys, 0, sizeof(s_kb.keys));
    s_kb.open = true;
    s_kb.gen++;
    snprintf(s_kb.title, sizeof(s_kb.title), "%s",
             title ? title : "Nhập");
    s_kb.field = field;
    s_kb.return_page = return_page;
    s_kb.cb = cb;
    s_kb.ctx = ctx;
    /* Mat khau + passkey: mac dinh EN (go nguyen van); truong
     * thuong: ngon ngu dung gan nhat (NVS). */
    s_kb.lang = (field == KB_FIELD_NORMAL) ? kb_load_lang() : VI_LANG_EN;
    vi_editor_init(&s_kb.ed, s_kb.lang);
    vi_editor_set_text(&s_kb.ed, initial ? initial : "");
    s_kb.symbols = false;
    s_kb.shift = 0;
    s_kb.show = false;
    kb_build_layout();
    ESP_LOGI(TAG, "mo ban phim: \"%s\" field=%d lang=%s (khong log "
                  "noi dung)", s_kb.title, (int)field,
             kb_lang_label(s_kb.lang));
}

bool keyboard_is_open(void) { return s_kb.open; }

page_t keyboard_return_page(void) { return s_kb.return_page; }

ui_rect_t keyboard_field_rect(void) {
    /* Chi lay ruot o nhap (bo vien 3 px), chia het cho 4 de blit/diff nhanh. */
    ui_rect_t r = {MARGIN + 4, FIELD_Y + 4, FB_W - 2 * MARGIN - 8,
                   FIELD_H - 8};
    return r;
}

/* ---------------- Ve ---------------- */

/* Chuoi hien thi trong truong: mat khau an -> '*'; dai qua thi
 * cat dau (giu duoi dang go gan nhat), cat theo bien UTF-8. */
static void kb_field_display(char *out, size_t out_sz) {
    if (s_kb.field == KB_FIELD_PASSWORD && !s_kb.show) {
        size_t n = vi_editor_char_count(&s_kb.ed);
        if (n > 44) n = 44;
        size_t i = 0;
        while (i < n && i + 1 < out_sz) out[i++] = '*';
        out[i] = '\0';
        return;
    }
    const char *t = vi_editor_text(&s_kb.ed);
    size_t len = strlen(t);
    const int max_w = FB_W - 2 * MARGIN - 32;
    while (len > 0 && text_width(&vi_bold_17, t) > max_w) {
        /* Bo ky tu UTF-8 dau tien. */
        size_t adv = 1;
        unsigned char c = (unsigned char)t[0];
        if ((c & 0xE0) == 0xC0) adv = 2;
        else if ((c & 0xF0) == 0xE0) adv = 3;
        else if ((c & 0xF8) == 0xF0) adv = 4;
        if (adv > len) break;
        t += adv;
        len -= adv;
    }
    snprintf(out, out_sz, "%s", t);
}

static void kb_draw_field_text(fb_t *fb) {
    char disp[300];
    kb_field_display(disp, sizeof(disp));
    text_draw_top(fb, &vi_bold_17, MARGIN + 16,
                  FIELD_Y + (FIELD_H - 41) / 2, disp, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
}

void keyboard_render_field(fb_t *fb) {
    ui_rect_t r = keyboard_field_rect();
    fb_fill_rect(fb, r.x, r.y, r.w, r.h, FB_GRAY_WHITE);
    kb_draw_field_text(fb);
}

void keyboard_render(fb_t *fb) {
    kb_build_layout(); /* layout phu thuoc lang/lop/shift/show */
    fb_clear(fb, FB_GRAY_WHITE);
    char tbuf[64];
    text_truncate(&vi_bold_21, s_kb.title, tbuf, sizeof(tbuf),
                  FB_W - 2 * MARGIN);
    text_draw_top(fb, &vi_bold_21, MARGIN, TITLE_Y, tbuf,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    /* Truong nhap bo goc vien manh. */
    fb_fill_round_rect(fb, MARGIN, FIELD_Y, FB_W - 2 * MARGIN, FIELD_H,
                       UI_CARD_R, FB_GRAY_WHITE);
    fb_draw_round_rect(fb, MARGIN, FIELD_Y, FB_W - 2 * MARGIN, FIELD_H,
                       UI_CARD_R, 2, FB_GRAY_BLACK);
    kb_draw_field_text(fb);

    /* Hang nut truong + dong goi y che do. */
    for (int i = 0; i < s_kb.key_count; i++) {
        const kb_key_t *k = &s_kb.keys[i];
        if (k->act != KA_CLEAR && k->act != KA_SHOW) continue;
        ui_draw_pill(fb, k->rect, k->label, false, false);
    }
    char hint[96], hfit[96];
    if (s_kb.field == KB_FIELD_NUMERIC) {
        snprintf(hint, sizeof(hint), "Nhập mã số ghép đôi Bluetooth");
    } else if (s_kb.lang == VI_LANG_TELEX) {
        snprintf(hint, sizeof(hint),
                 "Tiếng Việt (Telex): s f r x j là dấu thanh");
    } else if (s_kb.lang == VI_LANG_VNI) {
        snprintf(hint, sizeof(hint),
                 "Tiếng Việt (VNI): phím 1-9 là dấu thanh");
    } else {
        snprintf(hint, sizeof(hint), "English: gõ nguyên văn");
    }
    text_truncate(&vi_regular_14, hint, hfit, sizeof(hfit),
                  FB_W - 2 * MARGIN);
    text_draw_top(fb, &vi_regular_14, MARGIN, FIELD_BTN_Y + FIELD_BTN_H + 14,
                  hfit, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    /* Cac phim bo goc kieu LeafHome / Kindle. */
    for (int i = 0; i < s_kb.key_count; i++) {
        const kb_key_t *k = &s_kb.keys[i];
        if (k->act == KA_CLEAR || k->act == KA_SHOW) continue;
        bool active = (k->act == KA_SHIFT && s_kb.shift != 0) ||
                      (k->act == KA_DONE);
        if (k->act == KA_DONE || k->act == KA_CANCEL) {
            ui_draw_pill(fb, k->rect, k->label, k->act == KA_DONE, false);
            continue;
        }
        uint8_t bg = active ? 11 : FB_GRAY_WHITE;
        fb_fill_round_rect(fb, k->rect.x, k->rect.y, k->rect.w, k->rect.h,
                           10, bg);
        fb_draw_round_rect(fb, k->rect.x, k->rect.y, k->rect.w, k->rect.h,
                           10, 2, FB_GRAY_BLACK);
        char lbl[10];
        if (k->act == KA_CHAR && !s_kb.symbols && s_kb.shift != 0 &&
            k->c >= 'a' && k->c <= 'z') {
            lbl[0] = (char)(k->c - 'a' + 'A');
            lbl[1] = '\0';
        } else {
            snprintf(lbl, sizeof(lbl), "%s", k->label);
        }
        if (k->act == KA_CHAR && strlen(lbl) == 1) {
            text_draw_centered(fb, &vi_bold_21, k->rect.x + k->rect.w / 2,
                               k->rect.y + (k->rect.h - 41) / 2, lbl,
                               FB_GRAY_BLACK, bg, 0);
        } else {
            text_draw_in_box_pad(fb, k->rect.x, k->rect.y, k->rect.w,
                                 k->rect.h, 4, lbl, FB_GRAY_BLACK, bg);
        }
    }
}

/* ---------------- Xu ly cham ---------------- */

static kb_action_t kb_close(bool ok) {
    unsigned gen = s_kb.gen;
    keyboard_cb_t cb = s_kb.cb;
    void *ctx = s_kb.ctx;
    char text_copy[VI_TEXT_MAX + 1];
    snprintf(text_copy, sizeof(text_copy), "%s", vi_editor_text(&s_kb.ed));
    s_kb.open = false;
    ESP_LOGI(TAG, "dong ban phim: %s (khong log noi dung)",
             ok ? "Xong" : "Huy");
    if (cb != NULL) {
        cb(ok, ok ? text_copy : NULL, ctx);
    }
    /* Callback mo tiep ban phim moi (chain) -> o lai trang ban phim. */
    if (s_kb.open && s_kb.gen != gen) {
        return KB_ACT_FULL;
    }
    return KB_ACT_CLOSED;
}

kb_action_t keyboard_handle_tap(int x, int y) {
    if (!s_kb.open) return KB_ACT_NONE;
    kb_build_layout();
    for (int i = 0; i < s_kb.key_count; i++) {
        const kb_key_t *k = &s_kb.keys[i];
        if (!ui_rect_contains(k->rect, x, y)) continue;
        switch (k->act) {
            case KA_CHAR: {
                char c = k->c;
                if (!s_kb.symbols && s_kb.shift != 0 && c >= 'a' &&
                    c <= 'z') {
                    c = (char)(c - 'a' + 'A');
                }
                vi_editor_feed(&s_kb.ed, c);
                if (s_kb.shift == 1) s_kb.shift = 0; /* shift 1 lan */
                return KB_ACT_FIELD;
            }
            case KA_SPACE:
                vi_editor_feed(&s_kb.ed, ' ');
                if (s_kb.shift == 1) s_kb.shift = 0;
                return KB_ACT_FIELD;
            case KA_BACKSPACE:
                vi_editor_backspace(&s_kb.ed);
                return KB_ACT_FIELD;
            case KA_CLEAR:
                vi_editor_clear(&s_kb.ed);
                return KB_ACT_FIELD;
            case KA_SHOW:
                s_kb.show = !s_kb.show;
                return KB_ACT_FULL;
            case KA_SHIFT:
                s_kb.shift = (s_kb.shift + 1) % 3; /* tat->1 lan->khoa */
                return KB_ACT_FULL;
            case KA_LANG: {
                vi_lang_t nl = (vi_lang_t)(((int)s_kb.lang + 1) % 3);
                s_kb.lang = nl;
                vi_editor_set_lang(&s_kb.ed, nl);
                kb_save_lang(nl);
                if (nl == VI_LANG_VNI) s_kb.symbols = false;
                ESP_LOGI(TAG, "ban phim: doi ngon ngu -> %s",
                         kb_lang_label(nl));
                return KB_ACT_FULL;
            }
            case KA_LAYER:
                s_kb.symbols = !s_kb.symbols;
                return KB_ACT_FULL;
            case KA_CANCEL:
                return kb_close(false);
            case KA_DONE:
                return kb_close(true);
            default:
                return KB_ACT_NONE;
        }
    }
    return KB_ACT_NONE;
}
