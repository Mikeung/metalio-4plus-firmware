// btnui.c — xem btnui.h. Phong cách vẽ bám settings_ui/readcfg
// (tiêu đề + "←", hàng viền xám, ô đang chọn tô đậm).
#include "btnui.h"

#include <stdio.h>

#include "btnmap.h"
#include "esp_log.h"
#include "fonts.h"
#include "text.h"
#include "ui.h"

static const char *TAG = "btnui";

#define B_MARGIN UI_MARGIN
#define B_TAB_Y 128
#define B_TAB_H 56
#define B_TAB_GAP 12
#define B_BODY_TOP 234
#define B_PROF_W 310
#define B_PROF_H 70
#define B_PROF_GAP 16
#define B_ROW_TOP 438
#define B_ROW_H 88
#define B_ROW_GAP 8
#define B_FROW_H 88
#define B_FROW_GAP 6
#define B_RESET_Y 1096
#define B_RESET_H 88

/* View hien tai cua trang: 0 = nut cung (VOL), 1 = phim truoc
 * trong doc, 2 = phim truoc ngoai doc. Chi la trang thai UI cua
 * phien (khong ben hoa). */
static int s_view = 0;

static ui_rect_t tab_rect(int i) {
    int w = (FB_W - 2 * B_MARGIN - 2 * B_TAB_GAP) / 3;
    ui_rect_t r = {B_MARGIN + i * (w + B_TAB_GAP), B_TAB_Y, w, B_TAB_H};
    return r;
}

static const char *tab_name(int i) {
    switch (i) {
        case 1: return "Trước (Đọc)";
        case 2: return "Ngoài đọc";
        default: return "Nút cứng";
    }
}

static ui_rect_t prof_rect(int i) {
    ui_rect_t r = {B_MARGIN + (i % 2) * (B_PROF_W + B_PROF_GAP),
                   B_BODY_TOP + (i / 2) * (B_PROF_H + 10), B_PROF_W,
                   B_PROF_H};
    return r;
}

static ui_rect_t slot_rect(int slot) {
    ui_rect_t r = {B_MARGIN, B_ROW_TOP + slot * (B_ROW_H + B_ROW_GAP),
                   FB_W - 2 * B_MARGIN, B_ROW_H};
    return r;
}

static ui_rect_t front_rect(int slot) {
    ui_rect_t r = {B_MARGIN,
                   B_BODY_TOP + slot * (B_FROW_H + B_FROW_GAP),
                   FB_W - 2 * B_MARGIN, B_FROW_H};
    return r;
}

static ui_rect_t reset_rect(void) {
    ui_rect_t r = {B_MARGIN, B_RESET_Y, FB_W - 2 * B_MARGIN, B_RESET_H};
    return r;
}

static const char *prof_short_name(int i) {
    switch (i) {
        case BTN_PROFILE_COMBO1: return "1. Tiêu chuẩn";
        case BTN_PROFILE_COMBO2: return "2. Một tay";
        case BTN_PROFILE_COMBO3: return "3. Đèn & màn";
        default: return "Tuỳ chỉnh";
    }
}

static void render_tabs(fb_t *fb) {
    for (int i = 0; i < 3; i++) {
        ui_rect_t r = tab_rect(i);
        ui_draw_pill(fb, r, tab_name(i), i == s_view, false);
    }
}

