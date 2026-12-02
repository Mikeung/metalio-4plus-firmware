// host_test_font.c — Làn FONT (đợt 30/11): truy vết lỗi '?' thay chữ
// tiếng Việt trong sách (ảnh máy thật 30/11, sách Nhạ Kim Chi, font
// Bookerly: "Trung D?ng Hầu", "mưu s?", "làm v? khí") qua ĐÚNG code
// thật của firmware, theo từng tầng của pipeline:
//   Tầng 1 — extractor EPUB (xhtml_extract_text): byte UTF-8 của
//            ũ/ĩ/ư/ơ có sống nguyên qua trích xuất không?
//   Tầng 2 — giải mã (text_utf8_next): có ra đúng codepoint
//            U+0169/U+0129/U+01B0/U+01A1 không?
//   Tầng 3 — ánh xạ glyph (ttf_font build_level -> text_get_glyph)
//            trên font Bookerly THẬT từ thẻ: glyph có tồn tại trong
//            EpdFont đã dựng không, hay rơi về fallback '?'?
//   Tầng 4 — render lên fb: "sĩ" phải KHÁC "s?" từng pixel (khi lỗi,
//            hai bản giống hệt nhau vì ĩ bị vẽ bằng glyph '?').
// Thêm hai kiểm phụ:
//   - Liệt kê 9 font thật: Bookerly Display/Light phải bị loại ĐÚNG
//     (bản cắt của Amazon thiếu glyph tiếng Việt — probe ế/ộ/ữ).
//   - Font nội tại vi_* (UI): cùng kiểm U+0128/0129/0168/0169.
#include <stdio.h>
#include <string.h>

#include "fb.h"
#include "fonts.h"
#include "text.h"
#include "ttf_font.h"
#include "xhtml_text.h"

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

/* ---- sink nho cho xhtml_extract_text ---- */
typedef struct {
    char buf[8192];
    size_t len;
} mem_sink_t;

static bool mem_append(void *ctx, const char *data, size_t n) {
    mem_sink_t *m = ctx;
    if (m->len + n >= sizeof(m->buf)) {
        return false;
    }
    memcpy(m->buf + m->len, data, n);
    m->len += n;
    m->buf[m->len] = '\0';
    return true;
}

static int mem_last(void *ctx) {
    mem_sink_t *m = ctx;
    return m->len ? (uint8_t)m->buf[m->len - 1] : -1;
}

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

