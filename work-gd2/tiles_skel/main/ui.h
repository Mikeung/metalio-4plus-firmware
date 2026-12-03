// ui.h — Khung giao diện tiles cho Metalio E-Ink 4 Plus.
//
// Thiết kế đã chốt (KE-HOACH-DU-AN.md mục 6.1–6.4 + TAB-UI-SPEC.md,
// Mike duyệt Phương án A ngày 28/11/2026):
//   - màn hình chính dạng TAB + tile đa kích thước kiểu Lumia: 4 tab
//     theo việc — Đọc / Truyền sách / Thiết bị / Cài đặt; lưới 4 cột
//     unit 150x150, gap 12; tile 1x1/2x1/1x2/2x2/4x1/hero 4x2; vỏ:
//     thanh trạng thái 62px -> dải tab 76px -> lưới -> chân trang;
//   - điều hướng CHỈ bằng chạm + nút bấm, không cử chỉ vuốt: chuyển
//     tab bằng chạm dải tab hoặc đúp VOL+/VOL−; trang sâu quay về
//     đúng tab gốc qua origin_tab;
//   - panel Đèn kiểu Kindle: 2 thanh trượt độ sáng + độ vàng, chỉnh bằng
//     chạm trên thang hoặc nút − / +, máy nhớ trạng thái.
// Không gian tọa độ: UI logic 684x1216 (màn native 1216x684 xoay 90°).
//
// Bố cục trang chính (TAB-UI-SPEC mục 2.1):
//   - thanh trạng thái 0..62 (giờ RTC + ngày + trạng thái WiFi/BT +
//     % pin gauge — thật từ GĐ4, main nạp qua ui_state);
//   - dải tab 70..146, vạch chia 154;
//   - vùng lưới tile 170..1130 (6 hàng unit);
//   - chân trang gợi ý thao tác, vạch chia 1146.
#pragma once

#include <stdbool.h>

#include "fb.h"

#define UI_LEVEL_MAX 24  // số nấc đèn kiểu Kindle (0..24)
#define UI_HOME_RECENT_MAX 3  // luoi sach gan day tren tab Doc (LeafHome)

typedef struct {
    int x, y, w, h;
} ui_rect_t;

typedef enum {
    TILE_NONE = -1,
    TILE_CONTINUE = 0,  // Đọc tiếp
    TILE_LIBRARY,       // Thư viện
    TILE_TRANSFER,      // Truyền file
    TILE_LIGHT,         // Đèn
    TILE_WIFI,          // WiFi
    TILE_BLUETOOTH,     // Bluetooth
    TILE_SETTINGS,      // Cài đặt
    TILE_COUNT
} tile_id_t;

/* Tab của vỏ home (TAB-UI-SPEC Phương án A — thứ tự cố định). */
typedef enum {
    TAB_DOC = 0,      // Đọc
    TAB_TRUYEN,       // Truyền sách
    TAB_THIETBI,      // Thiết bị
    TAB_CAI_DAT,      // Cài đặt
    TAB_COUNT
} home_tab_t;

/* Hành động đặc biệt mà ui_handle_tap nhờ main thực thi (ui.c thuần
 * C, không gọi phần cứng/dịch vụ): main kiểm tra ui_state.home_action
 * ngay sau ui_handle_tap và tự xử lý + vẽ lại. */
typedef enum {
    HOME_ACT_NONE = 0,
    HOME_ACT_TAB_SWITCHED,  // vừa chuyển tab: main vẽ lại toàn trang
    HOME_ACT_USB_SESSION,   // tile USB: main chạy start_usb_session()
    HOME_ACT_BRIGHT_UP,     // nút [+] trên tile Đèn (tab Thiết bị)
    HOME_ACT_BRIGHT_DOWN,   // nút [−] trên tile Đèn (tab Thiết bị)
    HOME_ACT_TILE_WIFI,     // chạm ô WiFi: 1 chạm bật/tắt, 2 chạm mở PAGE_WIFI
    HOME_ACT_TILE_BT,       // chạm ô Bluetooth: 1 chạm bật/tắt, 2 chạm mở PAGE_BLUETOOTH
    HOME_ACT_TILE_LIGHT,    // chạm ô Đèn: 1 chạm bật/tắt, 2 chạm mở PAGE_LIGHT
    HOME_ACT_OPEN_RECENT,   // cham 1 o sach trong luoi Sach mo gan day (tab Doc)
    HOME_ACT_CYCLE_SLEEPSCR, // cham o Man hinh ngu tren tab Cai dat: doi che do
    HOME_ACT_CYCLE_KBLANG,   // cham o Ban phim tren tab Cai dat: doi EN/Telex/VNI
    HOME_ACT_CYCLE_THEME,    // cham o Giao dien tren tab Cai dat: doi kieu man chinh
} home_act_t;

