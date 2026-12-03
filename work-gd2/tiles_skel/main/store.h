// store.h — Lưu trữ bền (NVS) cho GĐ3: vị trí đọc hiện tại + bookmark.
//
// Namespace NVS "gd3", khóa:
//   pos_path (str)  — đường dẫn đầy đủ của sách đang đọc dở;
//   pos_chap (i32)  — chỉ số chương 0-based (EPUB), -1 = dữ liệu cũ
//                     (offset toàn sách, chuyển đổi 1 lần) hoặc TXT;
//   pos_off  (u32)  — offset byte của ĐẦU TRANG hiện tại trong chương
//                     (hoặc trong file với TXT / dữ liệu cũ);
//   pos_font (u8)   — nấc cỡ chữ 0..2 khi lưu;
//   pos_page (i32)  — số trang (1-based) tại thời điểm lưu;
//   pos_total(i32)  — tổng số trang tại thời điểm lưu;
//   pos_pct  (u8)   — % tiến độ toàn sách 0..100 (cho tile Đọc tiếp/Thư viện);
//   bm_path  (str)  — đường dẫn sách của bookmark duy nhất;
//   bm_chap  (i32)  — chỉ số chương 0-based của bookmark (-1 = cũ/TXT);
//   bm_off   (u32)  — offset byte đầu trang của bookmark.
// Mọi thao tác ghi đều commit ngay (lật trang là sự kiện thưa, đổi lại
// tắt máy bất cứ lúc nào cũng không mất vị trí — đúng yêu cầu GĐ3:
// "lưu vị trí sau mỗi lần lật trang").
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define STORE_PATH_MAX 192

typedef struct {
    bool valid;
    char path[STORE_PATH_MAX];
    int chap;     // 0-based cho EPUB; -1 = du lieu cu / TXT
    uint32_t offset;
    int font_idx;
    int page;   // 1-based
    int total;
    int pct;    // 0..100 toan sach; -1 = chua luu (du lieu cu)
} store_position_t;

// nvs_flash_init (tự xóa + init lại nếu hết trang/phiên bản mới) +
// mở namespace. Gọi 1 lần lúc boot. Trả ESP_OK nếu sẵn sàng ghi/đọc;
// lỗi khác -> các hàm load trả false, save trả lỗi, firmware vẫn chạy.
esp_err_t store_init(void);
bool store_is_ready(void);

bool store_load_position(store_position_t *out);
esp_err_t store_save_position(const store_position_t *pos);

// Bookmark: đúng 1 bookmark cho 1 sách tại một thời điểm (theo thiết kế
// GĐ3-A). load trả true nếu bookmark đã lưu thuộc đúng `path`.
bool store_load_bookmark(const char *path, int *chap_out,
                         uint32_t *offset_out);
esp_err_t store_save_bookmark(const char *path, int chap, uint32_t offset);

/* --- Tuy chon doc sach (GĐ3-B2) --------------------------------------
 * Khoa:
 *   pf_font  (str)  — ten file font TTF da chon thu cong; CHUA CO khoa
 *                     = tu dong (font hop le dau tien trong Fonts);
 *                     chuoi rong "" = nguoi dung chon "Mac dinh may";
 *   pf_ul    (u8)   — gach chan tung dong trong trang doc (0 = tat,
 *                     mac dinh tat theo quyet dinh 6.8);
 *   pf_zones (blob) — ban do vung cham man hinh doc: STORE_ZONE_COUNT
 *                     byte hanh dong theo thu tu vung cua reader.h
 *                     (LEFT, RIGHT, CENTER, EDGE_LEFT, EDGE_RIGHT);
 *                     chua co khoa = preset Kindle.
 *   pf_mx    (u8)   — READER-TYPO: chi so nac le hai ben (bang le
 *                     ngang cua reader.h);
 *   pf_mt    (u8)   — chi so nac le tren cong them;
 *   pf_mb    (u8)   — chi so nac le duoi cong them;
 *   pf_ls    (u8)   — he so gian dong theo phan muoi (10..16);
 *   pf_lt    (u8)   — gian chu, px cong vao advance (0..3).
 * Nam khoa trinh bay la khoa RIENG moi: thieu khoa nao thi truong do
 * dung mac dinh (khop reader_layout_defaults cua reader.h: mx idx 3,
 * mt/mb idx 0, ls 10, lt 0); reader kep lai ve dai hop le khi ap.
 * layout_valid = true khi ca 5 khoa deu da tung luu.
 */
#define STORE_FONT_NAME_MAX 64
#define STORE_ZONE_COUNT 5