static int contains_bytes(const char *hay, size_t hlen, const uint8_t *ndl,
                          size_t nlen) {
    if (nlen > hlen) {
        return 0;
    }
    for (size_t i = 0; i + nlen <= hlen; i++) {
        if (memcmp(hay + i, ndl, nlen) == 0) {
            return 1;
        }
    }
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("dung: %s <thu muc Fonts chua 9 font that>\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];

    /* ================= Tầng 1 + 2: extractor & giải mã ============= */
    static const char XHTML[] =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<html><head><title>x</title></head><body>"
        "<p>Nhà họ Thời ở Trung Dũng Hầu Phủ ba ngày nữa sẽ bị tịch "
        "biên, chém đầu.</p>"
        "<p>Một nữ mưu sĩ lấy trí làm vũ khí, đương nhiên cứu người.</p>"
        "</body></html>";
    mem_sink_t ms = {{0}, 0};
    xhtml_sink_t sink = {&ms, mem_append, mem_last};
    bool ok = xhtml_extract_text(XHTML, strlen(XHTML), &sink);
    CHECK(ok, "tang 1: xhtml_extract_text chay xong");

    /* ũ = C5 A9, ĩ = C4 A9, ư = C6 B0, ơ = C6 A1 */
    static const uint8_t SEQ_U_TILDE[] = {0xC5, 0xA9};
    static const uint8_t SEQ_I_TILDE[] = {0xC4, 0xA9};
    static const uint8_t SEQ_U_HORN[] = {0xC6, 0xB0};
    static const uint8_t SEQ_O_HORN[] = {0xC6, 0xA1};
    CHECK(contains_bytes(ms.buf, ms.len, SEQ_U_TILDE, 2),
          "tang 1: byte UTF-8 cua ũ (C5 A9) nguyen ven sau trich");
    CHECK(contains_bytes(ms.buf, ms.len, SEQ_I_TILDE, 2),
          "tang 1: byte UTF-8 cua ĩ (C4 A9) nguyen ven sau trich");
    CHECK(contains_bytes(ms.buf, ms.len, SEQ_U_HORN, 2),
          "tang 1: byte UTF-8 cua ư (C6 B0) nguyen ven sau trich");
    CHECK(contains_bytes(ms.buf, ms.len, SEQ_O_HORN, 2),
          "tang 1: byte UTF-8 cua ơ (C6 A1) nguyen ven sau trich");

    int seen_u_tilde = 0, seen_i_tilde = 0, seen_u_horn = 0,
        seen_o_horn = 0;
    const char *p = ms.buf;
    uint32_t cp;
    while ((cp = text_utf8_next(&p)) != 0) {
        if (cp == 0x169) seen_u_tilde = 1;
        if (cp == 0x129) seen_i_tilde = 1;
        if (cp == 0x1B0) seen_u_horn = 1;
        if (cp == 0x1A1) seen_o_horn = 1;
    }
    CHECK(seen_u_tilde && seen_i_tilde && seen_u_horn && seen_o_horn,
          "tang 2: giai ma ra dung U+0169/U+0129/U+01B0/U+01A1");

    /* ================= Liệt kê 9 font thật ========================= */
    int names = ttf_font_scan(dir);
    CHECK(names == 9, "scan: liet ke du 9 ten file font that");
    int valid = ttf_font_count();
    CHECK(valid == 7,
          "count == 7 (Bookerly Display + Light bi loai dung vi thieu "
          "glyph tieng Viet)");
    int has_bookerly = 0, has_display = 0, has_light = 0;
    for (int i = 0; i < valid; i++) {
        const char *nm = ttf_font_name(i);
        if (!nm) {
            continue;
        }
        if (strcmp(nm, "Bookerly.ttf") == 0) has_bookerly = 1;
        if (strstr(nm, "Display")) has_display = 1;
        if (strstr(nm, "Light")) has_light = 1;
    }
    CHECK(has_bookerly && !has_display && !has_light,
          "Bookerly.ttf hop le; Display/Light khong nam trong danh sach");

    /* ================= Tầng 3: glyph trong EpdFont ================= */
    esp_err_t err = ttf_font_select(dir, "Bookerly.ttf");
    CHECK(err == 0 && ttf_font_active(), "select Bookerly.ttf ok");

    /* Nhóm lỗi (ảnh máy thật): Ĩ ĩ Ũ ũ */
    static const uint32_t BROKEN[] = {0x0128, 0x0129, 0x0168, 0x0169};
    /* Nhóm đối chứng (vẫn đúng trước sửa — không được hồi quy):
     * Ơ ơ Ư ư ấ ề ứ ữ ự */
    static const uint32_t CONTROL[] = {0x01A0, 0x01A1, 0x01AF, 0x01B0,
                                       0x1EA5, 0x1EC1, 0x1EE9, 0x1EEF,
                                       0x1EF1};
    for (int lv = 0; lv < TTF_FONT_LEVELS; lv++) {
        const EpdFont *f = ttf_font_for_level(lv);
        CHECK(f != NULL, "nac co co EpdFont (Bookerly)");
        if (!f) {
            continue;
        }
        const EpdGlyph *gq = text_get_glyph(f, '?');
        char msg[128];
        for (size_t i = 0; i < sizeof(BROKEN) / sizeof(BROKEN[0]); i++) {
            const EpdGlyph *g = text_get_glyph(f, BROKEN[i]);
            snprintf(msg, sizeof(msg),
                     "nac %d: glyph U+%04lX (nhom loi) ton tai, khac "
                     "glyph '?', co net",
                     lv, (unsigned long)BROKEN[i]);
            CHECK(g && g != gq && glyph_ink(f, g) > 0, msg);
        }
        for (size_t i = 0; i < sizeof(CONTROL) / sizeof(CONTROL[0]); i++) {
            const EpdGlyph *g = text_get_glyph(f, CONTROL[i]);
            snprintf(msg, sizeof(msg),
                     "nac %d: glyph U+%04lX (doi chung) ton tai, co net",
                     lv, (unsigned long)CONTROL[i]);
            CHECK(g && glyph_ink(f, g) > 0, msg);
        }
    }

    /* ================= Tầng 4: render phân biệt ===================== */
    static uint8_t fb_buf[FB_W * FB_H / 2];
    static uint8_t fb_buf2[FB_W * FB_H / 2];
    fb_t fb;
    const EpdFont *f1 = ttf_font_for_level(1);
    fb_init(&fb, fb_buf);
    fb_clear(&fb, FB_GRAY_WHITE);
    text_draw(&fb, f1, 10, 120, "Trung Dũng Hầu — mưu sĩ, vũ khí",
              FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    fb_init(&fb, fb_buf2);
    fb_clear(&fb, FB_GRAY_WHITE);
    text_draw(&fb, f1, 10, 120, "Trung D?ng Hầu — mưu s?, v? khí",
              FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    CHECK(memcmp(fb_buf, fb_buf2, sizeof(fb_buf)) != 0,
          "tang 4: render cau dung (ũ/ĩ that) KHAC render cau '?' "
          "tung pixel");

    /* ================= Font nội tại (UI) =========================== */
    static const EpdFont *const BUILTIN[] = {&vi_bold_21, &vi_bold_17,
                                             &vi_regular_14};
    for (size_t b = 0; b < sizeof(BUILTIN) / sizeof(BUILTIN[0]); b++) {
        char msg[128];
        for (size_t i = 0; i < sizeof(BROKEN) / sizeof(BROKEN[0]); i++) {
            const EpdGlyph *g = text_get_glyph(BUILTIN[b], BROKEN[i]);
            snprintf(msg, sizeof(msg),
                     "font noi tai %u: glyph U+%04lX ton tai", (unsigned)b,
                     (unsigned long)BROKEN[i]);
            CHECK(g && glyph_ink(BUILTIN[b], g) > 0, msg);
        }
    }

    printf(s_failures ? "KET QUA: %d FAIL\n" : "KET QUA: TAT CA PASS\n",
           s_failures);
    return s_failures ? 1 : 0;
}