typedef struct {
    char title[64];
    int pct;       // -1 = chua doc, 0..100
    bool is_epub;
    bool valid;
} ui_recent_book_t;

typedef enum {
    PAGE_HOME = 0,
    PAGE_LIGHT,
    PAGE_PLACEHOLDER,  // trang tam cho cac tile chua co chuc nang that
    // Các trang GĐ3-A dưới đây do module library/reader vẽ và xử lý
    // chạm riêng (ui_render/ui_handle_tap của khung này không quản):
    PAGE_LIBRARY,    // danh sách sách (library.c)
    PAGE_READER,     // trang đọc .txt (reader.c)
    PAGE_PANEL,      // panel đọc (reader.c)
    PAGE_EPUB_NOTE,  // thông báo EPUB chưa hỗ trợ (library.c)
    PAGE_TOC,        // mục lục EPUB (epub.c — GĐ3-B1)
    PAGE_COVER,      // bìa sách EPUB toàn màn (epub.c — GĐ3-B1)
    PAGE_FONT,       // chọn font đọc: TTF từ thẻ / mặc định máy (GĐ3-B2)
    PAGE_TOUCHMAP,   // bản đồ vùng chạm màn hình đọc (GĐ3-B2)
    PAGE_LAYOUT,     // trình bày trang đọc: lề/giãn dòng/giãn chữ
                     // (readcfg.c — READER-TYPO)
    // Các trang GĐ4 dưới đây do settings_ui/transfer vẽ + xử lý chạm
    // riêng (như các trang GĐ3):
    PAGE_SETTINGS,      // Cài đặt thật (settings_ui.c)
    PAGE_ABOUT,         // Thông tin máy (settings_ui.c)
    PAGE_BUTTONS,       // gán nút theo profile (btnui.c — GĐ4-B)
    PAGE_TRANSFER,      // chọn phương thức truyền file (transfer.c)
    PAGE_TRANSFER_USB,  // phiên USB MSC đang chạy / lỗi (transfer.c)
    PAGE_TRANSFER_NET,  // ĐÃ BỎ theo 6.17 (email-to-device huỷ, thay
                        // bằng PAGE_PORTAL) — giữ mục enum để không
                        // đổi số thứ tự các trang sau
    PAGE_WIFI,          // WiFi thật (wifiui.c — GĐ5-A/C)
    PAGE_TRANSFER_WIFI, // máy chủ chép sách qua WiFi (transfer.c + webfile.c — GĐ5-B)
    PAGE_OTA,           // cập nhật firmware qua WiFi (otaupd.c — GĐ5-B)
    PAGE_BLUETOOTH,     // Bluetooth LE thật (btui.c — GĐ5-C)
    PAGE_KEYBOARD,      // bàn phím chạm dùng chung (keyboard.c — GĐ5-C)
    PAGE_PORTAL,        // Web Portal đẩy sách (portal_client.c — GĐ5-D)
    PAGE_TRANSFER_PHONE, // Kết nối với điện thoại — SoftAP (transfer.c
                         // + phonelink.c — 6.18)
    PAGE_CLOUD,          // Đồng bộ Cloud — OneDrive mirror (mirror.c
                         // + onedrive.c — GĐ5-E/6.16). Them CUOI enum
                         // de khong doi so thu tu cac trang cu.
    PAGE_TTS,            // Cài đặt & tải giọng đọc to offline (tts_ui.c)
    PAGE_DATETIME,       // Ngày giờ & múi giờ (settings_ui.c)
} page_t;