typedef struct {
    bool font_auto;
    char font_name[STORE_FONT_NAME_MAX];
    bool underline;
    uint8_t weight;  // độ đậm chữ TTF 0..3 (ttf_font.h)
    uint8_t zones[STORE_ZONE_COUNT];
    bool zones_valid;
    uint8_t lay_margin_x;
    uint8_t lay_margin_top;
    uint8_t lay_margin_bot;
    uint8_t lay_spacing;
    uint8_t lay_tracking;
    bool layout_valid;
} store_reader_prefs_t;

// Nap prefs; gia tri mac dinh (auto font, tat gach chan, zones_valid =
// false) khi chua tung luu. Tra false chi khi store chua san sang.
bool store_load_reader_prefs(store_reader_prefs_t *out);
esp_err_t store_save_reader_prefs(const store_reader_prefs_t *prefs);

/* --- Cai dat he thong (GĐ4) -------------------------------------------
 * Khoa (namespace "gd3"):
 *   st_scr  (u16) — phut idle toi TAT MAN HINH (0 = Tat tinh nang);
 *   st_lock (u16) — phut idle toi KHOA (0 = Tat);
 *   st_deep (u16) — phut idle toi NGU SAU (0 = Tat — cho phep theo
 *                   quyet dinh vong GĐ4, da log canh bao khi chon);
 *   st_wifi (u16) — phut idle toi tu tat WiFi (0 = Tat);
 *   st_bt   (u16) — phut idle toi tu tat Bluetooth (0 = Tat);
 *   st_fr   (u8)  — so luot lat trang giua 2 lan full refresh chong
 *                   bong ma (0 = Tat tu dong);
 *   st_tz   (i8)  — lech mui gio hien thi so voi UTC (-12..+14);
 *   st_ss   (u8)  — che do man hinh ngu (0=Bia sach, 1=Dong ho,
 *                   2=Anh /Screensavers);
 *   st_th2  (u8)  — kieu man chinh, gia tri tho ui.h UI_THEME_*
 *                   (UI_THEME_RANDOM = ngau nhien); st_th cu (7 = ngau
 *                   nhien) chi doc de chuyen.
 * Mac dinh dung thang da chot muc 6.2: 3 / 5 / 10 / 3 / 5 phut,
 * full refresh 10, mui gio +7, man hinh ngu 0 (Bia sach). Trang Cai
 * dat chi ghi cac NAC co san (phut: 0,1,2,3,5,10,15,30; fr:
 * 0,5,10,15,20,30); load tu NVS thi kep ve dai hop le de du lieu hong
 * khong lam sai thang idle. */
#define STORE_SCREENSAVER_COVER  0
#define STORE_SCREENSAVER_CLOCK  1
#define STORE_SCREENSAVER_IMAGES 2
#define STORE_SCREENSAVER_COUNT  3

typedef struct {
    uint16_t screen_off_min;
    uint16_t lock_min;
    uint16_t deep_sleep_min;
    uint16_t wifi_off_min;
    uint16_t bt_off_min;
    uint8_t full_refresh;
    int8_t tz_offset_h;
    uint8_t screensaver_mode;
    uint8_t ui_theme; /* st_th2: UI_THEME_*, UI_THEME_RANDOM = ngẫu nhiên mỗi lần mở máy */
} store_settings_t;

void store_settings_defaults(store_settings_t *out);

// Muc den nho cho lan bat sau (muc sang khi bat, do vang). Tra false neu
// chua tung luu — giu nguyen *level/*warmth cua nguoi goi.
bool store_load_light(int *level, int *warmth);
esp_err_t store_save_light(int level, int warmth);
// Nap settings; thieu khoa nao thi dung mac dinh cua khoa do.
// Tra false chi khi store chua san sang (out van duoc dien mac dinh).
bool store_load_settings(store_settings_t *out);
esp_err_t store_save_settings(const store_settings_t *settings);

/* Tab home đang mở (vỏ tab TAB-UI-SPEC): khóa "ui_tab" (u8) trong
 * cùng namespace "gd3". Load trả false khi chưa từng lưu — caller
 * dùng mặc định tab Đọc. Giá trị ngoài 0..3 bị kẹp về 0 khi load. */
bool store_load_home_tab(uint8_t *out);
esp_err_t store_save_home_tab(uint8_t tab);

