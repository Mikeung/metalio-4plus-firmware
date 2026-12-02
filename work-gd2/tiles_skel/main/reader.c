// reader.c — xem reader.h.
#include "reader.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "fonts.h"
#include "library.h"
#include "text.h"
#include "ttf_font.h"

static const char *TAG = "reader";

/* Bố cục trang đọc (hệ UI portrait 684x1216). Lề ngang mặc định
 * 40 px hai bên (bề rộng chữ 604) — nay là một NẤC của bảng lề
 * READER-TYPO (xem lay_* bên dưới), không còn là hằng số cứng. */
#define R_MARGIN_X 40
/* Trang doc kieu Kindle (01/12, Mike: "lam nhu Kindle"): khong dau
 * trang ten sach + vach ke nua — trang chi co chu; chan trang nho
 * "Trang x / y" trai, "%" phai. Ten sach/chuong nam o thanh cong cu
 * (panel) khi cham giua man. */
#define R_TEXT_TOP 52
#define R_TEXT_BOTTOM (FB_H - 70)  // 1146
#define R_FOOTER_TOP (FB_H - 52)

/* Font noi tai chi co 3 co (khong co TTF tren the): cỡ 1..14 quy ve co
 * gan nhat. Cỡ 3/5/7 = Nho/Vua/Lon cu. */
static const EpdFont *builtin_font_for(int size_idx) {
    if (size_idx <= 3) return &vi_regular_14; /* advance_y 34 */
    if (size_idx <= 5) return &vi_bold_17;    /* advance_y 41 */
    return &vi_bold_21;                       /* advance_y 51 */
}

/* Ma luu <-> chi so co 0-based. Ma cu 0/1/2 = Nho/Vua/Lon -> cỡ 3/5/7. */
static int font_code_to_idx(int code) {
    static const int OLD[3] = {2, 4, 6};
    if (code >= 0 && code < 3) return OLD[code];
    if (code >= READER_FONT_CODE_BASE &&
        code < READER_FONT_CODE_BASE + READER_FONT_SIZES) {
        return code - READER_FONT_CODE_BASE;
    }
    return 4; /* ma la -> cỡ 5 */
}
static int font_idx_to_code(int idx) {
    return READER_FONT_CODE_BASE + idx;
}
static const char *font_label(int idx) {
    static char buf[24];
    snprintf(buf, sizeof(buf), "cỡ %d", idx + 1);
    return buf;
}

#define R_MAX_LINES_PER_PAGE 40 /* (1128-100)/34 = 30 o font nho nhat */

/* ------------------------------------------------------------------ */
/* Trạng thái                                                          */
/* ------------------------------------------------------------------ */
static bool s_open;
static char s_path[LIB_PATH_MAX];
static char s_title[LIB_TITLE_MAX];
static char *s_text;       /* toàn bộ file trong PSRAM, NUL-terminate */
static size_t s_len;       /* độ dài file (byte) */
static size_t s_text_off;  /* offset bắt đầu nội dung (bỏ BOM) */
static uint32_t *s_offsets; /* offset đầu từng trang (PSRAM) */
static int s_total;
static int s_page; /* 0-based */
static int s_font_idx;
static int s_turns_since_full;
static bool s_last_full;
/* Khoảng full refresh tự động (GĐ4): khởi tạo bằng macro mặc định,
 * Cài đặt ghi đè qua reader_set_full_refresh_every(); 0 = tắt. */
static int s_full_refresh_every = READER_FULL_REFRESH_EVERY;
static bool s_has_toc;    /* sach dang mo co muc luc (EPUB) */
static bool s_has_cover;  /* sach dang mo co anh bia (EPUB) */
static bool s_underline;  /* gach chan tung dong (6.8, mac dinh TAT) */
static bool s_tts_playing;
static bool s_tts_highlight = true; /* to sang cau TTS (mac dinh bat) */
static uint32_t s_tts_hl_start;
static uint32_t s_tts_hl_end;
static int s_drawn_hl_page = -1;
static uint32_t s_drawn_hl_start;
static uint32_t s_drawn_hl_end;
static uint16_t s_tts_speed_x100 = 100;
static uint32_t *s_ch_offs;  /* offset dau cac dong tieu de chuong TXT */
static int s_ch_count = -1;  /* -1 = chua quet */
static reader_book_pos_t s_book_pos; /* thong tin chuong EPUB (0 = TXT) */

/* Nguon font: TTF tu the (ttf_font) neu dang chon, else font noi tai.
 * Ca hai deu la EpdFont — phan trang/ve khong phan biet. */
static const EpdFont *cur_font(void) {
    const EpdFont *f = ttf_font_for_level(s_font_idx);
    return f ? f : builtin_font_for(s_font_idx);
}

/* ------------------------------------------------------------------ */
/* Trình bày trang đọc (READER-TYPO): lề / giãn dòng / giãn chữ        */
/* ------------------------------------------------------------------ */
static const uint8_t MARGIN_X_STEPS[READER_MARGIN_X_STEPS_N] = {
    16, 24, 32, 40, 48, 64, 80,
};
#define MARGIN_X_DEFAULT_IDX 3  // 40 px = R_MARGIN_X cũ
static const uint8_t MARGIN_V_STEPS[READER_MARGIN_V_STEPS_N] = {
    0, 16, 32, 48, 64,
};

static reader_layout_t s_layout = {
    MARGIN_X_DEFAULT_IDX, 0, 0, READER_LINE_SPACING_MIN, 0,
};

void reader_layout_defaults(reader_layout_t *out) {
    if (!out) {
        return;
    }
    out->margin_x_idx = MARGIN_X_DEFAULT_IDX;
    out->margin_top_idx = 0;
    out->margin_bot_idx = 0;
    out->line_spacing = READER_LINE_SPACING_MIN;
    out->tracking = 0;
}

void reader_layout_get(reader_layout_t *out) {
    if (out) {
        *out = s_layout;
    }
}

static void layout_clamp(reader_layout_t *l) {
    if (l->margin_x_idx >= READER_MARGIN_X_STEPS_N) {
        l->margin_x_idx = MARGIN_X_DEFAULT_IDX;
    }
    if (l->margin_top_idx >= READER_MARGIN_V_STEPS_N) {
        l->margin_top_idx = 0;
    }
    if (l->margin_bot_idx >= READER_MARGIN_V_STEPS_N) {
        l->margin_bot_idx = 0;
    }
    if (l->line_spacing < READER_LINE_SPACING_MIN ||
        l->line_spacing > READER_LINE_SPACING_MAX) {
        l->line_spacing = READER_LINE_SPACING_MIN;
    }
    if (l->tracking > READER_TRACKING_MAX) {
        l->tracking = 0;
    }
}

/* Hình học hiệu dụng — MỌI điểm phân trang + vẽ đều qua các hàm này. */
static int lay_margin_x(void) {
    return MARGIN_X_STEPS[s_layout.margin_x_idx];
}
static int lay_text_w(void) {
    return FB_W - 2 * lay_margin_x();
}
static int lay_text_top(void) {
    return R_TEXT_TOP + MARGIN_V_STEPS[s_layout.margin_top_idx];
}
static int lay_text_bottom(void) {
    return R_TEXT_BOTTOM - MARGIN_V_STEPS[s_layout.margin_bot_idx];
}
/* Chiều cao một dòng: advance_y * hệ số giãn (làm tròn lên để không
 * bao giờ thấp hơn advance_y ở ×1,0). */
/* Thut dau dong dau doan (kieu Kindle, thay cho dong trang giua doan):
 * ~1 em theo font dang dung. parse_line tru bo rong nay o dong dau doan
 * nen phan trang va ve luon khop. */
static int lay_indent(void) {
    return (int)cur_font()->advance_y;
}
static int lay_line_height(void) {
    int adv = (int)cur_font()->advance_y;
    return (adv * s_layout.line_spacing + 9) / 10;
}

int reader_layout_field_steps(reader_layout_field_t field) {
    switch (field) {
        case RL_MARGIN_X: return READER_MARGIN_X_STEPS_N;
        case RL_MARGIN_TOP:
        case RL_MARGIN_BOT: return READER_MARGIN_V_STEPS_N;
        case RL_LINE_SPACING:
            return READER_LINE_SPACING_MAX - READER_LINE_SPACING_MIN + 1;
        case RL_TRACKING: return READER_TRACKING_MAX + 1;
        default: return 0;
    }
}

const char *reader_layout_field_name(reader_layout_field_t field) {
    switch (field) {
        case RL_MARGIN_X: return "Lề hai bên";
        case RL_MARGIN_TOP: return "Lề trên";
        case RL_MARGIN_BOT: return "Lề dưới";
        case RL_LINE_SPACING: return "Giãn dòng";
        case RL_TRACKING: return "Giãn chữ";
        default: return "?";
    }
}

void reader_layout_field_value_str(reader_layout_field_t field,
                                   const reader_layout_t *layout,
                                   char *out, size_t n) {
    reader_layout_t l = *layout;
    layout_clamp(&l);
    switch (field) {
        case RL_MARGIN_X:
            snprintf(out, n, "%d px", MARGIN_X_STEPS[l.margin_x_idx]);
            break;
        case RL_MARGIN_TOP:
            snprintf(out, n, "+%d px", MARGIN_V_STEPS[l.margin_top_idx]);
            break;
        case RL_MARGIN_BOT:
            snprintf(out, n, "+%d px", MARGIN_V_STEPS[l.margin_bot_idx]);
            break;
        case RL_LINE_SPACING:
            // Dấu phẩy thập phân kiểu Việt: 12 -> "1,2"
            snprintf(out, n, "%d,%d", l.line_spacing / 10,
                     l.line_spacing % 10);
            break;
        case RL_TRACKING:
            snprintf(out, n, "%d px", (int)l.tracking);
            break;
        default:
            snprintf(out, n, "?");
            break;
    }
}

void reader_layout_cycle(reader_layout_t *layout,
                         reader_layout_field_t field, int dir) {
    if (!layout || dir == 0) {
        return;
    }
    int step = dir > 0 ? 1 : -1;
    switch (field) {
        case RL_MARGIN_X:
            layout->margin_x_idx =
                (uint8_t)((layout->margin_x_idx + step +
                           READER_MARGIN_X_STEPS_N) %
                          READER_MARGIN_X_STEPS_N);
            break;
        case RL_MARGIN_TOP:
            layout->margin_top_idx =
                (uint8_t)((layout->margin_top_idx + step +
                           READER_MARGIN_V_STEPS_N) %
                          READER_MARGIN_V_STEPS_N);
            break;
        case RL_MARGIN_BOT:
            layout->margin_bot_idx =
                (uint8_t)((layout->margin_bot_idx + step +
                           READER_MARGIN_V_STEPS_N) %
                          READER_MARGIN_V_STEPS_N);
            break;
        case RL_LINE_SPACING: {
            int v = (int)layout->line_spacing + step;
            if (v > READER_LINE_SPACING_MAX) v = READER_LINE_SPACING_MIN;
            if (v < READER_LINE_SPACING_MIN) v = READER_LINE_SPACING_MAX;
            layout->line_spacing = (uint8_t)v;
            break;
        }
        case RL_TRACKING:
            layout->tracking =
                (uint8_t)((layout->tracking + step +
                           (READER_TRACKING_MAX + 1)) %
                          (READER_TRACKING_MAX + 1));
            break;
        default:
            break;
    }
}

