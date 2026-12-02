// reader.h — Reader sách .txt (GĐ3-A) cho Metalio 4 Plus.
//
// Thiết kế (học cấu trúc reader của CrossPoint — phân trang bằng offset
// byte + bảng điểm bắt đầu trang; code viết mới cho stack hiện tại):
//   - Toàn bộ file được nạp vào PSRAM; một lượt quét phân trang lúc mở
//     sách dựng bảng offset đầu trang -> tổng số trang chính xác, lật
//     qua/lại O(1), % đọc = trang/tổng trang.
//   - Phân trang bằng metrics font thật (text_get_glyph/advance_x):
//     ngắt dòng theo từ, căn trái, có chống dòng cộc ở mức hợp lý
//     (không để 1 dòng lẻ của đoạn ở đáy trang — orphan — và không để
//     dòng cuối của đoạn rơi một mình sang trang sau — widow — khi
//     đoạn có >= 2 dòng ở trang hiện tại).
//   - Vùng chạm mặc định kiểu Kindle: 1/3 trái = trang trước, 1/3
//     phải = trang sau, 1/3 giữa = mở panel đọc.
//   - Chống bóng ma: đếm lượt lật trang; mỗi READER_FULL_REFRESH_EVERY
//     lượt thì lượt đó dùng full refresh (update toàn màn) thay vì
//     update vùng nội dung.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "fb.h"
#include "ui.h"  // ui_rect_t

// Cỡ chữ kiểu Kindle: số 1..READER_FONT_SIZES (Mike 02/12; trước là 3
// nấc Nhỏ/Vừa/Lớn). Giá trị "font_idx" đi ra ngoài reader (lưu NVS,
// sách gần đây, epub_open) là MÃ LƯU: READER_FONT_CODE_BASE + (cỡ-1).
// Mã cũ 0/1/2 (Nhỏ/Vừa/Lớn) vẫn đọc được -> cỡ 3/5/7, cùng kích thước.
#define READER_FONT_SIZES 14
#define READER_FONT_LEVELS READER_FONT_SIZES
#define READER_FONT_CODE_BASE 16
// Số lượt lật trang giữa hai lần full refresh tự động — MAC DINH;
// gia tri chay doi duoc tu Cai dat (GĐ4) qua
// reader_set_full_refresh_every(), 0 = tat tu dong.
#define READER_FULL_REFRESH_EVERY 10
#define READER_MAX_FILE_BYTES (8 * 1024 * 1024)

typedef enum {
    READER_ZONE_PREV = 0,
    READER_ZONE_NEXT,
    READER_ZONE_PANEL,
} reader_zone_t;

typedef enum {
    PANEL_ACT_NONE = 0,  // chạm ngoài các nút -> đóng panel
    PANEL_ACT_BACK,      // "Quay lại trang đọc" -> đóng panel
    PANEL_ACT_HOME,      // "Về màn hình chính"
    PANEL_ACT_BOOKMARK_SAVE,
    PANEL_ACT_BOOKMARK_GO,
    PANEL_ACT_BOOKMARK_DISABLED,  // bấm "Tới bookmark" khi chưa có bookmark
    PANEL_ACT_FULL_REFRESH,
    PANEL_ACT_FONT,  // nấc cỡ chữ ở reader_panel_font_index()
    PANEL_ACT_TOC,           // "Mục lục" (chỉ EPUB — GĐ3-B1)
    PANEL_ACT_TOC_DISABLED,  // bấm "Mục lục" khi sách không có mục lục
    PANEL_ACT_COVER,           // "Bìa sách" (chỉ EPUB — GĐ3-B1)
    PANEL_ACT_COVER_DISABLED,  // bấm "Bìa sách" khi sách không có bìa
    PANEL_ACT_FONT_PAGE,   // "Font: ..." -> trang chọn font (GĐ3-B2)
    PANEL_ACT_TOUCHMAP,    // "Vùng chạm" -> trang bản đồ vùng (GĐ3-B2)
    PANEL_ACT_LAYOUT,      // "Trình bày" -> trang lề/giãn dòng/giãn chữ
    PANEL_ACT_UNDERLINE,   // "Gạch chân dòng" -> lật tuỳ chọn (GĐ3-B2)
    PANEL_ACT_WEIGHT,      // "Đậm: N" o tam Aa -> vong do dam 0..3 (02/12)
    PANEL_ACT_AA,             // "Aa" / "Xong": bat/tat tam cai dat chu (01/12)
    PANEL_ACT_CHAPTER_PREV,   // "← Chương" o thanh duoi
    PANEL_ACT_CHAPTER_NEXT,   // "Chương →" o thanh duoi
    PANEL_ACT_IGNORE,         // cham trong thanh cong cu nhung ngoai nut -> giu
    PANEL_ACT_TYPO,           // nac Le/Gian dong/Gian chu o tam Aa: reader_panel_typo_apply()
    PANEL_ACT_TTS,            // "Nghe" o thanh tren (doc to trang hien tai)
    PANEL_ACT_TTS_SPEED,      // doi toc do 0.8..1.5 o thanh duoi
    PANEL_ACT_TTS_SETTINGS,   // "Giong & Tai >" o thanh duoi -> PAGE_TTS
} reader_panel_action_t;

