// host_test_ttf.c — Kiểm chứng trên host cho module ttf_font (GĐ3-B2):
// quét thư mục Fonts giả lập (1 font DejaVu thật + 1 file hỏng + 1 file
// rỗng + 1 file .txt phải bị bỏ qua), chọn font, kiểm glyph tiếng
// Việt ở cả 3 nấc cỡ qua ĐÚNG giao diện text.c (text_get_glyph /
// text_width / text_draw lên fb thật).
#include <stdio.h>
#include <string.h>

#include "fb.h"
#include "text.h"
#include "ttf_font.h"

static int s_failures;

#define CHECK(cond, msg)                                  \
    do {                                                  \
        if (cond) {                                       \
            printf("PASS: %s\n", msg);                    \
        } else {                                          \
            printf("FAIL: %s\n", msg);                    \
            s_failures++;                                 \
        }                                                 \
    } while (0)

static long glyph_ink(const EpdFont *font, const EpdGlyph *g) {
    if (!g || g->width == 0 || g->height == 0) {
        return 0;
    }
    int byte_width = g->width / 2 + g->width % 2;
    long sum = 0;
    for (int gy = 0; gy < g->height; gy++) {
        for (int bx = 0; bx < byte_width; bx++) {
            uint8_t b = font->bitmap[g->data_offset + gy * byte_width + bx];
            sum += (b & 0x0F) + (b >> 4);
        }
    }
    return sum;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("dung: %s <thu muc Fonts>\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];

    /* GĐ4: scan chỉ liệt kê TÊN (3 file .ttf trong thu muc gia lap:
     * DejaVuSans + Hong + Rong; BoQua.txt bi loai), kiem chung hop
     * le la LUOI — count() moi phan anh so font hop le that. */
    int names = ttf_font_scan(dir);
    CHECK(names == 3, "scan: liet ke 3 ten file .ttf (chua kiem chung)");
    CHECK(ttf_font_count() == 1, "count == 1 (Hong/Rong/txt bi loai)");
    const char *name = ttf_font_first_valid();
    CHECK(name && strcmp(name, "DejaVuSans.ttf") == 0,
          "font hop le dau tien = DejaVuSans.ttf");

    esp_err_t err = ttf_font_select(dir, name);
    CHECK(err == 0 && ttf_font_active(), "select DejaVuSans ok + active");

    static const uint32_t PROBES[] = {0x0103, 0x1EBF, 0x1ED9, 0x1EEF,
                                      0x0110, 0x01A0, 0x01AF, 'A', '?'};
    int prev_advance_y = 0;
    for (int lv = 0; lv < TTF_FONT_LEVELS; lv++) {
        const EpdFont *f = ttf_font_for_level(lv);
        CHECK(f != NULL, "nac co co EpdFont");
        if (!f) {
            continue;
        }
        char msg[96];
        snprintf(msg, sizeof(msg), "nac %d: advance_y %d trong [20, 90]",
                 lv, f->advance_y);
        CHECK(f->advance_y >= 20 && f->advance_y <= 90, msg);
        CHECK(f->advance_y > prev_advance_y,
              "advance_y tang dan theo nac");
        prev_advance_y = f->advance_y;
        for (size_t i = 0; i < sizeof(PROBES) / sizeof(PROBES[0]); i++) {
            const EpdGlyph *g = text_get_glyph(f, PROBES[i]);
            snprintf(msg, sizeof(msg), "nac %d: glyph U+%04lX co net that",
                     lv, (unsigned long)PROBES[i]);
            CHECK(g && glyph_ink(f, g) > 0, msg);
        }
        int w = text_width(f, "Tiếng Việt đọc sách");
        snprintf(msg, sizeof(msg), "nac %d: text_width cau tieng Viet = %d > 100",
                 lv, w);
        CHECK(w > 100, msg);
    }

    /* Vẽ thật 1 dòng lên fb bằng font TTF nấc Vừa, đếm pixel tối. */
    static uint8_t fb_buf[FB_W * FB_H / 2];
    fb_t fb;
    fb_init(&fb, fb_buf);
    fb_clear(&fb, FB_GRAY_WHITE);
    text_draw(&fb, ttf_font_for_level(1), 10, 120,
              "Tiếng Việt: ă ế ộ ữ Đ Ơ Ư", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    long dark = 0;
    for (size_t i = 0; i < sizeof(fb_buf); i++) {
        if ((fb_buf[i] & 0x0F) < 8) dark++;
        if ((fb_buf[i] >> 4) < 8) dark++;
    }
    printf("render: %ld pixel toi\n", dark);
    CHECK(dark > 500, "render dong tieng Viet co net chu that (>500 px)");

    /* Chọn font hỏng -> lỗi, giữ nguyên font đang dùng. */
    err = ttf_font_select(dir, "Hong.ttf");
    CHECK(err != 0 && ttf_font_active() &&
              strcmp(ttf_font_active_name(), "DejaVuSans.ttf") == 0,
          "select font hong -> loi va giu nguyen lua chon cu");

    /* Bỏ chọn -> về nội tại. */
    err = ttf_font_select(dir, NULL);
    CHECK(err == 0 && !ttf_font_active() && ttf_font_for_level(0) == NULL,
          "bo chon -> khong con font TTF active");

    printf(s_failures ? "KET QUA: %d FAIL\n" : "KET QUA: TAT CA PASS\n",
           s_failures);
    return s_failures ? 1 : 0;
}