/* Ba nac kieu Kindle (Mike 01/12: "chinh le, khoang cach dong, khoang
 * cach chu nhu Kindle, 3 che do"). Vua = mac dinh cu cua tung truong
 * (le 40 px, gian chu 0) tru gian dong: Kindle mac dinh rong hon x1,0. */
static const uint8_t TYPO_MX[READER_TYPO_STEPS] = {1, 3, 5};  /* 24/40/64 px */
static const uint8_t TYPO_MV[READER_TYPO_STEPS] = {0, 0, 1};  /* +0/+0/+16 */
static const uint8_t TYPO_LS[READER_TYPO_STEPS] = {10, 12, 14};
static const uint8_t TYPO_TR[READER_TYPO_STEPS] = {0, 1, 2};

int reader_typo_preset(reader_typo_kind_t kind) {
    for (int i = 0; i < READER_TYPO_STEPS; i++) {
        bool m = false;
        switch (kind) {
            case RT_MARGIN:
                m = s_layout.margin_x_idx == TYPO_MX[i] &&
                    s_layout.margin_top_idx == TYPO_MV[i] &&
                    s_layout.margin_bot_idx == TYPO_MV[i];
                break;
            case RT_LINE: m = s_layout.line_spacing == TYPO_LS[i]; break;
            case RT_TRACK: m = s_layout.tracking == TYPO_TR[i]; break;
            default: break;
        }
        if (m) {
            return i;
        }
    }
    return -1;
}

static int s_panel_typo_kind = -1, s_panel_typo_idx;

void reader_panel_typo_apply(reader_layout_t *l) {
    int i = s_panel_typo_idx;
    if (!l || i < 0 || i >= READER_TYPO_STEPS) {
        return;
    }
    switch (s_panel_typo_kind) {
        case RT_MARGIN:
            l->margin_x_idx = TYPO_MX[i];
            l->margin_top_idx = TYPO_MV[i];
            l->margin_bot_idx = TYPO_MV[i];
            break;
        case RT_LINE: l->line_spacing = TYPO_LS[i]; break;
        case RT_TRACK: l->tracking = TYPO_TR[i]; break;
        default: break;
    }
}

const char *reader_active_font_label(void) {
    const char *n = ttf_font_active_name();
    return n ? n : "Mặc định máy";
}

static int lines_per_page(void) {
    int n = (lay_text_bottom() - lay_text_top()) / lay_line_height();
    return n < 1 ? 1 : n;
}

/* ------------------------------------------------------------------ */
/* Giải mã UTF-8 có biên + đo bề rộng                                  */
/* ------------------------------------------------------------------ */
static uint32_t utf8_decode(const char *s, size_t remain, int *bytes) {
    const uint8_t *u = (const uint8_t *)s;
    if (remain == 0) {
        *bytes = 0;
        return 0;
    }
    if (u[0] < 0x80) {
        *bytes = 1;
        return u[0];
    }
    int extra;
    uint32_t cp;
    if ((u[0] & 0xE0) == 0xC0) {
        cp = u[0] & 0x1F;
        extra = 1;
    } else if ((u[0] & 0xF0) == 0xE0) {
        cp = u[0] & 0x0F;
        extra = 2;
    } else if ((u[0] & 0xF8) == 0xF0) {
        cp = u[0] & 0x07;
        extra = 3;
    } else {
        *bytes = 1;
        return 0xFFFD;
    }
    if ((size_t)(extra + 1) > remain) {
        *bytes = 1;
        return 0xFFFD;
    }
    for (int i = 1; i <= extra; i++) {
        if ((u[i] & 0xC0) != 0x80) {
            *bytes = 1;
            return 0xFFFD;
        }
        cp = (cp << 6) | (u[i] & 0x3F);
    }
    *bytes = extra + 1;
    return cp;
}

static int cp_width(const EpdFont *font, uint32_t cp) {
    const EpdGlyph *g = text_get_glyph(font, cp);
    if (!g) {
        if (text_is_combining_mark(cp)) {
            return 0;
        }
        g = text_get_glyph(font, '?');
    }
    /* Giãn chữ: cộng tracking vào advance — KHỚP với text_draw_tracked
     * ở khâu vẽ, nếu không ngắt dòng sẽ sai so với hình thật. */
    return g ? g->advance_x + (int)s_layout.tracking : 0;
}

/* Cache do rong glyph trong PSRAM cho moi luot paginate() (tranh quet
 * tuyen tinh bang intervals cho tung ky tu). */
#define PAG_CACHE_SLOTS 512

typedef struct {
    const EpdFont *font;
    int16_t ascii[128];
    struct {
        uint32_t cp;
        int16_t w;
    } non_ascii[PAG_CACHE_SLOTS];
} width_cache_t;