bool reader_is_open(void);
// Mở sách .txt tại `path`; title == NULL -> tự rút từ tên file.
// start_offset: offset byte của đầu trang muốn vào (0 = từ đầu).
// font_idx: mã lưu cỡ chữ (xem READER_FONT_CODE_BASE; mã cũ 0..2 vẫn nhận). Lỗi -> trả mã, reader đóng.
esp_err_t reader_open(const char *path, const char *title,
                      uint32_t start_offset, int font_idx);
// Mở sách từ buffer văn bản CÓ SẴN trong PSRAM (đường EPUB GĐ3-B1):
// `owned_text` là buffer heap_caps (len+1 byte, owned_text[len] ==
// '\0') — reader NHẬN quyền sở hữu (giải phóng khi đóng sách, kể cả
// khi mở lỗi). `path` là định danh của sách (đường dẫn .epub) dùng
// cho store vị trí.
esp_err_t reader_open_buffer(const char *path, const char *title,
                             char *owned_text, size_t len,
                             uint32_t start_offset, int font_idx);

// Thong tin vi tri chuong cua sach EPUB de tinh % toan sach (theo byte)
// va hien thi chan trang "Ch.X/Y · Trang A / B". chapter_count == 0 -> TXT.
typedef struct {
    int chapter_idx;           // 0-based
    int chapter_count;         // > 0 cho EPUB theo chuong; 0 = TXT
    uint64_t chap_cum_bytes;   // tong byte XHTML cac chuong truoc
    uint32_t chap_bytes;       // kich thuoc XHTML chuong hien tai
    uint64_t book_total_bytes; // tong byte XHTML ca sach
} reader_book_pos_t;

// Mo 1 chuong EPUB tu buffer PSRAM: giu dem chong bong ma neu
// `preserve_turns` = true (lat trang qua bien chuong), hoac nhay thang
// toi trang cuoi chuong neu `to_last_page` = true (lat lui).
esp_err_t reader_open_chapter(const char *path, const char *title,
                              char *owned_text, size_t len,
                              uint32_t start_offset, int font_idx,
                              bool to_last_page, bool preserve_turns,
                              const reader_book_pos_t *bpos);
void reader_set_book_pos(const reader_book_pos_t *bpos);
void reader_mark_jump_full(void);
void reader_close(void);

// Tính năng phụ của sách đang mở (module epub đặt sau khi mở xong;
// mở .txt luôn đặt cả hai = false). Panel đọc hiện nút "Mục lục" /
// "Bìa sách" mờ khi tính năng không có.
void reader_set_book_features(bool has_toc, bool has_cover);
bool reader_has_toc(void);
bool reader_has_cover(void);

const char *reader_path(void);
const char *reader_title(void);
int reader_font_index(void);           // mã lưu của cỡ hiện tại
const char *reader_font_name(int idx); // "cỡ N" cho mã lưu idx
int reader_page_index(void);  // 0-based
int reader_total_pages(void);
uint32_t reader_page_offset(void);
int reader_percent(void);
// Phan so tien do doc theo OFFSET tren luong van ban (0.0-1.0).
double reader_fraction(void);

bool reader_next_page(void);  // false nếu đã ở trang cuối
bool reader_prev_page(void);  // false nếu đã ở trang đầu
bool reader_goto_page(int page);
bool reader_goto_offset(uint32_t offset);
// Truy cap read-only bo dem PSRAM cua sach dang mo cho TTS.
const char *reader_text_ptr(size_t *len_out);
const uint32_t *reader_page_offsets_ptr(int *total_out);
void reader_set_tts_playing(bool playing);
void reader_panel_set_tts_speed(uint16_t speed_x100);
/* To sang cau dang doc TTS (gach chan dam 3 px, mac dinh bat). */
void reader_set_tts_highlight(bool on);
bool reader_tts_highlight(void);
bool reader_tts_highlight_active(void);
void reader_set_tts_span(uint32_t start, uint32_t end);
/* Cap nhat vung gach chan TTS tren `fb` cho cau hien tai (xoa cau cu,
 * ve cau moi) va tra hinh chu nhat can lam moi qua `dirty_out`. */
