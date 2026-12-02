/*
 * tts_ui.c — Giao dien chon giong, toc do (0.8-1.5), am luong va tai goi
 * giong qua WiFi (hoac huong dan chep tay vao /sdcard/tts/).
 */
#include "tts_ui.h"

#include <stdio.h>
#include <string.h>

#include "fonts.h"
#include "library.h"
#include "reader.h"
#include "text.h"
#include "tts_dl.h"
#include "tts_runner.h"
#include "tts_voices.h"
#include "ui.h"
#include "wifi_manager.h"

#define T_MARGIN     24
#define T_W          (FB_W - 2 * T_MARGIN)
#define T_SPD_Y      124
#define T_VOL_Y      200
#define T_HL_Y       276
#define T_CTRL_H     68
#define T_LIST_LBL_Y 352
#define T_LIST_TOP   388
#define T_ROW_H      82
#define T_NOTE_Y     886
#define T_BTN_Y      980
#define T_BTN_H      88

static tts_prefs_t *s_prefs;
static void (*s_on_changed)(void);
static bool s_from_reader;
static char s_note[128];

static ui_rect_t rc(int x, int y, int w, int h) {
    ui_rect_t r = {x, y, w, h};
    return r;
}

void tts_ui_bind(tts_prefs_t *live, void (*on_changed)(void)) {
    s_prefs = live;
    s_on_changed = on_changed;
}

void tts_ui_enter(bool from_reader, const char *err_hint) {
    s_from_reader = from_reader;
    if (err_hint && err_hint[0]) {
        snprintf(s_note, sizeof(s_note), "%s", err_hint);
    } else {
        s_note[0] = '\0';
    }
    library_ensure_mounted();
}

bool tts_ui_from_reader(void) {
    return s_from_reader;
}

void tts_ui_set_note(const char *msg) {
    if (msg) {
        snprintf(s_note, sizeof(s_note), "%s", msg);
    } else {
        s_note[0] = '\0';
    }
}