typedef enum {
    LIGHT_HIT_NONE = 0,
    LIGHT_HIT_BACK,
    LIGHT_HIT_BRIGHT_MINUS,
    LIGHT_HIT_BRIGHT_PLUS,
    LIGHT_HIT_BRIGHT_TRACK,
    LIGHT_HIT_WARM_MINUS,
    LIGHT_HIT_WARM_PLUS,
    LIGHT_HIT_WARM_TRACK,
} light_hit_t;

typedef struct {
    page_t page;
    int brightness;  // 0..UI_LEVEL_MAX
    int warmth;      // 0..UI_LEVEL_MAX
    // Trạng thái hiển thị MẪU trên tile (chưa nối radio thật — GĐ4 se
    // thay bằng trạng thái radio thật). Vòng tích hợp GĐ2: chạm tile
    // WiFi/Bluetooth mở trang placeholder như mọi tile khác (không còn
    // lật dòng trạng thái như vòng khung), hai cờ này giữ để GĐ4 dùng.
    bool wifi_on;
    bool bt_on;
    // Tile đang mở ở PAGE_PLACEHOLDER (tiêu đề trang lấy theo tile này).
    tile_id_t placeholder_tile;
    // Tile đang được chọn bằng nút VOL+/VOL− ở trang chính:
    // -1 = chưa chọn tile nào, 0..TILE_COUNT-1 = tile_id_t.
    int highlight;
    // Tile "Đọc tiếp" (GĐ3-A): sách đang đọc dở thật, do main nạp từ
    // NVS (store) và cập nhật sau mỗi lần lưu vị trí. continue_pct < 0
    // = chưa có sách nào đang đọc.
    char continue_title[64];
    int continue_pct;
    // Tac gia + dong phu duoi ten sach o the Doc tiep ("Chương 3 / 552").
    char continue_author[48];
    char continue_sub[48];
    // Toi da 3 cuon trong luoi "Sach mo gan day" kieu LeafHome (tab Doc).
    ui_recent_book_t recent[UI_HOME_RECENT_MAX];
    int home_recent_idx;  // 0..UI_HOME_RECENT_MAX-1 khi HOME_ACT_OPEN_RECENT
    // Thanh trạng thái (GĐ4): giờ hiển thị "HH:MM" từ RTC PCF8563 +
    // offset múi giờ, và % pin từ gauge BQ27220 — main làm mới hai
    // trường này trước mỗi lần vẽ trang chính. battery_pct < 0 =
    // chưa đọc được (hiện "Pin --").
    char clock_str[8];
    /* Ngay dang "T6 27/11" ve canh gio tren thanh trang thai; chuoi
     * rong = chua doc duoc RTC (khong ve). */
    char date_str[20];
    int battery_pct;
    // --- Vỏ home dạng tab (TAB-UI-SPEC Phương án A) ---
    // Tab đang hiện khi page == PAGE_HOME; origin_tab = tab đã sinh
    // ra trang sâu hiện tại (Back về PAGE_HOME thì active_tab vẫn là
    // tab này vì active_tab chỉ đổi khi đang ở home).
    int active_tab;   // home_tab_t
    int origin_tab;   // home_tab_t
    // Highlight (theo thứ tự đọc trong tab) nhớ riêng từng tab;
    // `highlight` ở trên là highlight của tab đang hiện.
    int tab_highlight[TAB_COUNT];
    // Hành động đặc biệt chờ main thực thi (xem home_act_t).
    home_act_t home_action;
    // Dữ liệu trạng thái cho tile — main nạp trong refresh_status_fields
    // (ui.c thuần C nên không tự gọi wifi/portal/reader):
    bool book_open;      // reader đang mở sách (cổng tile Đánh dấu/Mục lục)
    int book_count;      // số sách thư viện đã quét; <= 0 = chưa quét
    bool webfile_on;     // máy chủ chép sách đang chạy
    char wifi_ssid[40];  // SSID đang nối; "" = chưa nối
    char wifi_line[64];  // "SSID · IP · RSSI" hoặc "Đang tắt"
    char webfile_line[72];
    char portal_line[72];
    char phone_line[64];
    char cloud_line[72];
    char idle_line[72];  // tóm tắt thang idle cho tile Tự tắt & khóa
    char about_line[80]; // "FW x · Mã máy ..." cho tile Thông tin
    char sleepscr_line[40]; // che do man hinh ngu cho tile Man hinh ngu
    char bt_line[48];       // trang thai Bluetooth 1 dong cho tab Thiet bi
    char kblang_line[24];   // kieu go ban phim ("EN" / "Telex" / "VNI")
    char tz_line[16];       // mui gio ("UTC+7")
    char theme_line[32];    // kieu giao dien dang chon ("Kindle", "Ngẫu nhiên · Tối")
} ui_state_t;