bool reader_update_tts_highlight(fb_t *fb, ui_rect_t *dirty_out);
// Đổi cỡ chữ: phân trang lại toàn bộ, giữ vị trí theo offset byte.
esp_err_t reader_set_font(int font_idx);
// Lượt lật/goto gần nhất có phải dùng full refresh không.
bool reader_last_turn_full(void);
// Khoảng full refresh tự động đang áp dụng (lượt lật; 0 = tắt). Đặt
// từ Cài đặt GĐ4; đếm lượt hiện tại được giữ nguyên khi đổi khoảng.
void reader_set_full_refresh_every(int turns);
int reader_full_refresh_every(void);
// Vùng UI cập nhật khi lật trang thường (trừ tiêu đề sách ở đầu trang).
ui_rect_t reader_content_rect(void);

reader_zone_t reader_hit_zone(int x, int y);

/* --- Font động (GĐ3-B2) ----------------------------------------------
 * Nguồn font thực tế do ttf_font quyết (TTF từ /sdcard/Fonts hoặc
 * font nội tại); reader chỉ đổi qua các hàm này. */
// Phân trang lại giữ vị trí theo offset sau khi NGUỒN font đổi (chọn
// TTF khác / về mặc định máy) — cùng ngữ nghĩa giữ vị trí như đổi cỡ.
esp_err_t reader_on_font_changed(void);
// Nhãn font đang dùng để hiện ở panel: tên file TTF hoặc "Mặc định máy".
const char *reader_active_font_label(void);

/* --- Gạch chân từng dòng (6.8 — tuỳ chọn, mặc định TẮT) -------------- */
void reader_set_underline(bool on);
bool reader_underline(void);

/* --- Trình bày trang đọc (READER-TYPO) --------------------------------
 * Bốn thông số Mike yêu cầu 30/11 (trước đây cứng trong code):
 *   margin_x_idx  — lề trái = lề phải (đối xứng), nấc px trong bảng
 *                   READER_MARGIN_X_STEPS; mặc định = 40 px (hiện trạng
 *                   cũ R_MARGIN_X).
 *   margin_top_idx / margin_bot_idx — khoảng trống CỘNG THÊM trên
 *                   dòng đầu / dưới dòng cuối (nấc READER_MARGIN_V_STEPS;
 *                   mặc định 0 = hiện trạng; cộng thêm thay vì tuyệt đối
 *                   để chữ không bao giờ đè lên tiêu đề/chân trang).
 *   line_spacing  — hệ số giãn dòng theo phần mười (10..16 = ×1,0..×1,6),
 *                   nhân vào advance_y của font; mặc định 10 (hiện trạng).
 *                   Mẫu bảng hệ số học từ CrossPoint (MIT): họ dùng
 *                   {1,0 1,1 1,2 1,3 1,45 1,6 1,75}, ở đây nấc đều 0,1
 *                   tới 1,6 cho dễ đoán.
 *   tracking      — giãn chữ: số px cộng vào advance của MỌI glyph
 *                   (0..3, mặc định 0); đo (parse_line) và vẽ
 *                   (text_draw_tracked) dùng cùng một giá trị.
 * Mọi thay đổi đều đi qua CẢ phân trang lẫn vẽ; đổi thông số khi sách
 * đang mở = phân trang lại giữ nguyên offset byte đang đọc (cùng cơ
 * chế repaginate_keep của đổi cỡ chữ). */
#define READER_MARGIN_X_STEPS_N 7
#define READER_MARGIN_V_STEPS_N 5
#define READER_LINE_SPACING_MIN 10
#define READER_LINE_SPACING_MAX 16
#define READER_TRACKING_MAX 3

typedef struct {
    uint8_t margin_x_idx;
    uint8_t margin_top_idx;
    uint8_t margin_bot_idx;
    uint8_t line_spacing;  // phần mười: 10 = ×1,0
    uint8_t tracking;      // px cộng vào mỗi advance
} reader_layout_t;

typedef enum {
    RL_MARGIN_X = 0,
    RL_MARGIN_TOP,
    RL_MARGIN_BOT,
    RL_LINE_SPACING,
    RL_TRACKING,
    RL_FIELD_COUNT
} reader_layout_field_t;

// Điền bộ thông số mặc định (= trải nghiệm trước READER-TYPO).
void reader_layout_defaults(reader_layout_t *out);
void reader_layout_get(reader_layout_t *out);
// Kẹp giá trị về khoảng hợp lệ, lưu làm thông số chạy; sách đang mở
// thì phân trang lại giữ vị trí theo offset. Trả ESP_OK kể cả khi
// không có gì thay đổi.
esp_err_t reader_apply_layout(const reader_layout_t *layout);
// Số nấc của một trường + nhãn giá trị hiện tại (cho trang Trình bày).
int reader_layout_field_steps(reader_layout_field_t field);
void reader_layout_field_value_str(reader_layout_field_t field,
                                   const reader_layout_t *layout,
                                   char *out, size_t n);