static width_cache_t *width_cache_create(const EpdFont *font) {
    width_cache_t *wc = heap_caps_malloc(sizeof(width_cache_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!wc) {
        return NULL;
    }
    wc->font = font;
    for (int c = 0; c < 128; c++) {
        wc->ascii[c] = (int16_t)cp_width(font, (uint32_t)c);
    }
    for (int i = 0; i < PAG_CACHE_SLOTS; i++) {
        wc->non_ascii[i].cp = 0xFFFFFFFFu;
    }
    return wc;
}

static inline int fast_cp_width(width_cache_t *wc, uint32_t cp) {
    if (cp < 128u) {
        return wc->ascii[cp];
    }
    uint32_t idx = (cp * 2654435761u) & (PAG_CACHE_SLOTS - 1u);
    if (wc->non_ascii[idx].cp == cp) {
        return wc->non_ascii[idx].w;
    }
    int w = cp_width(wc->font, cp);
    wc->non_ascii[idx].cp = cp;
    wc->non_ascii[idx].w = (int16_t)w;
    return w;
}

static bool is_nl_at(size_t p) {
    return p < s_len && (s_text[p] == '\n' || s_text[p] == '\r');
}

static size_t nl_len_at(size_t p) {
    if (p + 1 < s_len && s_text[p] == '\r' && s_text[p + 1] == '\n') {
        return 2; /* CRLF tính là 1 lần xuống dòng */
    }
    return 1;
}

/* ------------------------------------------------------------------ */
/* Phân tích 1 dòng                                                    */
/* ------------------------------------------------------------------ */
typedef struct {
    size_t start;  // byte đầu của phần chữ hiển thị
    size_t end;    // byte cuối (không gồm) — đã cắt khoảng trắng cuối
    bool para_start;
    bool para_end;
} rline_t;

// Tách 1 dòng hiển thị bắt đầu tại `pos` (đầu dòng logic). Trả qua
// *out và *next_pos (điểm bắt đầu của dòng kế). Luôn tiến lên ít nhất
// 1 byte hoặc chạm cuối file — không bao giờ lặp vô hạn.
static void parse_line_wc(size_t pos, bool para_start, rline_t *out,
                          size_t *next_pos, width_cache_t *wc) {
    const EpdFont *font = wc ? wc->font : cur_font();
    out->para_start = para_start;
    out->para_end = false;

    /* Bỏ khoảng trắng đầu dòng. */
    size_t p = pos;
    while (p < s_len && (s_text[p] == ' ' || s_text[p] == '\t')) {
        p++;
    }
    out->start = p;
    if (p >= s_len) {
        out->end = p;
        out->para_end = true;
        *next_pos = p;
        return;
    }
    if (is_nl_at(p)) { /* dòng trống (đoạn cách nhau bằng dòng trắng) */
        out->end = p;
        out->para_end = true;
        *next_pos = p + nl_len_at(p);
        return;
    }

    int x = 0;
    const int limit = lay_text_w() - (para_start ? lay_indent() : 0);
    size_t line_end = p;      /* cuối phần chữ (sau ký tự không-trắng cuối) */
    size_t last_break = (size_t)-1; /* vị trí khoảng trắng sau từ cuối cùng vừa */
    bool prev_space = false;
    while (p < s_len) {
        if (is_nl_at(p)) {
            out->end = line_end;
            out->para_end = true;
            *next_pos = p + nl_len_at(p);
            return;
        }
        int nb;
        uint32_t cp;
        uint8_t b0 = (uint8_t)s_text[p];
        if (b0 < 0x80) {
            cp = b0;
            nb = 1;
        } else {
            cp = utf8_decode(s_text + p, s_len - p, &nb);
        }
        int w = wc ? fast_cp_width(wc, cp) : cp_width(font, cp);
        bool space = (cp == ' ' || cp == '\t');
        if (x + w > limit && p > out->start) {
            /* Tràn bề rộng: ngắt ở khoảng trắng gần nhất, hoặc ngắt
             * cứng giữa từ dài nếu chưa có khoảng trắng nào. */
            if (space) {
                out->end = line_end;
                size_t r = p;
                while (r < s_len &&
                       (s_text[r] == ' ' || s_text[r] == '\t')) {
                    r++;
                }
                *next_pos = r;
            } else if (last_break != (size_t)-1) {
                out->end = last_break;
                size_t r = last_break;
                while (r < s_len &&
                       (s_text[r] == ' ' || s_text[r] == '\t')) {
                    r++;
                }
                *next_pos = r;
            } else {
                out->end = p;
                *next_pos = p;
            }
            out->para_end = false;
            return;
        }
        x += w;
        if (space) {
            if (!prev_space) {
                last_break = p;
            }
        } else {
            line_end = p + (size_t)nb;
        }
        prev_space = space;
        p += (size_t)nb;
    }
    out->end = line_end;
    out->para_end = true;
    *next_pos = p;
}

static void parse_line(size_t pos, bool para_start, rline_t *out,
                       size_t *next_pos) {
    parse_line_wc(pos, para_start, out, next_pos, NULL);
}

/* ------------------------------------------------------------------ */
/* Dựng 1 trang: trả offset bắt đầu trang kế                           */
/* ------------------------------------------------------------------ */
static rline_t s_scratch[R_MAX_LINES_PER_PAGE];

/* Dong bat dau tai `pos` co phai dau doan khong — mot nguon duy nhat cho
 * ca phan trang lan ve (thut dau dong lam bo rong dong phu thuoc co nay,
 * truoc 01/12 ham ve gia dinh dong dau trang luon la dau doan). Lui qua
 * khoang trang: gap xuong dong (hoac dau van ban) = dau doan; gap chu =
 * dong tiep cua doan (ngat mem o khoang trang hoac ngat cung giua tu). */
static bool is_para_start_at(size_t pos) {
    size_t q = pos;
    while (q > s_text_off && (s_text[q - 1] == ' ' || s_text[q - 1] == '\t')) {
        q--;
    }
    return q <= s_text_off || s_text[q - 1] == '\n' || s_text[q - 1] == '\r';
}

static size_t layout_page_wc(size_t start, bool first_para_start,
                             bool *last_para_end_out, width_cache_t *wc) {
    int lpp = lines_per_page();
    if (lpp > R_MAX_LINES_PER_PAGE) {
        lpp = R_MAX_LINES_PER_PAGE;
    }
    int n = 0;
    size_t pos = start;
    bool ps = first_para_start;
    while (n < lpp && pos < s_len) {
        size_t np;
        parse_line_wc(pos, ps, &s_scratch[n], &np, wc);
        ps = s_scratch[n].para_end;
        if (np <= pos) { /* an toàn: không tiến được thì dừng */
            pos = np;
            n++;
            break;
        }
        pos = np;
        n++;
        if (pos >= s_len) {
            break;
        }
    }
    if (last_para_end_out) {
        *last_para_end_out = (n > 0) ? s_scratch[n - 1].para_end : true;
    }
    if (n == 0) {
        return s_len;
    }
    size_t next = pos;
    /* Chống dòng cộc (chỉ khi còn nội dung phía sau):
     * - orphan: dòng cuối trang là dòng ĐẦU của một đoạn mà đoạn còn
     *   tiếp sang trang sau -> đẩy cả dòng đó sang trang sau.
     * - widow: dòng đầu trang sau là dòng CUỐI của đoạn mà đoạn đã có
     *   >= 2 dòng ở trang này -> kéo 1 dòng của trang này sang trang
     *   sau để đoạn giữ ít nhất 2 dòng ở trang sau. */
    if (pos < s_len && n >= 2) {
        if (s_scratch[n - 1].para_start && !s_scratch[n - 1].para_end) {
            next = s_scratch[n - 1].start;
            if (last_para_end_out) {
                *last_para_end_out = s_scratch[n - 2].para_end;
            }
        } else if (!s_scratch[n - 1].para_end && n >= 3) {
            rline_t nl;
            size_t dummy;
            parse_line_wc(pos, false, &nl, &dummy, wc);
            if (nl.para_end) {
                int cnt = 0;
                for (int i = n - 1; i >= 0 && !s_scratch[i].para_start;
                     i--) {
                    cnt++;
                }
                cnt++; /* tính cả dòng para_start của đoạn */
                if (cnt >= 2) {
                    next = s_scratch[n - 1].start;
                    if (last_para_end_out) {
                        *last_para_end_out = s_scratch[n - 2].para_end;
                    }
                }
            }
        }
    }
    return next;
}

/* Quét phân trang toàn bộ buffer với font hiện tại -> s_offsets/s_total. */
static esp_err_t paginate(void) {
    int64_t t0 = esp_timer_get_time();
    size_t est = (s_len > s_text_off) ? ((s_len - s_text_off) / 1024 + 256)
                                      : 1024;
    size_t cap = est > 1024 ? est : 1024;
    size_t cnt = 0;
    uint32_t *offs = heap_caps_malloc(cap * sizeof(uint32_t),
                                      MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!offs && cap > 1024) {
        cap = 1024;
        offs = heap_caps_malloc(cap * sizeof(uint32_t),
                                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!offs) {
        return ESP_ERR_NO_MEM;
    }
    width_cache_t *wc = width_cache_create(cur_font());
    offs[cnt++] = (uint32_t)s_text_off;
    size_t pos = s_text_off;
    while (pos < s_len) {
        size_t next = layout_page_wc(pos, is_para_start_at(pos), NULL, wc);
        if (next <= pos) { /* bảo hiểm chống lặp vô hạn */
            ESP_LOGW(TAG, "phan trang: layout khong tien tai off=%u — "
                          "ep buoc +1",
                     (unsigned)pos);
            next = pos + 1;
        }
        if (next >= s_len) {
            break;
        }
        if (cnt == cap) {
            cap *= 2;
            uint32_t *grown = heap_caps_realloc(
                offs, cap * sizeof(uint32_t),
                MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!grown) {
                heap_caps_free(wc);
                heap_caps_free(offs);
                return ESP_ERR_NO_MEM;
            }
            offs = grown;
        }
        offs[cnt++] = (uint32_t)next;
        pos = next;
        /* Nhuong 1 tick moi 256 trang de task watchdog (5 s) khong no khi
         * phan trang sach/chuong rat dai. */
        if ((cnt & 255) == 0) {
            vTaskDelay(1);
        }
    }
    heap_caps_free(wc);
    heap_caps_free(s_offsets);
    s_offsets = offs;
    s_total = (int)cnt;
    ESP_LOGI(TAG, "phan trang: font %s (advance_y=%d, cao dong=%d, "
                  "%d dong/trang, rong chu=%d, gian chu=%d) -> %d trang "
                  "trong %lld ms",
             font_label(s_font_idx),
             (int)cur_font()->advance_y, lay_line_height(),
             lines_per_page(), lay_text_w(), (int)s_layout.tracking,
             s_total, (long long)((esp_timer_get_time() - t0) / 1000));
    return ESP_OK;
}

static int find_page_for_offset(uint32_t off) {
    if (!s_offsets || s_total <= 0) {
        return 0;
    }
    int lo = 0, hi = s_total - 1, ans = 0;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (s_offsets[mid] <= off) {
            ans = mid;
            lo = mid + 1;
        } else {
            hi = mid - 1;
        }
    }
    return ans;
}

/* ------------------------------------------------------------------ */
/* Mở / đóng sách                                                      */
/* ------------------------------------------------------------------ */
void reader_close(void) {
    heap_caps_free(s_text);
    heap_caps_free(s_offsets);
    heap_caps_free(s_ch_offs);
    s_ch_offs = NULL;
    s_ch_count = -1;
    s_text = NULL;
    s_offsets = NULL;
    s_len = 0;
    s_text_off = 0;
    s_total = 0;
    s_page = 0;
    s_open = false;
    s_tts_playing = false;
    s_tts_hl_start = 0;
    s_tts_hl_end = 0;
    s_drawn_hl_page = -1;
    s_drawn_hl_start = 0;
    s_drawn_hl_end = 0;
    s_has_toc = false;
    s_has_cover = false;
    memset(&s_book_pos, 0, sizeof(s_book_pos));
}

void reader_set_book_features(bool has_toc, bool has_cover) {
    s_has_toc = has_toc;
    s_has_cover = has_cover;
}

bool reader_has_toc(void) {
    return s_has_toc;
}

bool reader_has_cover(void) {
    return s_has_cover;
}

/* Phan duoi chung cua viec mo sach: s_text/s_len da san sang (doc tu
 * file .txt hoac nhan tu buffer EPUB). Chay BOM/NUL-check, phan trang,
 * chon trang khoi dau. Loi -> reader_close() + tra ma. */
static esp_err_t reader_open_tail(const char *path, const char *title,
                                  uint32_t start_offset, int font_idx) {
    /* BOM: UTF-8 -> bỏ qua; UTF-16 -> chưa hỗ trợ (báo rõ, không đoán). */
    s_text_off = 0;
    if (s_len >= 3 && (uint8_t)s_text[0] == 0xEF &&
        (uint8_t)s_text[1] == 0xBB && (uint8_t)s_text[2] == 0xBF) {
        s_text_off = 3;
        ESP_LOGI(TAG, "mo sach: bo qua BOM UTF-8");
    } else if (s_len >= 2 &&
               (((uint8_t)s_text[0] == 0xFF && (uint8_t)s_text[1] == 0xFE) ||
                ((uint8_t)s_text[0] == 0xFE &&
                 (uint8_t)s_text[1] == 0xFF))) {
        ESP_LOGE(TAG, "mo sach: %s la UTF-16 — GD3-A chua ho tro", path);
        reader_close();
        return ESP_ERR_NOT_SUPPORTED;
    }
    /* Byte NUL trong thân file sẽ làm hỏng chuỗi C khi vẽ: thay bằng
     * khoảng trắng (đếm và log để truy vết file nguồn). */
    size_t nul_cnt = 0;
    for (size_t i = s_text_off; i < s_len;) {
        char *hit = memchr(s_text + i, '\0', s_len - i);
        if (!hit) {
            break;
        }
        *hit = ' ';
        nul_cnt++;
        i = (size_t)(hit - s_text) + 1;
    }
    if (nul_cnt > 0) {
        ESP_LOGW(TAG, "mo sach: %s co %u byte NUL — da thay bang khoang "
                      "trang",
                 path, (unsigned)nul_cnt);
    }
    /* Ghep dau tieng Viet NFD -> NFC tai cho truoc khi phan trang/do rong.
     * Voi EPUB, epub.c da ghep tung chuong de giu chuan offset muc luc;
     * duong nhanh trong ham bo qua ngay neu khong con byte 0xCC. */
    text_utf8_compose_nfc_in_place(s_text + s_text_off);
    s_len = s_text_off + strlen(s_text + s_text_off);

    snprintf(s_path, sizeof(s_path), "%s", path);
    if (title && title[0]) {
        snprintf(s_title, sizeof(s_title), "%s", title);
    } else {
        library_title_from_path(path, s_title, sizeof(s_title));
    }
    text_utf8_compose_nfc_in_place(s_title);
    s_font_idx = font_code_to_idx(font_idx);

    esp_err_t err = paginate();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mo sach: phan trang loi %s", esp_err_to_name(err));
        reader_close();
        return err;
    }
    s_page = find_page_for_offset(start_offset);
    s_turns_since_full = 0;
    s_last_full = false;
    s_open = true;
    ESP_LOGI(TAG, "MO SACH: \"%s\" (%s) — %u byte, tong %d trang, vao "
                  "trang %d (offset %lu)",
             s_title, s_path, (unsigned)s_len, s_total, s_page + 1,
             (unsigned long)s_offsets[s_page]);
    return ESP_OK;
}