static void draw_stepper(fb_t *fb, int y, const char *label,
                         const char *val_str) {
    ui_rect_t card = {T_MARGIN, y, T_W, T_CTRL_H};
    ui_draw_card_box(fb, card, false, false);
    char lbuf[64];
    text_truncate(&vi_bold_17, label, lbuf, sizeof(lbuf), 380 - (T_MARGIN + 24));
    text_draw_top(fb, &vi_bold_17, T_MARGIN + 18, y + 16, lbuf,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    ui_draw_pill(fb, rc(380, y + 8, 76, T_CTRL_H - 16), "−", false, false);
    text_draw_centered(fb, &vi_bold_17, 514, y + 16, val_str,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    ui_draw_pill(fb, rc(572, y + 8, 76, T_CTRL_H - 16), "+", false, false);
}

static void draw_toggle_row(fb_t *fb, int y, const char *label, bool on) {
    ui_draw_toggle_row(fb, rc(T_MARGIN, y, T_W, T_CTRL_H), label, NULL, on,
                       false);
}

void tts_ui_render(fb_t *fb) {
    bool wifi_ok = wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED;
    ui_draw_header(fb, "Đọc to (TTS)", wifi_ok ? "WiFi: Đã nối" : "WiFi: Tắt");

    uint16_t spd = s_prefs ? s_prefs->speed_x100 : TTS_SPEED_DEFAULT;
    uint8_t vol = s_prefs ? s_prefs->volume : TTS_VOLUME_DEFAULT;
    bool hl_on = s_prefs ? s_prefs->highlight : true;
    const char *cur_vid = s_prefs ? s_prefs->voice_id : TTS_DEFAULT_VOICE_ID;

    char vbuf[24];
    snprintf(vbuf, sizeof(vbuf), "%u.%ux", (unsigned)(spd / 100),
             (unsigned)((spd % 100) / 10));
    draw_stepper(fb, T_SPD_Y, "Tốc độ (0.8–1.5)", vbuf);

    snprintf(vbuf, sizeof(vbuf), "%u%%", (unsigned)vol);
    draw_stepper(fb, T_VOL_Y, "Âm lượng loa", vbuf);

    draw_toggle_row(fb, T_HL_Y, "Tô sáng câu đang đọc", hl_on);

    ui_draw_section(fb, T_MARGIN, T_LIST_LBL_Y, T_W,
                    "CHỌN GIỌNG (WIFI HOẶC CHÉP SD)", NULL);

    for (size_t i = 0; i < TTS_VOICE_COUNT; i++) {
        const tts_voice_info_t *v = &TTS_VOICES[i];
        int y = T_LIST_TOP + (int)i * T_ROW_H;
        bool sel = (strcmp(cur_vid, v->id) == 0);
        bool inst = tts_voice_is_installed(v, NULL, 0);

        ui_rect_t row = {T_MARGIN, y + 3, T_W, T_ROW_H - 6};
        ui_draw_card_box(fb, row, sel, false);
        /* Ve o tron chon giong bang hinh (font UI khong co U+25CF/U+25CB). */
        int rx = T_MARGIN + 28;
        int ry = y + 28;
        if (sel) {
            fb_fill_circle(fb, rx, ry, 10, FB_GRAY_BLACK);
        } else {
            fb_draw_circle(fb, rx, ry, 9, 3, FB_GRAY_BLACK);
        }
        char tbuf[96];
        text_truncate(&vi_bold_17, v->label, tbuf, sizeof(tbuf), T_W - 70);
        text_draw_top(fb, &vi_bold_17, T_MARGIN + 52, y + 9, tbuf,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

        char sbuf[64], sfit[64];
        if (inst) {
            snprintf(sbuf, sizeof(sbuf), "Sẵn sàng trên SD");
        } else {
            uint32_t kb = (v->approx_zip_bytes +
                           (v->needs_lex && !tts_lex_is_installed(NULL, 0)
                                ? TTS_LEX_ZIP_SZ
                                : 0)) /
                          1024u;
            snprintf(sbuf, sizeof(sbuf), "Chưa có (~%u.%u MB)",
                     (unsigned)(kb / 1024), (unsigned)((kb % 1024) / 103));
        }
        text_truncate(&vi_regular_14, sbuf, sfit, sizeof(sfit), T_W - 36);
        text_draw_top(fb, &vi_regular_14, T_MARGIN + 18, y + 43, sfit,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }

    tts_dl_status_t dst;
    tts_dl_get_status(&dst);
    const char *msg = NULL;
    if (dst.phase == TTS_DL_RUNNING || dst.phase == TTS_DL_ERROR ||
        dst.phase == TTS_DL_DONE || dst.phase == TTS_DL_CANCELLED) {
        if (dst.message[0]) msg = dst.message;
    }
    if (!msg && s_note[0]) {
        msg = s_note;
    }
    if (msg) {
        text_draw_wrapped(fb, &vi_regular_14, T_MARGIN, T_NOTE_Y, T_W,
                          vi_regular_14.advance_y, 2, msg,
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    }

    const tts_voice_info_t *sel_v = tts_find_voice(cur_vid);
    bool sel_ok = tts_voice_is_installed(sel_v, NULL, 0);
    bool dl_busy = tts_dl_busy();

    if (dl_busy) {
        ui_draw_pill(fb, rc(T_MARGIN, T_BTN_Y, T_W, T_BTN_H), "Huỷ tải", true,
                     false);
    } else if (sel_ok) {
        int half = (T_W - 16) / 2;
        if (s_from_reader && reader_is_open()) {
            ui_draw_pill(fb, rc(T_MARGIN, T_BTN_Y, half, T_BTN_H),
                         tts_is_active() ? "Dừng thử" : "Nghe thử", false,
                         false);
            ui_draw_pill(fb, rc(T_MARGIN + half + 16, T_BTN_Y, half, T_BTN_H),
                         "Bắt đầu đọc", true, false);
        } else {
            ui_draw_pill(fb, rc(T_MARGIN, T_BTN_Y, T_W, T_BTN_H),
                         tts_is_active() ? "Dừng nghe thử" : "Nghe thử giọng",
                         true, false);
        }
    } else if (wifi_ok) {
        ui_draw_pill(fb, rc(T_MARGIN, T_BTN_Y, T_W, T_BTN_H),
                     "Tải gói giọng qua WiFi", true, false);
    } else {
        ui_draw_pill(fb, rc(T_MARGIN, T_BTN_Y, T_W, T_BTN_H),
                     "Mở WiFi để tải giọng", false, false);
    }

    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 58,
                       "Hoặc chép file .vtts vào /sdcard/tts/",
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

tts_ui_action_t tts_ui_handle_tap(int x, int y) {
    if (x < 120 && y < 110) {
        return TTS_UI_BACK;
    }

    if (s_prefs) {
        /* Toc do - / + */
        if (ui_rect_contains(rc(380, T_SPD_Y + 8, 76, T_CTRL_H - 16), x, y)) {
            if (s_prefs->speed_x100 > TTS_SPEED_MIN_X100) {
                s_prefs->speed_x100 -= 10;
            } else {
                s_prefs->speed_x100 = TTS_SPEED_MIN_X100;
            }
            if (s_on_changed) s_on_changed();
            return TTS_UI_CHANGED;
        }
        if (ui_rect_contains(rc(572, T_SPD_Y + 8, 76, T_CTRL_H - 16), x, y)) {
            if (s_prefs->speed_x100 < TTS_SPEED_MAX_X100) {
                s_prefs->speed_x100 += 10;
            } else {
                s_prefs->speed_x100 = TTS_SPEED_MAX_X100;
            }
            if (s_on_changed) s_on_changed();
            return TTS_UI_CHANGED;
        }
        /* Am luong - / + */
        if (ui_rect_contains(rc(380, T_VOL_Y + 8, 76, T_CTRL_H - 16), x, y)) {
            s_prefs->volume = s_prefs->volume >= 10 ? (s_prefs->volume - 10) : 0;
            tts_set_volume(s_prefs->volume);
            if (s_on_changed) s_on_changed();
            return TTS_UI_CHANGED;
        }
        if (ui_rect_contains(rc(572, T_VOL_Y + 8, 76, T_CTRL_H - 16), x, y)) {
            s_prefs->volume = s_prefs->volume <= 90 ? (s_prefs->volume + 10) : 100;
            tts_set_volume(s_prefs->volume);
            if (s_on_changed) s_on_changed();
            return TTS_UI_CHANGED;
        }
        /* Bat/tat to sang cau dang doc */
        if (ui_rect_contains(rc(T_MARGIN, T_HL_Y, T_W, T_CTRL_H), x, y)) {
            s_prefs->highlight = !s_prefs->highlight;
            if (s_on_changed) s_on_changed();
            return TTS_UI_CHANGED;
        }
        /* Chon giong */
        for (size_t i = 0; i < TTS_VOICE_COUNT; i++) {
            int ry = T_LIST_TOP + (int)i * T_ROW_H;
            if (ui_rect_contains(rc(T_MARGIN, ry + 4, T_W, T_ROW_H - 8), x, y)) {
                snprintf(s_prefs->voice_id, sizeof(s_prefs->voice_id), "%s",
                         TTS_VOICES[i].id);
                s_note[0] = '\0';
                if (s_on_changed) s_on_changed();
                return TTS_UI_CHANGED;
            }
        }
    }

    const char *cur_vid = s_prefs ? s_prefs->voice_id : TTS_DEFAULT_VOICE_ID;
    const tts_voice_info_t *sel_v = tts_find_voice(cur_vid);
    bool sel_ok = tts_voice_is_installed(sel_v, NULL, 0);
    bool dl_busy = tts_dl_busy();
    bool wifi_ok = wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED;

    if (y >= T_BTN_Y && y <= T_BTN_Y + T_BTN_H &&
        x >= T_MARGIN && x <= T_MARGIN + T_W) {
        if (dl_busy) {
            tts_dl_cancel();
            return TTS_UI_CHANGED;
        }
        if (sel_ok) {
            if (s_from_reader && reader_is_open()) {
                int half = (T_W - 16) / 2;
                if (x < T_MARGIN + half) {
                    return TTS_UI_TOGGLE_SAMPLE;
                }
                return TTS_UI_START_READ;
            }
            return TTS_UI_TOGGLE_SAMPLE;
        }
        if (wifi_ok) {
            return TTS_UI_DOWNLOAD;
        }
        return TTS_UI_OPEN_WIFI;
    }

    return TTS_UI_NONE;
}