/* --- Gan nut theo profile (GĐ4-B, muc 6.13) --------------------------
 * Khoa (namespace "gd3"):
 *   bt_prof (u8)   — profile dang dung: 0 = Combo 1 Tieu chuan,
 *                    1 = Combo 2 Doc mot tay, 2 = Combo 3 Den & man
 *                    hinh, 3 = Tuy chinh (thu tu khop btnmap.h);
 *   bt_map  (blob) — ban do tuy chinh: STORE_BTN_SLOT_COUNT byte hanh
 *                    dong (btn_action_t cua btnmap.h) theo thu tu o:
 *                    (VOL+, VOL-) x (ngan, dup, giu) — chi so o =
 *                    nut * 3 + kieu nhan, khop input_event_type_t
 *                    (NHAN_NGAN=0, NHAN_DUP=1, NHAN_GIU=2).
 *   bt_fmap (blob) — KEYS2: ban do phim cam ung mat truoc trong ngu
 *                    canh doc: STORE_FRONT_SLOT_COUNT byte btn_action_t
 *                    theo thu tu o (FRONT-L, FRONT-M, FRONT-R) x
 *                    (ngan, dup, giu).
 *   bt_fout (blob) — KEYS2: ban do phim truoc ngoai ngu canh doc:
 *                    STORE_FRONT_SLOT_COUNT byte front_out_action_t
 *                    (btnmap.h), cung thu tu o nhu bt_fmap.
 * Hai khoa bt_fmap/bt_fout la khoa MOI rieng: du lieu cu (bt_prof/
 * bt_map) doc/ghi y nguyen, nguoi dung da luu khong mat gi; thieu
 * khoa nao thi co *_valid tuong ung = false va main dung mac dinh
 * cua btnmap cho ban do do.
 * Mac dinh (chua tung luu): profile Combo 1; ban do tuy chinh chua
 * co -> valid = false, main tu dien ban sao Combo 1 lam hat giong
 * cho che do Tuy chinh (bang combo nam o btnmap, store khong biet). */
#define STORE_BTN_SLOT_COUNT 6
#define STORE_FRONT_SLOT_COUNT 9

typedef struct {
    uint8_t profile;
    uint8_t map[STORE_BTN_SLOT_COUNT];
    bool valid;  // false = chua tung luu (ca prof lan map)
    uint8_t front[STORE_FRONT_SLOT_COUNT];
    bool front_valid;      // false = chua co blob bt_fmap
    uint8_t front_out[STORE_FRONT_SLOT_COUNT];
    bool front_out_valid;  // false = chua co blob bt_fout
} store_button_cfg_t;

// Nap cau hinh nut; thieu khoa -> valid = false (profile/map giu 0).
// Tra false chi khi store chua san sang.
bool store_load_button_cfg(store_button_cfg_t *out);
esp_err_t store_save_button_cfg(const store_button_cfg_t *cfg);

/* --- Doc to TTS (khoa tts_v / tts_spd / tts_vol / tts_hl trong "gd3") - */
bool store_load_tts(char *voice_id, size_t voice_cap,
                    uint16_t *speed_x100, uint8_t *volume,
                    bool *highlight);
esp_err_t store_save_tts(const char *voice_id, uint16_t speed_x100,
                         uint8_t volume, bool highlight);

/* --- Sach mo gan day (LeafHome: hero + luoi sach gan day) ---------- */
#define STORE_RECENT_MAX 4

typedef struct {
    char path[STORE_PATH_MAX];
    char title[64];
    char author[48];
    int chap;
    uint32_t offset;
    int font_idx;
    int pct;
} store_recent_item_t;

void store_recent_update(const store_position_t *pos, const char *title,
                         const char *author, bool flush_nvs);
void store_recent_flush(void);
int store_recent_count(void);
bool store_recent_get(int idx, store_recent_item_t *out);
bool store_recent_find(const char *path, store_recent_item_t *out);

/* --- Dinh danh Portal theo ma may (hop dong 01/12) ------------------
 * Khoa (namespace "gd3"):
 *   pt_id  (str)  — 8 ky tu Crockford base32 (0-9 A-Z bo I L O U),
 *                   sinh ngau nhien lan dau bang esp_random();
 *   pt_key (blob) — 32 byte ngau nhien (gui dang 64 hex);
 *   pt_reg (u8)   — 1 = da POST /api/v1/device/register tra 200;
 *   pt_fw  (str)  — phien ban FW luc dang ky thanh cong gan nhat.
 * KHONG bao gio doi tru khi nguoi dung "Go lien ket" (store_reset_portal). */
#define STORE_PORTAL_ID_LEN 8
#define STORE_PORTAL_KEY_BYTES 32
#define STORE_PORTAL_FW_MAX 48

typedef struct {
    char id[STORE_PORTAL_ID_LEN + 1];
    uint8_t key[STORE_PORTAL_KEY_BYTES];
    bool registered;
    char fw[STORE_PORTAL_FW_MAX];
} store_portal_t;

bool store_load_or_init_portal(store_portal_t *out);
esp_err_t store_save_portal_reg(bool registered, const char *fw);
esp_err_t store_reset_portal(store_portal_t *out);