esp_err_t reader_open(const char *path, const char *title,
                      uint32_t start_offset, int font_idx) {
    reader_close();
    if (!path) {
        return ESP_ERR_INVALID_ARG;
    }
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGE(TAG, "mo sach: khong mo duoc file %s", path);
        return ESP_FAIL;
    }
    fseek(f, 0, SEEK_END);
    long fsize = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsize <= 0) {
        ESP_LOGE(TAG, "mo sach: file %s rong hoac loi kich thuoc (%ld)",
                 path, fsize);
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    if ((size_t)fsize > READER_MAX_FILE_BYTES) {
        ESP_LOGE(TAG, "mo sach: file %s qua lon (%ld byte > %d) — chua "
                      "ho tro o GD3-A",
                 path, fsize, READER_MAX_FILE_BYTES);
        fclose(f);
        return ESP_ERR_INVALID_SIZE;
    }
    s_text = heap_caps_malloc((size_t)fsize + 1,
                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_text) {
        ESP_LOGE(TAG, "mo sach: het PSRAM cho %ld byte", fsize);
        fclose(f);
        return ESP_ERR_NO_MEM;
    }
    size_t rd = fread(s_text, 1, (size_t)fsize, f);
    fclose(f);
    if (rd != (size_t)fsize) {
        ESP_LOGE(TAG, "mo sach: doc %s duoc %u/%ld byte", path,
                 (unsigned)rd, fsize);
        reader_close();
        return ESP_FAIL;
    }
    s_text[fsize] = '\0';
    s_len = (size_t)fsize;
    return reader_open_tail(path, title, start_offset, font_idx);
}

static void note_turn(void);

esp_err_t reader_open_buffer(const char *path, const char *title,
                             char *owned_text, size_t len,
                             uint32_t start_offset, int font_idx) {
    reader_close();
    if (!path || !owned_text) {
        heap_caps_free(owned_text);
        return ESP_ERR_INVALID_ARG;
    }
    if (len == 0) {
        ESP_LOGE(TAG, "mo sach (buffer): luong van ban rong cho %s",
                 path);
        heap_caps_free(owned_text);
        return ESP_ERR_INVALID_SIZE;
    }
    s_text = owned_text;
    s_len = len;
    return reader_open_tail(path, title, start_offset, font_idx);
}

esp_err_t reader_open_chapter(const char *path, const char *title,
                              char *owned_text, size_t len,
                              uint32_t start_offset, int font_idx,
                              bool to_last_page, bool preserve_turns,
                              const reader_book_pos_t *bpos) {
    int prev_turns = preserve_turns ? s_turns_since_full : 0;
    esp_err_t err = reader_open_buffer(path, title, owned_text, len,
                                       start_offset, font_idx);
    if (err != ESP_OK) {
        return err;
    }
    if (bpos) {
        s_book_pos = *bpos;
    }
    if (to_last_page && s_total > 0) {
        s_page = s_total - 1;
    }
    if (preserve_turns) {
        s_turns_since_full = prev_turns;
        note_turn();
    }
    return ESP_OK;
}

void reader_set_book_pos(const reader_book_pos_t *bpos) {
    if (bpos) {
        s_book_pos = *bpos;
    } else {
        memset(&s_book_pos, 0, sizeof(s_book_pos));
    }
}

void reader_mark_jump_full(void) {
    s_turns_since_full = 0;
    s_last_full = true;
}

bool reader_is_open(void) {
    return s_open;
}

const char *reader_path(void) {
    return s_path;
}

const char *reader_title(void) {
    return s_title;
}

int reader_font_index(void) {
    return font_idx_to_code(s_font_idx);
}

const char *reader_font_name(int idx) {
    return font_label(font_code_to_idx(idx));
}

int reader_page_index(void) {
    return s_page;
}

int reader_total_pages(void) {
    return s_total;
}

uint32_t reader_page_offset(void) {
    if (!s_offsets || s_total <= 0) {
        return 0;
    }
    return s_offsets[s_page];
}

double reader_fraction(void) {
    if (!s_open || s_len == 0) {
        return 0.0;
    }
    double fr;
    if (s_book_pos.chapter_count > 0 && s_book_pos.book_total_bytes > 0) {
        double in_ch = (double)reader_page_offset() / (double)s_len;
        if (in_ch < 0.0) in_ch = 0.0;
        if (in_ch > 1.0) in_ch = 1.0;
        double pos_b = (double)s_book_pos.chap_cum_bytes +
                       in_ch * (double)s_book_pos.chap_bytes;
        fr = pos_b / (double)s_book_pos.book_total_bytes;
    } else {
        fr = (double)reader_page_offset() / (double)s_len;
    }
    if (fr < 0.0) {
        fr = 0.0;
    }
    if (fr > 1.0) {
        fr = 1.0;
    }
    return fr;
}

int reader_percent(void) {
    if (s_total <= 0) {
        return 0;
    }
    if (s_book_pos.chapter_count > 0 && s_book_pos.book_total_bytes > 0) {
        if (s_book_pos.chapter_idx + 1 >= s_book_pos.chapter_count &&
            s_page + 1 >= s_total) {
            return 100;
        }
        int pct = (int)(reader_fraction() * 100.0);
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        return pct;
    }
    return (s_page + 1) * 100 / s_total;
}

/* ------------------------------------------------------------------ */
/* Lật trang                                                           */
/* ------------------------------------------------------------------ */
static void note_turn(void) {
    if (s_full_refresh_every <= 0) {
        s_turns_since_full = 0;
        s_last_full = false;
        return;
    }
    s_turns_since_full++;
    if (s_turns_since_full >= s_full_refresh_every) {
        s_turns_since_full = 0;
        s_last_full = true;
        ESP_LOGI(TAG, "chong bong ma: da lat %d trang — lan nay dung "
                      "FULL REFRESH",
                 s_full_refresh_every);
    } else {
        s_last_full = false;
    }
}

void reader_set_full_refresh_every(int turns) {
    if (turns < 0) {
        turns = 0;
    }
    if (turns > 1000) {
        turns = 1000;
    }
    s_full_refresh_every = turns;
    ESP_LOGI(TAG, "chong bong ma: khoang full refresh tu dong = %s",
             turns > 0 ? "bat" : "TAT (chi lam moi thu cong)");
    if (turns > 0) {
        ESP_LOGI(TAG, "chong bong ma: moi %d luot lat -> 1 full refresh",
                 turns);
    }
}

int reader_full_refresh_every(void) {
    return s_full_refresh_every;
}

bool reader_next_page(void) {
    if (!s_open || s_page + 1 >= s_total) {
        return false;
    }
    s_page++;
    note_turn();
    return true;
}

bool reader_prev_page(void) {
    if (!s_open || s_page <= 0) {
        return false;
    }
    s_page--;
    note_turn();
    return true;
}

bool reader_goto_offset(uint32_t offset) {
    if (!s_open) {
        return false;
    }
    int p = find_page_for_offset(offset);
    if (p == s_page) {
        return false;
    }
    s_page = p;
    /* Nhảy xa (bookmark/khôi phục): làm mới toàn phần ngay cho sạch. */
    s_turns_since_full = 0;
    s_last_full = true;
    return true;
}

bool reader_goto_page(int page) {
    if (!s_open || page < 0 || page >= s_total || page == s_page) {
        return false;
    }
    if (page == s_page + 1) {
        return reader_next_page();
    }
    s_page = page;
    note_turn();
    return true;
}

const char *reader_text_ptr(size_t *len_out) {
    if (!s_open || !s_text) {
        if (len_out) *len_out = 0;
        return NULL;
    }
    if (len_out) *len_out = s_len;
    return s_text;
}

const uint32_t *reader_page_offsets_ptr(int *total_out) {
    if (!s_open || !s_offsets) {
        if (total_out) *total_out = 0;
        return NULL;
    }
    if (total_out) *total_out = s_total;
    return s_offsets;
}

void reader_set_tts_playing(bool playing) {
    s_tts_playing = playing;
    s_tts_hl_start = 0;
    s_tts_hl_end = 0;
    s_drawn_hl_page = -1;
    s_drawn_hl_start = 0;
    s_drawn_hl_end = 0;
}

void reader_set_tts_highlight(bool on) {
    s_tts_highlight = on;
}

bool reader_tts_highlight(void) {
    return s_tts_highlight;
}

bool reader_tts_highlight_active(void) {
    return s_open && s_tts_playing && s_tts_highlight;
}

void reader_set_tts_span(uint32_t start, uint32_t end) {
    s_tts_hl_start = start;
    s_tts_hl_end = end;
}

void reader_panel_set_tts_speed(uint16_t speed_x100) {
    s_tts_speed_x100 = speed_x100;
}

/* Phan trang lai + giu vi tri theo offset. Dung chung cho doi co chu
 * va doi NGUON font (GD3-B2). */
static esp_err_t repaginate_keep(uint32_t keep, const char *why) {
    esp_err_t err = paginate();
    if (err != ESP_OK) {
        return err;
    }
    s_page = find_page_for_offset(keep);
    ESP_LOGI(TAG, "%s: font %s (nguon: %s) — giu offset %lu, nay o "
                  "trang %d/%d",
             why, font_label(s_font_idx),
             reader_active_font_label(), (unsigned long)keep, s_page + 1,
             s_total);
    return ESP_OK;
}

esp_err_t reader_apply_layout(const reader_layout_t *layout) {
    if (!layout) {
        return ESP_ERR_INVALID_ARG;
    }
    reader_layout_t nl = *layout;
    layout_clamp(&nl);
    if (memcmp(&nl, &s_layout, sizeof(nl)) == 0) {
        return ESP_OK; /* không đổi — khỏi phân trang lại */
    }
    s_layout = nl;
    ESP_LOGI(TAG, "trinh bay: le hai ben %d px, tren +%d, duoi +%d, "
                  "gian dong %d,%d, gian chu %d px",
             lay_margin_x(), MARGIN_V_STEPS[s_layout.margin_top_idx],
             MARGIN_V_STEPS[s_layout.margin_bot_idx],
             s_layout.line_spacing / 10, s_layout.line_spacing % 10,
             (int)s_layout.tracking);
    if (!s_open) {
        return ESP_OK;
    }
    return repaginate_keep(reader_page_offset(), "doi trinh bay");
}

esp_err_t reader_set_font(int font_idx) {
    if (!s_open) {
        return ESP_ERR_INVALID_STATE;
    }
    int idx = font_code_to_idx(font_idx);
    if (idx == s_font_idx) {
        return ESP_OK;
    }
    uint32_t keep = reader_page_offset();
    s_font_idx = idx;
    return repaginate_keep(keep, "doi co chu");
}

esp_err_t reader_on_font_changed(void) {
    if (!s_open) {
        return ESP_ERR_INVALID_STATE;
    }
    return repaginate_keep(reader_page_offset(), "doi nguon font");
}

void reader_set_underline(bool on) {
    s_underline = on;
    ESP_LOGI(TAG, "gach chan tung dong: %s", on ? "BAT" : "TAT");
}

bool reader_underline(void) {
    return s_underline;
}