const char *reader_layout_field_name(reader_layout_field_t field);
// Ba nấc kiểu Kindle (Hẹp/Vừa/Rộng) cho Lề, Giãn dòng, Giãn chữ — tấm Aa
// (Mike 01/12). Trang Trình bày vẫn chỉnh tinh từng px.
typedef enum { RT_MARGIN = 0, RT_LINE, RT_TRACK, RT_COUNT } reader_typo_kind_t;
#define READER_TYPO_STEPS 3
// Nấc 0..2 mà bố cục hiện tại khớp, -1 nếu đang ở giá trị tự chỉnh.
int reader_typo_preset(reader_typo_kind_t kind);
// Ghi nấc vừa chạm ở tấm Aa vào *layout (sau đó gọi reader_apply_layout).
void reader_panel_typo_apply(reader_layout_t *layout);
// Quay vòng một trường sang nấc kế (dir>0) / nấc trước (dir<0).
void reader_layout_cycle(reader_layout_t *layout,
                         reader_layout_field_t field, int dir);

/* --- Vùng chạm tự gán (6.11 — CHỈ áp dụng trong màn hình đọc) --------
 * Hình học: hai dải cạnh = 8% bề rộng mỗi bên; phần còn lại chia ba
 * (trái/giữa/phải) như vùng Kindle cũ. Dải cạnh được gán hành động
 * thì thắng; dải cạnh "Không gán" thì XUYÊN QUA xuống vùng ba phần
 * bên dưới (đúng preset Kindle: cạnh không gán = hành vi cũ nguyên
 * vẹn). Thứ tự vùng khớp blob prefs của store (LEFT, RIGHT, CENTER,
 * EDGE_LEFT, EDGE_RIGHT). */
typedef enum {
    RZ_LEFT = 0,
    RZ_RIGHT,
    RZ_CENTER,
    RZ_EDGE_LEFT,
    RZ_EDGE_RIGHT,
    RZ_COUNT
} reader_zone_id_t;

typedef enum {
    TACT_NONE = 0,
    TACT_PREV_PAGE,
    TACT_NEXT_PAGE,
    TACT_PREV_CHAPTER,
    TACT_NEXT_CHAPTER,
    TACT_PANEL,
    TACT_BOOKMARK,
    TACT_FULL_REFRESH,
    TACT_HOME,
    TACT_LIGHT,
    TACT_COUNT
} reader_touch_action_t;

#define READER_PRESET_CUSTOM 0
#define READER_PRESET_KINDLE 1
#define READER_PRESET_NEO 2

reader_touch_action_t reader_hit_action(int x, int y);
// Vùng hiệu dụng tại điểm chạm (cạnh nếu trong dải cạnh, else vùng ba
// phần) — phục vụ log + trang sơ đồ.
reader_zone_id_t reader_zone_id_at(int x, int y);
reader_touch_action_t reader_zone_get(reader_zone_id_t zone);
void reader_zone_set(reader_zone_id_t zone, reader_touch_action_t act);
void reader_zone_apply_preset(int preset);  // KINDLE / NEO
int reader_zone_detect_preset(void);        // CUSTOM / KINDLE / NEO
const char *reader_touch_action_name(reader_touch_action_t act);
const char *reader_zone_name(reader_zone_id_t zone);

/* --- Chuong cho sach TXT (GĐ3-B2) -------------------------------------
 * Quét lười lần đầu: dòng bắt đầu bằng "Chương" / "Chapter" / "Hồi "
 * (sau khoảng trắng đầu dòng) là đầu chương. Không thấy chương nào:
 * nhảy ±5% độ dài sách. Trả chỉ số chương mới (hoặc 0 cho đường 5%),
 * -1 nếu không nhảy (ở biên / sách chưa mở). */
int reader_txt_chapter_step(int dir);
int reader_txt_chapter_count(void);  // -1 = chưa quét

void reader_render(fb_t *fb);
void reader_render_panel(fb_t *fb, bool has_bookmark);
// Bookmark cua sach dang mo (de ve dai bookmark tren trang/thanh cong cu).
// chap: 0-based cho EPUB, -1 cho TXT.
void reader_set_bookmark_hint(bool has, int chap, uint32_t off);
bool reader_page_has_bookmark(void);
// Tam "Aa" cua thanh cong cu doc: tat khi mo thanh cong cu tu trang doc.
void reader_panel_set_aa(bool on);
bool reader_panel_aa(void);
reader_panel_action_t reader_panel_hit(int x, int y, bool has_bookmark);
int reader_panel_font_index(void);