void ui_state_init(ui_state_t *st);

/* Kiểu màn chính (Mike 03/12): đổi thanh trạng thái, tab Đọc, thanh đáy.
 * UI_THEME_RANDOM chỉ là giá trị cài đặt — main bốc một kiểu thật lúc
 * khởi động rồi gọi ui_set_theme với kiểu đó. */
enum {
    UI_THEME_TENOR = 0,
    UI_THEME_KINDLE,
    UI_THEME_CROSSPOINT,
    UI_THEME_GALLERY,
    UI_THEME_DARK,
    UI_THEME_PALM,
    UI_THEME_BLACKBERRY,
    /* 03/12 kiểu hub (không thanh đáy, trang chính tự dẫn sang các mục): */
    UI_THEME_LIST,   /* Danh sách: chữ to, không icon (kiểu điện thoại tối giản) */
    UI_THEME_PLAYER, /* Máy nhạc: thẻ đang đọc + danh sách đi sâu có › */
    UI_THEME_CLOCK,  /* Đồng hồ: số giờ lớn + 4 công tắc + 4 nút tròn */
    UI_THEME_NEWS,   /* Nhật báo: tên báo, tít có chân, tin vắn, mục lục */
    UI_THEME_TERM,   /* Terminal: nền đen, chữ đơn cách, dòng lệnh */
    UI_THEME_COUNT,
    UI_THEME_RANDOM = UI_THEME_COUNT,
};
void ui_set_theme(int theme);
int ui_get_theme(void);
/* Kiểu đang dùng không có thanh đáy (trang chính là hub). */
bool ui_theme_is_hub(void);
const char *ui_theme_name(int theme); /* 0..UI_THEME_RANDOM */

bool ui_rect_contains(ui_rect_t r, int x, int y);

// --- Trang chính (vỏ tab) ---
// Tile được đánh số theo thứ tự đọc (trái->phải, trên->dưới) TRONG
// từng tab: idx 0..ui_home_tile_count(tab)-1. Hình chữ nhật hit-test
// của tile == đúng hình chữ nhật đã vẽ (cùng một hàm sinh rect).
int ui_home_tile_count(int tab);
ui_rect_t ui_home_tile_rect(int tab, int idx);
const char *ui_home_tile_label(int tab, int idx);
// Hit dải tab: trả home_tab_t hoặc -1. Hit tile: trả idx hoặc -1.
int ui_home_hit_tab(int x, int y);
int ui_home_hit_tile(int tab, int x, int y);
// Hình chữ nhật của tile Đèn nhanh (tab Thiết bị) — main dùng để
// present từng phần sau khi bấm [−]/[+] trên tile.
ui_rect_t ui_home_lightbar_rect(void);
void ui_render_home(fb_t *fb, const ui_state_t *st);

// --- Trang đèn ---
ui_rect_t ui_light_region(light_hit_t hit);          // vùng hình học của một hit
light_hit_t ui_light_hit(int x, int y);
int ui_light_track_level(int slider, int x);         // slider: 0 = sáng, 1 = vàng
// Vùng vẽ lại khi một slider đổi mức: gồm dòng nhãn + giá trị (phải) và
// hàng điều khiển của slider đó, x chạy hết bề ngang cho chắc.
ui_rect_t ui_light_slider_rect(int slider);          // slider: 0 = sáng, 1 = vàng
void ui_render_light(fb_t *fb, const ui_state_t *st);