bool reader_last_turn_full(void) {
    return s_last_full;
}

ui_rect_t reader_content_rect(void) {
    ui_rect_t r = {0, 0, FB_W, FB_H};
    return r;
}

reader_zone_t reader_hit_zone(int x, int y) {
    (void)y;
    if (x < FB_W / 3) {
        return READER_ZONE_PREV;
    }
    if (x >= 2 * FB_W / 3) {
        return READER_ZONE_NEXT;
    }
    return READER_ZONE_PANEL;
}

/* ------------------------------------------------------------------ */
/* Vùng chạm tự gán (6.11)                                             */
/* ------------------------------------------------------------------ */
#define RZ_EDGE_W (FB_W * 8 / 100) /* dai canh = 8% be rong = 54 px */

static const reader_touch_action_t ZONE_PRESET_KINDLE_MAP[RZ_COUNT] = {
    TACT_PREV_PAGE,     /* LEFT */
    TACT_NEXT_PAGE,     /* RIGHT */
    TACT_PANEL,         /* CENTER */
    TACT_NONE,          /* EDGE_LEFT: khong gan -> xuyen qua */
    TACT_NONE,          /* EDGE_RIGHT: khong gan -> xuyen qua */
};
static const reader_touch_action_t ZONE_PRESET_NEO_MAP[RZ_COUNT] = {
    TACT_PREV_PAGE,        /* LEFT */
    TACT_NEXT_PAGE,        /* RIGHT */
    TACT_PANEL,            /* CENTER */
    TACT_PREV_CHAPTER,     /* EDGE_LEFT */
    TACT_NEXT_CHAPTER,     /* EDGE_RIGHT */
};
static reader_touch_action_t s_zones[RZ_COUNT] = {
    TACT_PREV_PAGE, TACT_NEXT_PAGE, TACT_PANEL, TACT_NONE, TACT_NONE,
};

static const char *const ZONE_NAMES[RZ_COUNT] = {
    "Vùng trái", "Vùng phải", "Vùng giữa", "Cạnh trái", "Cạnh phải",
};
static const char *const ACTION_NAMES[TACT_COUNT] = {
    "Không gán",       "Trang trước", "Trang sau",  "Chương trước",
    "Chương sau",      "Mở panel",    "Đánh dấu trang",
    "Làm mới toàn phần", "Về màn hình chính", "Panel đèn",
};

const char *reader_zone_name(reader_zone_id_t zone) {
    if (zone < 0 || zone >= RZ_COUNT) {
        return "?";
    }
    return ZONE_NAMES[zone];
}

const char *reader_touch_action_name(reader_touch_action_t act) {
    if (act < 0 || act >= TACT_COUNT) {
        return "?";
    }
    return ACTION_NAMES[act];
}

reader_zone_id_t reader_zone_id_at(int x, int y) {
    (void)y;
    if (x < RZ_EDGE_W) {
        return RZ_EDGE_LEFT;
    }
    if (x >= FB_W - RZ_EDGE_W) {
        return RZ_EDGE_RIGHT;
    }
    if (x < FB_W / 3) {
        return RZ_LEFT;
    }
    if (x >= 2 * FB_W / 3) {
        return RZ_RIGHT;
    }
    return RZ_CENTER;
}

reader_touch_action_t reader_hit_action(int x, int y) {
    reader_zone_id_t zid = reader_zone_id_at(x, y);
    reader_touch_action_t act = s_zones[zid];
    if (act != TACT_NONE) {
        return act;
    }
    if (zid == RZ_EDGE_LEFT) {  /* cạnh không gán -> vùng trái bên dưới */
        return s_zones[RZ_LEFT];
    }
    if (zid == RZ_EDGE_RIGHT) {
        return s_zones[RZ_RIGHT];
    }
    return TACT_NONE;
}

reader_touch_action_t reader_zone_get(reader_zone_id_t zone) {
    if (zone < 0 || zone >= RZ_COUNT) {
        return TACT_NONE;
    }
    return s_zones[zone];
}

void reader_zone_set(reader_zone_id_t zone, reader_touch_action_t act) {
    if (zone < 0 || zone >= RZ_COUNT || act < 0 || act >= TACT_COUNT) {
        return;
    }
    s_zones[zone] = act;
    ESP_LOGI(TAG, "vung cham: %s -> %s", ZONE_NAMES[zone],
             ACTION_NAMES[act]);
}

void reader_zone_apply_preset(int preset) {
    const reader_touch_action_t *map =
        preset == READER_PRESET_NEO ? ZONE_PRESET_NEO_MAP
                                    : ZONE_PRESET_KINDLE_MAP;
    for (int i = 0; i < RZ_COUNT; i++) {
        s_zones[i] = map[i];
    }
    ESP_LOGI(TAG, "vung cham: ap preset %s",
             preset == READER_PRESET_NEO ? "Neo Reader" : "Kindle");
}

int reader_zone_detect_preset(void) {
    bool kindle = true, neo = true;
    for (int i = 0; i < RZ_COUNT; i++) {
        if (s_zones[i] != ZONE_PRESET_KINDLE_MAP[i]) kindle = false;
        if (s_zones[i] != ZONE_PRESET_NEO_MAP[i]) neo = false;
    }
    if (kindle) {
        return READER_PRESET_KINDLE;
    }
    if (neo) {
        return READER_PRESET_NEO;
    }
    return READER_PRESET_CUSTOM;
}

/* ------------------------------------------------------------------ */
/* Chương cho sách TXT: nhận diện dòng tiêu đề                          */
/* ------------------------------------------------------------------ */
#define TXT_CH_MAX 2048

/* Dong tai [start, end) co phai tieu de chuong: sau khoang trang dau
 * dong, bat dau bang "Chương"/"Chapter" (theo sau la ky tu phan cach)
 * hoac "Hồi " (da gom dau cach). So khop tren byte UTF-8 tho. */
static bool line_is_chapter_heading(size_t start, size_t end) {
    size_t p = start;
    while (p < end && (s_text[p] == ' ' || s_text[p] == '\t')) {
        p++;
    }
    size_t avail = end - p;
    static const char *const PREFIXES[] = {"Chương", "Chapter"};
    for (size_t i = 0; i < sizeof(PREFIXES) / sizeof(PREFIXES[0]); i++) {
        size_t plen = strlen(PREFIXES[i]);
        if (avail > plen && memcmp(s_text + p, PREFIXES[i], plen) == 0) {
            char c = s_text[p + plen];
            if (c == ' ' || c == '\t' || c == '.' || c == ':' ||
                (c >= '0' && c <= '9')) {
                return true;
            }
        }
    }
    static const char HOI[] = "Hồi ";
    if (avail >= sizeof(HOI) - 1 &&
        memcmp(s_text + p, HOI, sizeof(HOI) - 1) == 0) {
        return true;
    }
    return false;
}