static void render_view_vol(fb_t *fb) {
    ui_draw_section(fb, B_MARGIN, 200, UI_CONTENT_W, "HỒ SƠ ĐẶT SẴN", NULL);
    uint8_t prof = btnmap_profile();
    for (int i = 0; i < BTN_PROFILE_COUNT; i++) {
        ui_draw_pill(fb, prof_rect(i), prof_short_name(i), i == (int)prof,
                     false);
    }

    char status[80];
    snprintf(status, sizeof(status), "Đang dùng: %s",
             btn_profile_name(prof));
    ui_draw_section(fb, B_MARGIN, 404, UI_CONTENT_W, "CÁC Ô NÚT ÂM LƯỢNG",
                    status);

    for (int s = 0; s < BTNMAP_SLOT_COUNT; s++) {
        ui_rect_t r = slot_rect(s);
        ui_draw_row(fb, r, btn_slot_name(s),
                    btn_action_name(btnmap_effective_slot(s)), "Đổi >", false,
                    false);
    }

    text_draw_wrapped(
        fb, &vi_regular_14, B_MARGIN, 1020, UI_CONTENT_W,
        vi_regular_14.advance_y, 3,
        "Chạm 1 hàng để đổi hành động (chỉ áp dụng trong màn hình đọc sách).",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
}

/* Hai view phim truoc dung chung khung 9 hang + hang khoi phuc;
 * chi khac nguon du lieu (trong doc: btn_action_t; ngoai doc:
 * front_out_action_t). */
static void render_view_front(fb_t *fb, bool in_reader) {
    ui_draw_section(fb, B_MARGIN, 200, UI_CONTENT_W,
                    in_reader ? "PHÍM TRƯỚC TRONG ĐỌC SÁCH"
                              : "PHÍM TRƯỚC NGOÀI ĐỌC SÁCH",
                    "Chạm để đổi");
    for (int s = 0; s < BTNMAP_FRONT_SLOT_COUNT; s++) {
        ui_rect_t r = front_rect(s);
        const char *act = in_reader
            ? btn_action_name(btnmap_front_get(s))
            : btn_front_out_action_name(btnmap_front_out_get(s));
        ui_draw_row(fb, r, btn_front_slot_name(s), act, "Đổi >", false, false);
    }
    ui_rect_t rr = reset_rect();
    ui_draw_pill(fb, rr,
                 in_reader ? "Khôi phục mặc định (trong đọc)"
                           : "Khôi phục mặc định (ngoài đọc)",
                 false, false);
}

void btnui_render(fb_t *fb) {
    ui_draw_header(fb, "Gán nút bấm", NULL);
    render_tabs(fb);
    if (s_view == 1) {
        render_view_front(fb, true);
    } else if (s_view == 2) {
        render_view_front(fb, false);
    } else {
        render_view_vol(fb);
    }
}

btnui_action_t btnui_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return BTNUI_ACT_BACK;
    }
    for (int i = 0; i < 3; i++) {
        if (ui_rect_contains(tab_rect(i), x, y)) {
            if (i != s_view) {
                s_view = i;
                ESP_LOGI(TAG, "trang nut bam: chuyen view %s",
                         tab_name(i));
                return BTNUI_ACT_VIEW;
            }
            return BTNUI_ACT_NONE;
        }
    }
    if (s_view == 1 || s_view == 2) {
        bool in_reader = s_view == 1;
        if (ui_rect_contains(reset_rect(), x, y)) {
            if (in_reader) {
                btnmap_front_reset();
            } else {
                btnmap_front_out_reset();
            }
            ESP_LOGI(TAG, "trang nut bam: khoi phuc mac dinh phim "
                          "truoc (%s)",
                     in_reader ? "trong doc" : "ngoai doc");
            return BTNUI_ACT_CHANGED;
        }
        for (int s = 0; s < BTNMAP_FRONT_SLOT_COUNT; s++) {
            if (ui_rect_contains(front_rect(s), x, y)) {
                if (in_reader) {
                    btn_action_t cur = btnmap_front_get(s);
                    btn_action_t next = (btn_action_t)(
                        ((int)cur + 1) % (int)BACT_COUNT);
                    btnmap_front_set(s, next);
                    ESP_LOGI(TAG, "trang nut bam: o %s (doc) quay "
                                  "vong %s -> %s",
                             btn_front_slot_name(s),
                             btn_action_name(cur),
                             btn_action_name(next));
                } else {
                    front_out_action_t cur = btnmap_front_out_get(s);
                    front_out_action_t next = (front_out_action_t)(
                        ((int)cur + 1) % (int)FOUT_COUNT);
                    btnmap_front_out_set(s, next);
                    ESP_LOGI(TAG, "trang nut bam: o %s (ngoai) quay "
                                  "vong %s -> %s",
                             btn_front_slot_name(s),
                             btn_front_out_action_name(cur),
                             btn_front_out_action_name(next));
                }
                return BTNUI_ACT_CHANGED;
            }
        }
        return BTNUI_ACT_NONE;
    }
    for (int i = 0; i < BTN_PROFILE_COUNT; i++) {
        if (ui_rect_contains(prof_rect(i), x, y)) {
            btnmap_set_profile((uint8_t)i);
            ESP_LOGI(TAG, "trang nut bam: chon ho so %s",
                     btn_profile_name((uint8_t)i));
            return BTNUI_ACT_CHANGED;
        }
    }
    for (int s = 0; s < BTNMAP_SLOT_COUNT; s++) {
        if (ui_rect_contains(slot_rect(s), x, y)) {
            /* Sửa ô: đang ở combo thì chuyển sang Tuỳ chỉnh trước
             * (hạt giống = bản đồ combo), rồi quay vòng hành động
             * của ô trên bản đồ tuỳ chỉnh. */
            btnmap_custom_begin_from_current();
            btn_action_t cur = btnmap_custom_get(s);
            btn_action_t next =
                (btn_action_t)(((int)cur + 1) % (int)BACT_COUNT);
            btnmap_custom_set(s, next);
            ESP_LOGI(TAG, "trang nut bam: o %s quay vong %s -> %s",
                     btn_slot_name(s), btn_action_name(cur),
                     btn_action_name(next));
            return BTNUI_ACT_CHANGED;
        }
    }
    return BTNUI_ACT_NONE;
}