// --- Chung ---
// Vùng nút Back dùng chung cho trang đèn + trang placeholder (góc trên-trái).
ui_rect_t ui_back_rect(void);
// Nhãn hiển thị của tile (cho log + tiêu đề trang placeholder).
const char *ui_tile_label(tile_id_t id);
void ui_render(fb_t *fb, const ui_state_t *st);
// Xử lý 1 điểm chạm theo trang hiện tại. Trả true nếu trạng thái thay đổi
// (cần vẽ lại). Chỉ quản trang chính / đèn / placeholder — các trang
// GĐ3 (thư viện/đọc/panel) do main điều phối riêng. Điều hướng:
//   trang chính: chạm dải tab -> chuyển tab (home_action =
//     HOME_ACT_TAB_SWITCHED); chạm tile -> mở trang đích của tile
//     (ghi origin_tab = tab hiện tại), riêng tile USB và nút [−]/[+]
//     trên tile Đèn nhanh chỉ đặt home_action nhờ main thực thi;
//     Đọc tiếp -> PAGE_READER (main mở sách đã lưu, không có thì tự
//     hạ xuống PAGE_LIBRARY);
//   trang đèn: chạm "<-" -> về trang chính, chạm thang/nút − + -> đổi
//     mức đèn;
//   trang placeholder: chạm nút Back -> về trang chính.
bool ui_handle_tap(ui_state_t *st, int x, int y);

// --- Ham ve dung chung (phong cach LeafHome / Kindle, dung cho cac tab va trang con) ---
#define UI_MARGIN       24
#define UI_CONTENT_W    (FB_W - 2 * UI_MARGIN)
#define UI_SUB_DIVIDER_Y 114
#define UI_CARD_R       12

// Thanh tieu de trang con: xoa nen trang, ve "<-" o goc trai, tieu de lon,
// chuoi trang thai tuy chon ben phai (right_text co the NULL) va vach chia manh.
void ui_draw_header(fb_t *fb, const char *title, const char *right_text);

// Tieu de nhom chu hoa nho (giong "DANG DOC GAN DAY"), tuy chon chu ben phai.
void ui_draw_section(fb_t *fb, int x, int y, int w, const char *title,
                     const char *right_text);

// The/hang bo goc vien manh (2 px); highlighted = vien trong 4 px; dark = nen den.
void ui_draw_card_box(fb_t *fb, ui_rect_t r, bool highlighted, bool dark);

// Nut bo tron dang pill: active_dark = nen den chu trang; nguoc lai nen trang vien manh.
void ui_draw_pill(fb_t *fb, ui_rect_t r, const char *label, bool active_dark,
                  bool dimmed);

// Cong tac bat/tat dang nut bo tron ben phai (khuyen nghi w >= 104, h = 44..48).
void ui_draw_toggle_pill(fb_t *fb, ui_rect_t r, bool on);

// Hang danh sach cai dat: tieu de dam ben trai, chu phu ngan 1 dong ben duoi,
// tuy chon nhan/gia tri ben phai (vi du ">", "Combo 1 >", "3 phut").
void ui_draw_row(fb_t *fb, ui_rect_t r, const char *title, const char *sub,
                 const char *right_text, bool highlighted, bool dark);

// Hang danh sach co cong tac bat/tat bo tron ben phai.
void ui_draw_toggle_row(fb_t *fb, ui_rect_t r, const char *title,
                        const char *sub, bool on, bool highlighted);

// Thanh tien do (dung chung cho the doc tiep, OTA, tai du lieu).
void ui_draw_progress_bar(fb_t *fb, int x, int y, int w, int h, int pct);

/* Ve bia sach dang doc vao o (the Doc tiep, 01/12 kieu LeafHome/Kindle).
 * ui.c khong phu thuoc epub: main gan ham ve; tra false = khong co bia. */
typedef bool (*ui_cover_painter_t)(fb_t *fb, ui_rect_t box);
void ui_set_cover_painter(ui_cover_painter_t fn);
typedef bool (*ui_recent_cover_painter_t)(fb_t *fb, int slot_idx, ui_rect_t box);
void ui_set_recent_cover_painter(ui_recent_cover_painter_t fn);