static void txt_chapters_build(void) {
    heap_caps_free(s_ch_offs);
    s_ch_offs = heap_caps_malloc(sizeof(uint32_t) * TXT_CH_MAX,
                                 MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_ch_count = 0;
    if (!s_ch_offs) {
        ESP_LOGW(TAG, "TXT chuong: het PSRAM cho bang chuong");
        return;
    }
    size_t pos = s_text_off;
    while (pos < s_len && s_ch_count < TXT_CH_MAX) {
        size_t eol = pos;
        while (eol < s_len && s_text[eol] != '\n') {
            eol++;
        }
        size_t lend = eol;
        if (lend > pos && s_text[lend - 1] == '\r') {
            lend--;
        }
        if (line_is_chapter_heading(pos, lend)) {
            s_ch_offs[s_ch_count++] = (uint32_t)pos;
        }
        pos = eol + 1;
    }
    ESP_LOGI(TAG, "TXT chuong: quet %u byte -> %d tieu de chuong "
                  "(Chuong/Chapter/Hoi)",
             (unsigned)s_len, s_ch_count);
}

int reader_txt_chapter_count(void) {
    return s_ch_count;
}

int reader_txt_chapter_step(int dir) {
    if (!s_open) {
        return -1;
    }
    if (s_ch_count < 0) {
        txt_chapters_build();
    }
    if (s_ch_count == 0) {
        /* Khong thay tieu de: nhay +-5% do dai sach. */
        uint32_t cur = reader_page_offset();
        uint32_t step = (uint32_t)(s_len / 20);
        if (step == 0) {
            step = 1;
        }
        uint32_t target;
        if (dir > 0) {
            target = cur + step;
            if (target >= s_len) {
                target = (uint32_t)s_len - 1;
            }
        } else {
            target = cur > step ? cur - step : 0;
        }
        ESP_LOGI(TAG, "TXT chuong: KHONG thay tieu de — nhay %s5%% do "
                      "dai sach: offset %lu -> %lu",
                 dir > 0 ? "+" : "-", (unsigned long)cur,
                 (unsigned long)target);
        if (!reader_goto_offset(target)) {
            return -1;
        }
        return 0;
    }
    uint32_t cur_off = reader_page_offset();
    int cur = -1;
    for (int i = 0; i < s_ch_count; i++) {
        if (s_ch_offs[i] <= cur_off) {
            cur = i;
        } else {
            break;
        }
    }
    int target = cur + dir;
    if (target < 0 || target >= s_ch_count) {
        ESP_LOGI(TAG, "TXT chuong: da o chuong %s (%d/%d) — khong nhay",
                 dir > 0 ? "cuoi" : "dau", cur + 1, s_ch_count);
        return -1;
    }
    ESP_LOGI(TAG, "TXT chuong: nhay toi chuong %d/%d @ offset %lu "
                  "(theo tieu de dong)",
             target + 1, s_ch_count, (unsigned long)s_ch_offs[target]);
    reader_goto_offset(s_ch_offs[target]);
    return target;
}

/* ------------------------------------------------------------------ */
/* Vẽ trang đọc                                                        */
/* ------------------------------------------------------------------ */
/* Bookmark cua sach dang mo (main bao qua reader_set_bookmark_hint moi
 * lan ve) — de ve dai bookmark goc phai tren nhu Kindle. */
static bool s_bm_has;
static int s_bm_chap = -1;
static uint32_t s_bm_off;

void reader_set_bookmark_hint(bool has, int chap, uint32_t off) {
    s_bm_has = has;
    s_bm_chap = chap;
    s_bm_off = off;
}

bool reader_page_has_bookmark(void) {
    if (!s_open || !s_bm_has || s_total <= 0) {
        return false;
    }
    if (s_book_pos.chapter_count > 0 &&
        s_bm_chap != s_book_pos.chapter_idx) {
        return false;
    }
    return find_page_for_offset(s_bm_off) == s_page;
}

static void format_page_label(char *out, size_t cap) {
    if (s_book_pos.chapter_count > 0) {
        snprintf(out, cap, "Ch.%d/%d · Trang %d / %d",
                 s_book_pos.chapter_idx + 1, s_book_pos.chapter_count,
                 s_page + 1, s_total);
    } else {
        snprintf(out, cap, "Trang %d / %d", s_page + 1, s_total);
    }
}

/* Dai bookmark (ribbon) treo tu mep tren: than chu nhat + duoi xe chu V.
 * filled = false ve vien rong (trang chua danh dau). */
static void draw_ribbon(fb_t *fb, int x, int y, int w, int h, bool filled) {
    const int notch = w / 2;
    for (int r = 0; r < h; r++) {
        int cut = r - (h - notch); /* > 0: dang o phan duoi xe V */
        if (cut <= 0) {
            fb_hline(fb, x, y + r, w, FB_GRAY_BLACK);
        } else {
            int side = w / 2 - cut;
            if (side > 0) {
                fb_hline(fb, x, y + r, side, FB_GRAY_BLACK);
                fb_hline(fb, x + w - side, y + r, side, FB_GRAY_BLACK);
            }
        }
    }
    if (!filled) {
        const int t = 3;
        for (int r = 0; r < h - t; r++) {
            int cut = r - (h - notch) + t;
            int ix = x + t, iw = w - 2 * t;
            if (cut <= 0) {
                fb_hline(fb, ix, y + r, iw, FB_GRAY_WHITE);
            } else {
                int side = iw / 2 - cut;
                if (side > 0) {
                    fb_hline(fb, ix, y + r, side, FB_GRAY_WHITE);
                    fb_hline(fb, ix + iw - side, y + r, side, FB_GRAY_WHITE);
                }
            }
        }
    }
}

/* Ve 1 dong; dong khong phai cuoi doan thi can deu hai bien (kieu
 * Kindle) bang cach chia phan du vao cac khoang trang giua tu. Dong co
 * khoang du qua lon (> 1 em moi khe — vd tu rat dai bi day xuong) thi
 * de can trai cho khoi thua. */
static void draw_line(fb_t *fb, const EpdFont *font, int x, int baseline,
                      int avail, char *buf, bool justify, int tracking) {
    int gaps = 0;
    for (char *c = buf; *c; c++) {
        if (*c == ' ' && c > buf && c[-1] != ' ') {
            gaps++;
        }
    }
    int natural = text_width_tracked(font, buf, tracking);
    int extra = avail - natural;
    if (!justify || gaps == 0 || extra <= 0 ||
        extra > gaps * (int)font->advance_y) {
        text_draw_tracked(fb, font, x, baseline, buf, FB_GRAY_BLACK,
                          FB_GRAY_WHITE, 0, tracking);
        return;
    }
    int gi = 0;
    char *w = buf;
    while (*w) {
        while (*w == ' ') {
            w++;
        }
        if (!*w) {
            break;
        }
        char *e = w;
        while (*e && *e != ' ') {
            e++;
        }
        /* x cua tu = bo rong tien to (giu nguyen khoang trang goc) +
         * phan du chia deu cho cac khe da qua. */
        char save = *w;
        *w = '\0';
        int px = text_width_tracked(font, buf, tracking);
        *w = save;
        char save_e = *e;
        *e = '\0';
        text_draw_tracked(fb, font, x + px + (extra * gi) / gaps, baseline,
                          w, FB_GRAY_BLACK, FB_GRAY_WHITE, 0, tracking);
        *e = save_e;
        gi++;
        w = e;
    }
}

#define TTS_HL_THICKNESS 3

static int tts_underline_y(const EpdFont *font, int baseline) {
    int uy = baseline - font->descender;
    int max_y = R_FOOTER_TOP - TTS_HL_THICKNESS - 2;
    if (uy > max_y) {
        uy = max_y;
    }
    return uy;
}

static bool line_span_x(const EpdFont *font, int x, int avail, char *buf,
                        bool justify, int tracking, size_t off_a,
                        size_t off_b, int *rx0, int *rx1) {
    while (off_a < off_b && (buf[off_a] == ' ' || buf[off_a] == '\t')) {
        off_a++;
    }
    while (off_b > off_a &&
           (buf[off_b - 1] == ' ' || buf[off_b - 1] == '\t')) {
        off_b--;
    }
    if (off_a >= off_b) {
        return false;
    }
    int gaps = 0;
    for (const char *c = buf; *c; c++) {
        if (*c == ' ' && c > buf && c[-1] != ' ') {
            gaps++;
        }
    }
    int natural = text_width_tracked(font, buf, tracking);
    int extra = avail - natural;
    bool is_just = justify && gaps > 0 && extra > 0 &&
                   extra <= gaps * (int)font->advance_y;
    int gi_a = 0;
    int gi_b = 0;
    if (is_just) {
        for (size_t i = 1; i <= off_a; i++) {
            if (buf[i] != ' ' && buf[i - 1] == ' ') {
                gi_a++;
            }
        }
        gi_b = gi_a;
        for (size_t i = off_a + 1; i < off_b; i++) {
            if (buf[i] != ' ' && buf[i - 1] == ' ') {
                gi_b++;
            }
        }
    }
    char sa = buf[off_a];
    buf[off_a] = '\0';
    int wa = text_width_tracked(font, buf, tracking);
    buf[off_a] = sa;
    char sb = buf[off_b];
    buf[off_b] = '\0';
    int wb = text_width_tracked(font, buf, tracking);
    buf[off_b] = sb;
    *rx0 = x + wa + (is_just ? (extra * gi_a) / gaps : 0);
    *rx1 = x + wb + (is_just ? (extra * gi_b) / gaps : 0);
    return *rx1 > *rx0;
}

static void render_page_line(fb_t *fb, const EpdFont *font, int mx,
                             const rline_t *ln, bool ps, int li,
                             char *line_buf, size_t buf_cap,
                             uint32_t hl_start, uint32_t hl_end,
                             bool draw_tts_hl) {
    size_t n = ln->end - ln->start;
    if (n >= buf_cap) {
        n = buf_cap - 1;
    }
    memcpy(line_buf, s_text + ln->start, n);
    line_buf[n] = '\0';
    int ind = (ps && n > 0) ? lay_indent() : 0;
    int baseline = lay_text_top() + li * lay_line_height() + font->ascender;
    int avail = lay_text_w() - ind;
    bool justify = !ln->para_end;
    draw_line(fb, font, mx + ind, baseline, avail, line_buf, justify,
              (int)s_layout.tracking);
    /* Gạch chân dòng (6.8): kẻ mảnh xám nhạt ngay dưới chân dòng;
     * dòng căn đều thì kẻ hết bề ngang; không đổi phân trang. */
    if (s_underline && n > 0) {
        int uw = ln->para_end ? text_width_tracked(font, line_buf,
                                                   (int)s_layout.tracking)
                              : avail;
        int uy = baseline - font->descender + 2;
        if (uw > 0 && uy < lay_text_bottom()) {
            fb_fill_rect(fb, mx + ind, uy, uw, 1, 5);
        }
    }
    /* To sang cau TTS (gach chan dam 3 px den: ro ca tren DU-8 1-bit
     * lan GL16/GC16, khong mat tuong phan nhu nen xam duoi DU). */
    if (draw_tts_hl && n > 0 && hl_end > hl_start) {
        size_t line_s = ln->start;
        size_t line_e = ln->start + n;
        size_t a = (size_t)hl_start > line_s ? (size_t)hl_start : line_s;
        size_t b = (size_t)hl_end < line_e ? (size_t)hl_end : line_e;
        if (a < b) {
            int rx0 = 0, rx1 = 0;
            if (line_span_x(font, mx + ind, avail, line_buf, justify,
                            (int)s_layout.tracking, a - line_s, b - line_s,
                            &rx0, &rx1)) {
                int uy = tts_underline_y(font, baseline);
                fb_fill_rect(fb, rx0, uy, rx1 - rx0, TTS_HL_THICKNESS,
                             FB_GRAY_BLACK);
            }
        }
    }
}

void reader_render(fb_t *fb) {
    fb_clear(fb, FB_GRAY_WHITE);
    if (!s_open) {
        text_draw_top(fb, &vi_bold_17, R_MARGIN_X, 200,
                      "Chưa mở sách nào.", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        return;
    }
    const EpdFont *font = cur_font();
    const int mx = lay_margin_x();
    bool draw_hl = s_tts_playing && s_tts_highlight;

    int lpp = lines_per_page();
    size_t stop = (s_page + 1 < s_total) ? s_offsets[s_page + 1] : s_len;
    size_t pos = s_offsets[s_page];
    bool ps = is_para_start_at(pos);
    int li = 0;
    char line_buf[1024];
    while (pos < stop && li < lpp) {
        rline_t ln;
        size_t np;
        parse_line(pos, ps, &ln, &np);
        if (np <= pos) {
            break;
        }
        render_page_line(fb, font, mx, &ln, ps, li, line_buf, sizeof(line_buf),
                         s_tts_hl_start, s_tts_hl_end, draw_hl);
        ps = ln.para_end;
        pos = np;
        li++;
    }
    if (draw_hl && s_tts_hl_end > s_tts_hl_start) {
        s_drawn_hl_page = s_page;
        s_drawn_hl_start = s_tts_hl_start;
        s_drawn_hl_end = s_tts_hl_end;
    } else {
        s_drawn_hl_page = -1;
        s_drawn_hl_start = 0;
        s_drawn_hl_end = 0;
    }

    /* Chan trang kieu Kindle: chu nho xam, khong vach ke. */
    char foot[64], pbuf[16], ffit[64];
    snprintf(pbuf, sizeof(pbuf), "%d%%", reader_percent());
    int pw = text_width(&vi_regular_14, pbuf);
    int max_fw = FB_W - 2 * mx - pw - 16;
    if (s_tts_playing) {
        const char *tts_msg = "Đang đọc · chạm để dừng";
        int tts_left = FB_W / 2 - text_width(&vi_regular_14, tts_msg) / 2;
        int lim = tts_left - mx - 12;
        if (lim < max_fw) max_fw = lim;
        text_draw_centered(fb, &vi_regular_14, FB_W / 2, R_FOOTER_TOP,
                           tts_msg, 5, FB_GRAY_WHITE, 0);
    }
    format_page_label(foot, sizeof(foot));
    if (max_fw > 24) {
        text_truncate(&vi_regular_14, foot, ffit, sizeof(ffit), max_fw);
        text_draw_top(fb, &vi_regular_14, mx, R_FOOTER_TOP, ffit, 5,
                      FB_GRAY_WHITE, 0);
    }
    text_draw_top(fb, &vi_regular_14, FB_W - mx - pw, R_FOOTER_TOP, pbuf, 5,
                  FB_GRAY_WHITE, 0);
    if (reader_page_has_bookmark()) {
        draw_ribbon(fb, FB_W - 64, 0, 30, 46, true);
    }
}

static bool span_hits_line(const rline_t *ln, uint32_t a, uint32_t b) {
    return b > a && ln->end > ln->start &&
           (size_t)a < ln->end && (size_t)b > ln->start;
}

bool reader_update_tts_highlight(fb_t *fb, ui_rect_t *dirty_out) {
    if (dirty_out) {
        *dirty_out = (ui_rect_t){0, 0, 0, 0};
    }
    if (!fb || !s_open || !s_tts_playing || !s_tts_highlight) {
        return false;
    }
    uint32_t old_a = (s_drawn_hl_page == s_page) ? s_drawn_hl_start : 0;
    uint32_t old_b = (s_drawn_hl_page == s_page) ? s_drawn_hl_end : 0;
    uint32_t new_a = s_tts_hl_start;
    uint32_t new_b = s_tts_hl_end;
    if (s_drawn_hl_page == s_page && old_a == new_a && old_b == new_b) {
        return false;
    }

    int lpp = lines_per_page();
    if (lpp > R_MAX_LINES_PER_PAGE) {
        lpp = R_MAX_LINES_PER_PAGE;
    }
    rline_t lines[R_MAX_LINES_PER_PAGE];
    bool line_ps[R_MAX_LINES_PER_PAGE];
    int line_cnt = 0;
    int first_dirty = -1;
    int last_dirty = -1;

    size_t stop = (s_page + 1 < s_total) ? s_offsets[s_page + 1] : s_len;
    size_t pos = s_offsets[s_page];
    bool ps = is_para_start_at(pos);
    while (pos < stop && line_cnt < lpp) {
        size_t np;
        parse_line(pos, ps, &lines[line_cnt], &np);
        if (np <= pos) {
            break;
        }
        line_ps[line_cnt] = ps;
        if (span_hits_line(&lines[line_cnt], old_a, old_b) ||
            span_hits_line(&lines[line_cnt], new_a, new_b)) {
            if (first_dirty < 0) {
                first_dirty = line_cnt;
            }
            last_dirty = line_cnt;
        }
        ps = lines[line_cnt].para_end;
        pos = np;
        line_cnt++;
    }

    s_drawn_hl_page = s_page;
    s_drawn_hl_start = new_a;
    s_drawn_hl_end = new_b;
    if (first_dirty < 0) {
        return false;
    }

    const EpdFont *font = cur_font();
    const int mx = lay_margin_x();
    int base_first = lay_text_top() + first_dirty * lay_line_height() +
                     font->ascender;
    int base_last = lay_text_top() + last_dirty * lay_line_height() +
                    font->ascender;
    int y0 = tts_underline_y(font, base_first) - 2;
    int y1 = tts_underline_y(font, base_last) + TTS_HL_THICKNESS + 2;
    if (y0 < 0) y0 = 0;
    if (y1 > R_FOOTER_TOP) y1 = R_FOOTER_TOP;
    int x0 = mx & ~1;
    int x1 = (mx + lay_text_w() + 1) & ~1;
    if (x1 > FB_W) x1 = FB_W;
    y0 &= ~1;
    y1 = (y1 + 1) & ~1;
    if (y1 > R_FOOTER_TOP) y1 = R_FOOTER_TOP & ~1;
    if (y1 <= y0 || x1 <= x0) {
        return false;
    }

    fb_fill_rect(fb, x0, y0, x1 - x0, y1 - y0, FB_GRAY_WHITE);
    char line_buf[1024];
    for (int i = 0; i < line_cnt; i++) {
        int top_i = lay_text_top() + i * lay_line_height();
        int base_i = top_i + font->ascender;
        int box_top = top_i - 10;
        int box_bot = tts_underline_y(font, base_i) + TTS_HL_THICKNESS + 2;
        if (box_bot > y0 && box_top < y1) {
            render_page_line(fb, font, mx, &lines[i], line_ps[i], i,
                             line_buf, sizeof(line_buf), new_a, new_b, true);
        }
    }
    if (dirty_out) {
        *dirty_out = (ui_rect_t){x0, y0, x1 - x0, y1 - y0};
    }
    return true;
}

/* ------------------------------------------------------------------ */
/* Thanh cong cu doc (kieu Kindle, 01/12)                              */
/* ------------------------------------------------------------------ */
/* Cham giua man: trang sach VAN HIEN o duoi, chi phu thanh tren + thanh
 * duoi (thay cho man nut day du truoc day). "Aa" mo tam cai dat chu o
 * nua duoi. Cham vao phan trang sach con lo = dong thanh cong cu.
 * Nut khong dung duoc (sach khong co muc luc/bia, chua co bookmark)
 * thi KHONG ve: ve chu xam se bien mat duoi DU (xam >= 8 thanh trang)
 * va de lai o trong vo nghia — nhu "Toi bookmark" cu. */
#define TB_ROW1_H 84
#define TB_H 168
#define TB_BOT_Y (FB_H - 252)
#define TB_TTS_Y (TB_BOT_Y + 84)
#define TB_BTN_Y (FB_H - 96)
/* Tam Aa: 7 hang cao 88 — Co chu / Le / Gian dong / Gian chu (nhan trai
 * + 3 nac), Font, [Tuy chinh | Vung cham | Gach chan], Xong. */
#define AA_ROW_H 88
#define AA_Y (FB_H - 24 - 7 * AA_ROW_H)
#define AA_ROW_Y(r) (AA_Y + 20 + (r) * AA_ROW_H)
#define AA_FONTROW_Y AA_ROW_Y(4)
#define AA_CFG_Y AA_ROW_Y(5)
#define AA_DONE_Y AA_ROW_Y(6)
#define AA_BTN_H 76
#define AA_SEG_W 148
#define AA_SEG_X(i) (196 + (i) * (AA_SEG_W + 12))
#define AA_CFG_W 201
#define AA_CFG_X(i) (24 + (i) * (AA_CFG_W + 16))

static bool s_panel_aa;

void reader_panel_set_aa(bool on) {
    s_panel_aa = on;
}

bool reader_panel_aa(void) {
    return s_panel_aa;
}

static ui_rect_t rc(int x, int y, int w, int h) {
    ui_rect_t r = {x, y, w, h};
    return r;
}
/* Chia deu be rong FB_W cho n o dang hien (dung chung cho ve va hit-test
 * o ca hang cong cu tren lan hang nut duoi -> khong de khoang trong). */
static ui_rect_t tb_even_rect(int i, int n, int y, int h) {
    int cw = FB_W / n;
    int x = i * cw;
    int w = (i == n - 1) ? (FB_W - x) : cw;
    return rc(x, y, w, h);
}

typedef struct {
    reader_panel_action_t act;
    const char *label;
    bool on;
} tb_item_t;

static int tb_build_tools(tb_item_t *out) {
    int n = 0;
    out[n++] = (tb_item_t){PANEL_ACT_AA, "Aa", s_panel_aa};
    out[n++] = (tb_item_t){PANEL_ACT_TTS, "Nghe", s_tts_playing};
    if (s_has_toc) {
        out[n++] = (tb_item_t){PANEL_ACT_TOC, "Mục lục", false};
    }
    if (s_has_cover) {
        out[n++] = (tb_item_t){PANEL_ACT_COVER, "Bìa sách", false};
    }
    return n;
}

static int tb_build_bot_btns(bool has_bookmark, tb_item_t *out) {
    int n = 0;
    out[n++] = (tb_item_t){PANEL_ACT_CHAPTER_PREV, "← Chương", false};
    if (has_bookmark) {
        out[n++] = (tb_item_t){PANEL_ACT_BOOKMARK_GO, "Tới dấu", false};
    }
    out[n++] = (tb_item_t){PANEL_ACT_CHAPTER_NEXT, "Chương →", false};
    out[n++] = (tb_item_t){PANEL_ACT_FULL_REFRESH, "Làm mới", false};
    return n;
}

static ui_rect_t tb_tts_speed_rect(void) {
    return rc(24, TB_TTS_Y, 310, 58);
}
static ui_rect_t tb_tts_cfg_rect(void) {
    return rc(350, TB_TTS_Y, FB_W - 374, 58);
}
/* Nac i cua hang r (0 = co chu, 1..3 = le / gian dong / gian chu). */
static ui_rect_t aa_seg_rect(int r, int i) {
    return rc(AA_SEG_X(i), AA_ROW_Y(r), AA_SEG_W, AA_BTN_H);
}
static ui_rect_t aa_cfg_rect(int i) {
    return rc(AA_CFG_X(i), AA_CFG_Y, AA_CFG_W, AA_BTN_H);
}
#define TB_HOME_RECT rc(0, 0, 264, TB_ROW1_H)
#define TB_BM_RECT rc(FB_W - 110, 0, 110, TB_ROW1_H)
/* Hang font chia: "Font: ..." ben trai + "Dam: N" ben phai (02/12). */
#define AA_WEIGHT_W 170
#define AA_FONTROW_RECT \
    rc(24, AA_FONTROW_Y, FB_W - 48 - AA_WEIGHT_W - 16, AA_BTN_H)
#define AA_WEIGHT_RECT \
    rc(FB_W - 24 - AA_WEIGHT_W, AA_FONTROW_Y, AA_WEIGHT_W, AA_BTN_H)
#define AA_DONE_RECT rc(24, AA_DONE_Y, FB_W - 48, AA_BTN_H)

static void draw_box_button(fb_t *fb, ui_rect_t r, const char *label,
                            bool filled) {
    if (filled) {
        fb_fill_rect(fb, r.x, r.y, r.w, r.h, FB_GRAY_BLACK);
        text_draw_in_box(fb, r.x, r.y, r.w, r.h, label, FB_GRAY_WHITE,
                         FB_GRAY_BLACK);
    } else {
        fb_draw_rect(fb, r.x, r.y, r.w, r.h, 2, FB_GRAY_BLACK);
        text_draw_in_box(fb, r.x, r.y, r.w, r.h, label, FB_GRAY_BLACK,
                         FB_GRAY_WHITE);
    }
}

/* O cong cu phang (khong khung) — kieu thanh cong cu Kindle. Pad 6 px
 * moi ben de 4 nut van chua vua "Bia sach" 1 dong. */
static void draw_flat_cell(fb_t *fb, ui_rect_t r, const char *label,
                           bool on) {
    if (on) {
        fb_fill_rect(fb, r.x + 10, r.y + 8, r.w - 20, r.h - 16,
                     FB_GRAY_BLACK);
        text_draw_in_box_pad(fb, r.x + 10, r.y + 8, r.w - 20, r.h - 16, 6,
                             label, FB_GRAY_WHITE, FB_GRAY_BLACK);
    } else {
        text_draw_in_box_pad(fb, r.x, r.y, r.w, r.h, 6, label,
                             FB_GRAY_BLACK, FB_GRAY_WHITE);
    }
}

void reader_render_panel(fb_t *fb, bool has_bookmark) {
    reader_render(fb); /* trang sach lam nen */

    /* --- Thanh tren --- */
    fb_fill_rect(fb, 0, 0, FB_W, TB_H, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_17, 16, 20, "← Trang chủ", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    char tbuf[LIB_TITLE_MAX];
    text_truncate(&vi_regular_14, s_title, tbuf, sizeof(tbuf), 320);
    text_draw_centered(fb, &vi_regular_14, 436, 24, tbuf, FB_GRAY_BLACK,
                       FB_GRAY_WHITE, 0);
    draw_ribbon(fb, FB_W - 70, 0, 36, 56, reader_page_has_bookmark());
    fb_hline(fb, 0, TB_ROW1_H, FB_W, FB_GRAY_BLACK);
    tb_item_t tools[4];
    int n_tools = tb_build_tools(tools);
    for (int i = 0; i < n_tools; i++) {
        draw_flat_cell(fb, tb_even_rect(i, n_tools, TB_ROW1_H, TB_H - TB_ROW1_H),
                       tools[i].label, tools[i].on);
    }
    fb_fill_rect(fb, 0, TB_H, FB_W, 2, FB_GRAY_BLACK);

    if (s_panel_aa) {
        /* --- Tam cai dat chu (Aa) --- */
        fb_fill_rect(fb, 0, AA_Y, FB_W, FB_H - AA_Y, FB_GRAY_WHITE);
        fb_fill_rect(fb, 0, AA_Y, FB_W, 2, FB_GRAY_BLACK);
        static const char *const ROW_NAME[4] = {"Cỡ chữ", "Lề",
                                                "Giãn dòng", "Giãn chữ"};
        static const char *const STEP_NAME[READER_TYPO_STEPS] = {
            "Hẹp", "Vừa", "Rộng"};
        for (int r = 0; r < 4; r++) {
            text_draw_top(fb, &vi_regular_14, 24, AA_ROW_Y(r) + 21,
                          ROW_NAME[r], FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
            if (r == 0) {
                /* Kieu Kindle: [A−] so co [A+]; o giua chi hien so. */
                char num[16];
                snprintf(num, sizeof(num), "%d", s_font_idx + 1);
                draw_box_button(fb, aa_seg_rect(0, 0), "A−",
                                false);
                ui_rect_t mid = aa_seg_rect(0, 1);
                text_draw_in_box(fb, mid.x, mid.y, mid.w, mid.h, num,
                                 FB_GRAY_BLACK, FB_GRAY_WHITE);
                draw_box_button(fb, aa_seg_rect(0, 2), "A+", false);
                continue;
            }
            int sel = reader_typo_preset((reader_typo_kind_t)(r - 1));
            for (int i = 0; i < 3; i++) {
                draw_box_button(fb, aa_seg_rect(r, i), STEP_NAME[i],
                                i == sel);
            }
        }
        char ffull[96], flabel[96];
        snprintf(ffull, sizeof(ffull), "Font: %s",
                 reader_active_font_label());
        text_truncate(&vi_bold_17, ffull, flabel, sizeof(flabel),
                      AA_FONTROW_RECT.w - 24);
        draw_box_button(fb, AA_FONTROW_RECT, flabel, false);
        if (ttf_font_active()) {
            char wl[24];
            snprintf(wl, sizeof(wl), "Đậm: %d", ttf_font_weight());
            draw_box_button(fb, AA_WEIGHT_RECT, wl, ttf_font_weight() > 0);
        } else {
            /* Font noi tai khong chinh do dam duoc. */
            draw_box_button(fb, AA_WEIGHT_RECT, "Đậm: –", false);
        }
        draw_box_button(fb, aa_cfg_rect(0), "Tuỳ chỉnh", false);
        draw_box_button(fb, aa_cfg_rect(1), "Vùng chạm", false);
        char ulabel[48];
        snprintf(ulabel, sizeof(ulabel), "Gạch: %s",
                 s_underline ? "Bật" : "Tắt");
        draw_box_button(fb, aa_cfg_rect(2), ulabel, s_underline);
        draw_box_button(fb, AA_DONE_RECT, "Xong", false);
        return;
    }

    /* --- Thanh duoi: vi tri + thanh tien do + nut --- */
    fb_fill_rect(fb, 0, TB_BOT_Y, FB_W, FB_H - TB_BOT_Y, FB_GRAY_WHITE);
    fb_fill_rect(fb, 0, TB_BOT_Y, FB_W, 2, FB_GRAY_BLACK);
    char pos[64], pfit[64], pct[16];
    snprintf(pct, sizeof(pct), "%d%%", reader_percent());
    int pct_w = text_width(&vi_regular_14, pct);
    format_page_label(pos, sizeof(pos));
    text_truncate(&vi_regular_14, pos, pfit, sizeof(pfit),
                  FB_W - 48 - pct_w - 16);
    text_draw_top(fb, &vi_regular_14, 24, TB_BOT_Y + 14, pfit,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    text_draw_top(fb, &vi_regular_14, FB_W - 24 - pct_w,
                  TB_BOT_Y + 14, pct, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    const int bar_x = 24, bar_w = FB_W - 48, bar_y = TB_BOT_Y + 56;
    fb_draw_rect(fb, bar_x, bar_y, bar_w, 12, 2, FB_GRAY_BLACK);
    int fill = (int)(reader_fraction() * (bar_w - 4));
    if (fill > 0) {
        fb_fill_rect(fb, bar_x + 2, bar_y + 2, fill, 8, FB_GRAY_BLACK);
    }
    {
        char sbuf[32];
        snprintf(sbuf, sizeof(sbuf), "Tốc độ: %u.%ux",
                 (unsigned)(s_tts_speed_x100 / 100),
                 (unsigned)((s_tts_speed_x100 % 100) / 10));
        draw_box_button(fb, tb_tts_speed_rect(), sbuf, false);
        draw_box_button(fb, tb_tts_cfg_rect(), "Giọng & Tải >", false);
    }
    fb_hline(fb, 24, TB_BTN_Y - 4, FB_W - 48, 8);
    tb_item_t bbtns[4];
    int n_bbtns = tb_build_bot_btns(has_bookmark, bbtns);
    for (int i = 0; i < n_bbtns; i++) {
        ui_rect_t br = tb_even_rect(i, n_bbtns, TB_BTN_Y, FB_H - TB_BTN_Y);
        draw_flat_cell(fb, br, bbtns[i].label, false);
        if (i > 0) {
            fb_fill_rect(fb, br.x, TB_BTN_Y + 22, 1, 52, FB_GRAY_BLACK);
        }
    }
}

static int s_panel_font_idx;

reader_panel_action_t reader_panel_hit(int x, int y, bool has_bookmark) {
    s_panel_font_idx = -1;
    if (ui_rect_contains(TB_HOME_RECT, x, y)) {
        return PANEL_ACT_HOME;
    }
    if (ui_rect_contains(TB_BM_RECT, x, y)) {
        return PANEL_ACT_BOOKMARK_SAVE;
    }
    tb_item_t tools[4];
    int n_tools = tb_build_tools(tools);
    for (int i = 0; i < n_tools; i++) {
        if (ui_rect_contains(tb_even_rect(i, n_tools, TB_ROW1_H,
                                          TB_H - TB_ROW1_H),
                             x, y)) {
            return tools[i].act;
        }
    }
    if (y < TB_H) {
        return PANEL_ACT_IGNORE; /* cham trong thanh tren, ngoai nut */
    }
    if (s_panel_aa) {
        if (y < AA_Y) {
            return PANEL_ACT_BACK;
        }
        /* A− / A+ : buoc 1 co, kep 1..READER_FONT_SIZES; cham so o giua
         * hoac cham A− o co 1 -> bo qua (khong phan trang lai vo ich). */
        for (int i = 0; i < 3; i += 2) {
            if (ui_rect_contains(aa_seg_rect(0, i), x, y)) {
                int want = s_font_idx + (i == 0 ? -1 : 1);
                if (want < 0 || want >= READER_FONT_SIZES) {
                    return PANEL_ACT_IGNORE;
                }
                s_panel_font_idx = font_idx_to_code(want);
                return PANEL_ACT_FONT;
            }
        }
        if (ui_rect_contains(aa_seg_rect(0, 1), x, y)) {
            return PANEL_ACT_IGNORE;
        }
        for (int r = 1; r < 4; r++) {
            for (int i = 0; i < READER_TYPO_STEPS; i++) {
                if (ui_rect_contains(aa_seg_rect(r, i), x, y)) {
                    s_panel_typo_kind = r - 1;
                    s_panel_typo_idx = i;
                    return PANEL_ACT_TYPO;
                }
            }
        }
        if (ui_rect_contains(AA_FONTROW_RECT, x, y)) {
            return PANEL_ACT_FONT_PAGE;
        }
        if (ui_rect_contains(AA_WEIGHT_RECT, x, y)) {
            return ttf_font_active() ? PANEL_ACT_WEIGHT : PANEL_ACT_IGNORE;
        }
        if (ui_rect_contains(aa_cfg_rect(0), x, y)) {
            return PANEL_ACT_LAYOUT;
        }
        if (ui_rect_contains(aa_cfg_rect(1), x, y)) {
            return PANEL_ACT_TOUCHMAP;
        }
        if (ui_rect_contains(aa_cfg_rect(2), x, y)) {
            return PANEL_ACT_UNDERLINE;
        }
        if (ui_rect_contains(AA_DONE_RECT, x, y)) {
            return PANEL_ACT_AA;
        }
        return PANEL_ACT_IGNORE;
    }
    if (y < TB_BOT_Y) {
        return PANEL_ACT_BACK; /* cham vao trang sach = dong thanh cong cu */
    }
    if (ui_rect_contains(tb_tts_speed_rect(), x, y)) {
        return PANEL_ACT_TTS_SPEED;
    }
    if (ui_rect_contains(tb_tts_cfg_rect(), x, y)) {
        return PANEL_ACT_TTS_SETTINGS;
    }
    tb_item_t bbtns[4];
    int n_bbtns = tb_build_bot_btns(has_bookmark, bbtns);
    for (int i = 0; i < n_bbtns; i++) {
        if (ui_rect_contains(tb_even_rect(i, n_bbtns, TB_BTN_Y,
                                          FB_H - TB_BTN_Y),
                             x, y)) {
            return bbtns[i].act;
        }
    }
    return PANEL_ACT_IGNORE;
}

int reader_panel_font_index(void) {
    return s_panel_font_idx;
}
