// readcfg.c — xem readcfg.h. Phong cách vẽ bám library.c (tiêu đề +
// "←", hàng viền xám, trang danh sách bằng dải cạnh).
#include "readcfg.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "fonts.h"
#include "reader.h"
#include "text.h"
#include "ttf_font.h"
#include "ui.h"

static const char *TAG = "readcfg";

#define RC_MARGIN 24
#define RC_DIVIDER_Y 120
#define RC_ROW_TOP 140
#define RC_ROW_H 94
#define RC_ROW_BOTTOM (FB_H - 110)
#define RC_ROWS_PER_PAGE ((RC_ROW_BOTTOM - RC_ROW_TOP) / RC_ROW_H)
#define RC_EDGE_W 64

static void draw_header(fb_t *fb, const char *title) {
    fb_clear(fb, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_21, RC_MARGIN, 30, "←", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    char tbuf[64];
    text_truncate(&vi_bold_21, title, tbuf, sizeof(tbuf),
                  FB_W - 96 - RC_MARGIN);
    text_draw_top(fb, &vi_bold_21, 96, 30, tbuf, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, RC_MARGIN, RC_DIVIDER_Y, FB_W - 2 * RC_MARGIN, 2, 8);
}

/* ================================================================== */
/* Trang font                                                          */
/* ================================================================== */
static int s_font_page;
static int s_font_selected;

static int font_row_count(void) {
    return 1 + ttf_font_count();  // hàng 0 = Mặc định máy
}

static bool font_row_is_current(int row) {
    if (row == 0) {
        return !ttf_font_active();
    }
    const char *active = ttf_font_active_name();
    const char *name = ttf_font_name(row - 1);
    return active && name && strcmp(active, name) == 0;
}

void readcfg_font_enter(void) {
    s_font_page = 0;
    /* Mở trang ở trang danh sách chứa lựa chọn đang dùng. */
    for (int i = 0; i < font_row_count(); i++) {
        if (font_row_is_current(i)) {
            s_font_page = i / RC_ROWS_PER_PAGE;
            break;
        }
    }
    ESP_LOGI(TAG, "trang font: %d font TTF hop le, dang dung %s",
             ttf_font_count(), reader_active_font_label());
}

void readcfg_render_font(fb_t *fb) {
    draw_header(fb, "Font chữ");
    char cur[96], cfit[96];
    snprintf(cur, sizeof(cur), "Đang dùng: %s", reader_active_font_label());
    text_truncate(&vi_regular_14, cur, cfit, sizeof(cfit),
                  FB_W - 2 * RC_MARGIN);
    text_draw_top(fb, &vi_regular_14, RC_MARGIN, 84, cfit, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    int total = font_row_count();
    int pages = (total + RC_ROWS_PER_PAGE - 1) / RC_ROWS_PER_PAGE;
    if (pages < 1) {
        pages = 1;
    }
    if (s_font_page >= pages) {
        s_font_page = pages - 1;
    }
    int base = s_font_page * RC_ROWS_PER_PAGE;
    for (int r = 0; r < RC_ROWS_PER_PAGE; r++) {
        int idx = base + r;
        if (idx >= total) {
            break;
        }
        int y = RC_ROW_TOP + r * RC_ROW_H;
        bool current = font_row_is_current(idx);
        if (current) {
            fb_fill_rect(fb, RC_MARGIN, y + 4, FB_W - 2 * RC_MARGIN,
                         RC_ROW_H - 8, 2);
            const char *label =
                idx == 0 ? "Mặc định máy (DejaVu)" : ttf_font_name(idx - 1);
            char buf[96];
            text_truncate(&vi_bold_17, label, buf, sizeof(buf),
                          FB_W - 2 * RC_MARGIN - 140);
            text_draw_top(fb, &vi_bold_17, RC_MARGIN + 18, y + 26, buf,
                          FB_GRAY_WHITE, 2, 0);
            text_draw_right(fb, &vi_regular_14, FB_W - RC_MARGIN - 18,
                            y + 30, "đang dùng", FB_GRAY_WHITE, 2, 0);
        } else {
            fb_draw_rect(fb, RC_MARGIN, y + 4, FB_W - 2 * RC_MARGIN,
                         RC_ROW_H - 8, 2, 10);
            const char *label =
                idx == 0 ? "Mặc định máy (DejaVu)" : ttf_font_name(idx - 1);
            char buf[96];
            text_truncate(&vi_bold_17, label, buf, sizeof(buf),
                          FB_W - 2 * RC_MARGIN - 36);
            text_draw_top(fb, &vi_bold_17, RC_MARGIN + 18, y + 26, buf,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        }
    }
    if (ttf_font_count() == 0) {
        text_draw_wrapped(fb, &vi_regular_14, RC_MARGIN, RC_ROW_TOP + RC_ROW_H,
                          FB_W - 2 * RC_MARGIN, vi_regular_14.advance_y, 3,
                          "Chưa có font nào trong thư mục Fonts trên thẻ.",
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    }
    char foot[96], ffit[96];
    snprintf(foot, sizeof(foot), "Trang %d/%d — chạm cạnh để lật danh sách",
             s_font_page + 1, pages);
    text_truncate(&vi_regular_14, foot, ffit, sizeof(ffit),
                  FB_W - 2 * RC_MARGIN);
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 58, ffit, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

readcfg_font_action_t readcfg_font_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return RC_FONT_BACK;
    }
    int total = font_row_count();
    int pages = (total + RC_ROWS_PER_PAGE - 1) / RC_ROWS_PER_PAGE;
    if (pages < 1) {
        pages = 1;
    }
    if (y >= RC_ROW_TOP && y < RC_ROW_BOTTOM) {
        /* Dải cạnh lật trang danh sách (như thư viện). */
        if (x < RC_EDGE_W) {
            if (s_font_page > 0) {
                s_font_page--;
                return RC_FONT_PAGE_CHANGED;
            }
            return RC_FONT_NONE;
        }
        if (x >= FB_W - RC_EDGE_W) {
            if (s_font_page + 1 < pages) {
                s_font_page++;
                return RC_FONT_PAGE_CHANGED;
            }
            return RC_FONT_NONE;
        }
        int row = (y - RC_ROW_TOP) / RC_ROW_H;
        int idx = s_font_page * RC_ROWS_PER_PAGE + row;
        if (idx < total) {
            s_font_selected = idx - 1;  // -1 = mac dinh may
            ESP_LOGI(TAG, "trang font: chon %s",
                     idx == 0 ? "Mac dinh may" : ttf_font_name(idx - 1));
            return RC_FONT_SELECT;
        }
    }
    return RC_FONT_NONE;
}

int readcfg_font_selected(void) {
    return s_font_selected;
}

/* ================================================================== */
/* Trang vùng chạm                                                     */
/* ================================================================== */
/* Sơ đồ trang đọc: dải cạnh 8% hai bên + ba vùng ở giữa, đúng tỉ lệ
 * hình học thật (reader_zone_id_at). */
#define TM_DIA_X 42
#define TM_DIA_Y 330
#define TM_DIA_W 600
#define TM_DIA_H 560
#define TM_EDGE_W (TM_DIA_W * 8 / 100)              // 48
#define TM_THIRD_W ((TM_DIA_W - 2 * TM_EDGE_W) / 3)  // 168

static ui_rect_t tm_zone_rect(reader_zone_id_t zone) {
    ui_rect_t r;
    r.y = TM_DIA_Y;
    r.h = TM_DIA_H;
    switch (zone) {
        case RZ_EDGE_LEFT:
            r.x = TM_DIA_X;
            r.w = TM_EDGE_W;
            break;
        case RZ_LEFT:
            r.x = TM_DIA_X + TM_EDGE_W;
            r.w = TM_THIRD_W;
            break;
        case RZ_CENTER:
            r.x = TM_DIA_X + TM_EDGE_W + TM_THIRD_W;
            r.w = TM_THIRD_W;
            break;
        case RZ_RIGHT:
            r.x = TM_DIA_X + TM_EDGE_W + 2 * TM_THIRD_W;
            r.w = TM_THIRD_W;
            break;
        default:  // RZ_EDGE_RIGHT
            r.x = TM_DIA_X + TM_DIA_W - TM_EDGE_W;
            r.w = TM_EDGE_W;
            break;
    }
    return r;
}

static ui_rect_t tm_preset_rect(int i) {
    ui_rect_t r = {RC_MARGIN + i * (310 + 16), 176, 310, 84};
    return r;
}

static ui_rect_t tm_back_rect(void) {
    return ui_back_rect();
}

/* Nhãn ngắn cho ô sơ đồ (tên đầy đủ nằm ở danh sách chú giải bên dưới). */
static const char *tm_short_label(reader_touch_action_t act) {
    switch (act) {
        case TACT_PREV_PAGE: return "Trang trước";
        case TACT_NEXT_PAGE: return "Trang sau";
        case TACT_PREV_CHAPTER: return "Chương trước";
        case TACT_NEXT_CHAPTER: return "Chương sau";
        case TACT_PANEL: return "Panel";
        case TACT_BOOKMARK: return "Đánh dấu";
        case TACT_FULL_REFRESH: return "Làm mới";
        case TACT_HOME: return "Trang chính";
        case TACT_LIGHT: return "Đèn";
        default: return "—";
    }
}

void readcfg_render_touchmap(fb_t *fb) {
    draw_header(fb, "Vùng chạm");
    text_draw_top(fb, &vi_regular_14, RC_MARGIN, 84,
                  "Chỉ áp dụng trong màn hình đọc sách.", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    int preset = reader_zone_detect_preset();
    /* Hai nút preset. */
    const char *preset_names[2] = {"Mẫu Kindle", "Mẫu Neo Reader"};
    for (int i = 0; i < 2; i++) {
        ui_rect_t r = tm_preset_rect(i);
        bool active = preset == i + 1;
        if (active) {
            fb_fill_rect(fb, r.x, r.y, r.w, r.h, 2);
            text_draw_in_box(fb, r.x, r.y, r.w, r.h, preset_names[i],
                             FB_GRAY_WHITE, 2);
        } else {
            fb_draw_rect(fb, r.x, r.y, r.w, r.h, 3, FB_GRAY_BLACK);
            text_draw_in_box(fb, r.x, r.y, r.w, r.h, preset_names[i],
                             FB_GRAY_BLACK, FB_GRAY_WHITE);
        }
    }
    char status[64];
    snprintf(status, sizeof(status), "Đang áp dụng: %s",
             preset == READER_PRESET_KINDLE    ? "Mẫu Kindle"
             : preset == READER_PRESET_NEO     ? "Mẫu Neo Reader"
                                               : "Tự gán");
    text_draw_top(fb, &vi_bold_17, RC_MARGIN, 272, status, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);

    /* Sơ đồ. */
    for (int z = 0; z < RZ_COUNT; z++) {
        ui_rect_t r = tm_zone_rect((reader_zone_id_t)z);
        bool edge = z == RZ_EDGE_LEFT || z == RZ_EDGE_RIGHT;
        if (edge) {
            fb_fill_rect(fb, r.x, r.y, r.w, r.h, 13);
        }
        fb_draw_rect(fb, r.x, r.y, r.w, r.h, 2, FB_GRAY_BLACK);
        const char *label =
            tm_short_label(reader_zone_get((reader_zone_id_t)z));
        char buf[32];
        text_truncate(&vi_regular_14, label, buf, sizeof(buf), r.w - 6);
        text_draw_centered(fb, &vi_regular_14, r.x + r.w / 2,
                           r.y + r.h / 2 - 17, buf, FB_GRAY_BLACK,
                           edge ? 13 : FB_GRAY_WHITE, 0);
    }
    int ly = text_draw_wrapped(
        fb, &vi_regular_14, RC_MARGIN, TM_DIA_Y + TM_DIA_H + 12,
        FB_W - 2 * RC_MARGIN, 32, 2,
        "Chạm vào một vùng trên sơ đồ để đổi hành động của vùng đó.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);

    /* Chú giải đầy đủ dưới sơ đồ. */
    ly += 10;
    for (int z = 0; z < RZ_COUNT; z++) {
        char line[96], lfit[96];
        snprintf(line, sizeof(line), "%s: %s", reader_zone_name((reader_zone_id_t)z),
                 reader_touch_action_name(reader_zone_get((reader_zone_id_t)z)));
        text_truncate(&vi_regular_14, line, lfit, sizeof(lfit),
                      FB_W - 2 * RC_MARGIN);
        text_draw_top(fb, &vi_regular_14, RC_MARGIN, ly, lfit,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        ly += 34;
    }
}

/* ================================================================== */
/* Trang Trình bày (READER-TYPO): lề / giãn dòng / giãn chữ            */
/* ================================================================== */
/* Hàng: 5 thông số (thứ tự khớp RL_* của reader.h) + 1 hàng khoảng làm
 * mới toàn phần (Tắt / 5 / 10 / 20 trang) + 1 hàng khôi phục mặc định
 * trình bày. Hình học hàng dùng chung RC_ROW_* với trang font. */
#define LAY_ROW_FULL_REFRESH RL_FIELD_COUNT
#define LAY_ROW_RESET        (RL_FIELD_COUNT + 1)
#define LAY_ROW_COUNT        (RL_FIELD_COUNT + 2)

static const uint8_t LAY_FR_STEPS[] = {0, 5, 10, 20};
#define LAY_FR_STEPS_N (sizeof(LAY_FR_STEPS) / sizeof(LAY_FR_STEPS[0]))

static uint8_t lay_next_fr_step(int cur) {
    for (unsigned i = 0; i < LAY_FR_STEPS_N; i++) {
        if ((int)LAY_FR_STEPS[i] > cur) {
            return LAY_FR_STEPS[i];
        }
    }
    return LAY_FR_STEPS[0];
}

static ui_rect_t layout_row_rect(int row) {
    /* Khớp đúng hình vẽ (hàng vẽ tại y+4 như trang font) — hit-test
     * và hình dùng chung một rect, tránh lệch như lỗi thư viện cũ. */
    ui_rect_t r = {RC_MARGIN, RC_ROW_TOP + row * RC_ROW_H + 4,
                   FB_W - 2 * RC_MARGIN, RC_ROW_H - 8};
    return r;
}

void readcfg_render_layout(fb_t *fb) {
    draw_header(fb, "Trình bày");
    text_draw_top(fb, &vi_regular_14, RC_MARGIN, 84,
                  /* Nae 30/11: câu cũ 893 px tràn mép phải. */
                  "Chạm một hàng để đổi nấc, áp dụng ngay.",
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    reader_layout_t cur;
    reader_layout_get(&cur);
    for (int row = 0; row < LAY_ROW_COUNT; row++) {
        ui_rect_t r = layout_row_rect(row);
        fb_draw_rect(fb, r.x, r.y, r.w, r.h, 2, 10);
        if (row == LAY_ROW_FULL_REFRESH) {
            int fr = reader_full_refresh_every();
            char fval[24];
            if (fr <= 0) {
                snprintf(fval, sizeof(fval), "Tắt");
            } else {
                snprintf(fval, sizeof(fval), "%d trang", fr);
            }
            text_draw_top(fb, &vi_bold_17, r.x + 18, r.y + 10,
                          "Làm mới toàn phần", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            text_draw_top(fb, &vi_regular_14, r.x + 18, r.y + 52, fval,
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            continue;
        }
        if (row == LAY_ROW_RESET) {
            text_draw_top(fb, &vi_bold_17, r.x + 18, r.y + 26,
                          "Khôi phục mặc định trình bày",
                          FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            continue;
        }
        reader_layout_field_t f = (reader_layout_field_t)row;
        char val[24], nfit[64], vfit[24];
        reader_layout_field_value_str(f, &cur, val, sizeof(val));
        text_truncate(&vi_bold_17, reader_layout_field_name(f), nfit,
                      sizeof(nfit), r.w - 36);
        text_draw_top(fb, &vi_bold_17, r.x + 18, r.y + 10, nfit,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        text_truncate(&vi_regular_14, val, vfit, sizeof(vfit), r.w - 36);
        text_draw_top(fb, &vi_regular_14, r.x + 18, r.y + 52, vfit,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 58,
                       /* câu cũ rộng hơn màn, tràn hai bên */
                       "Lề trên/dưới cộng thêm vào lề sẵn có",
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

readcfg_layout_action_t readcfg_layout_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return RC_LAYOUT_BACK;
    }
    for (int row = 0; row < LAY_ROW_COUNT; row++) {
        if (!ui_rect_contains(layout_row_rect(row), x, y)) {
            continue;
        }
        if (row == LAY_ROW_FULL_REFRESH) {
            uint8_t next = lay_next_fr_step(reader_full_refresh_every());
            reader_set_full_refresh_every((int)next);
            ESP_LOGI(TAG, "trinh bay: lam moi toan phan -> %u",
                     (unsigned)next);
            return RC_LAYOUT_FR_CHANGED;
        }
        reader_layout_t nl;
        reader_layout_get(&nl);
        if (row == LAY_ROW_RESET) {
            reader_layout_defaults(&nl);
            reader_apply_layout(&nl);
            ESP_LOGI(TAG, "trinh bay: khoi phuc mac dinh");
            return RC_LAYOUT_CHANGED;
        }
        reader_layout_field_t f = (reader_layout_field_t)row;
        reader_layout_cycle(&nl, f, +1);
        reader_apply_layout(&nl);
        char val[24];
        reader_layout_field_value_str(f, &nl, val, sizeof(val));
        ESP_LOGI(TAG, "trinh bay: %s -> %s",
                 reader_layout_field_name(f), val);
        return RC_LAYOUT_CHANGED;
    }
    return RC_LAYOUT_NONE;
}

readcfg_tm_action_t readcfg_touchmap_handle_tap(int x, int y) {
    if (ui_rect_contains(tm_back_rect(), x, y)) {
        return RC_TM_BACK;
    }
    for (int i = 0; i < 2; i++) {
        if (ui_rect_contains(tm_preset_rect(i), x, y)) {
            reader_zone_apply_preset(i + 1);
            return RC_TM_CHANGED;
        }
    }
    for (int z = 0; z < RZ_COUNT; z++) {
        if (ui_rect_contains(tm_zone_rect((reader_zone_id_t)z), x, y)) {
            reader_touch_action_t cur =
                reader_zone_get((reader_zone_id_t)z);
            reader_touch_action_t next =
                (reader_touch_action_t)((cur + 1) % TACT_COUNT);
            reader_zone_set((reader_zone_id_t)z, next);
            ESP_LOGI(TAG, "so do vung: %s quay vong %s -> %s",
                     reader_zone_name((reader_zone_id_t)z),
                     reader_touch_action_name(cur),
                     reader_touch_action_name(next));
            return RC_TM_CHANGED;
        }
    }
    return RC_TM_NONE;
}
