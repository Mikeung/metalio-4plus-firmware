// ui.c — xem ui.h. Thuần C (chỉ phụ thuộc fb/text/fonts), chạy được trên
// host (tools/preview) và trên máy (backend stub / epd về sau).
#include "ui.h"
#include "icons_gen.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fonts.h"
#include "text.h"

// ---------------------------------------------------------------- bố cục
#define MARGIN 24
#define CONTENT_W (FB_W - 2 * MARGIN)  // 636

// Vỏ tab (TAB-UI-SPEC mục 2.1/2.2): trạng thái 0..62, dải tab
// 70..146 (vạch chia 154), lưới từ y=170, chân trang vạch chia 1146.
#define STATUS_DIVIDER_Y 62
/* Nae 30/11: Mike "chuyển tab xuống dưới, cho nổi lên" — dải tab thành
 * thanh đáy (dock) nền xám nhạt, tab đang chọn là thẻ trắng nổi có bóng;
 * lưới ô dịch lên sát thanh trạng thái, bỏ dòng gợi ý chân trang (đã có
 * ô "Hướng dẫn nhanh"). Ý lấy từ dpReader/LeafHome, mã tự viết. */
#define DOCK_Y 1062
#define DOCK_H (FB_H - DOCK_Y)
#define DOCK_BG 14
#define SHADOW_GRAY 9
#define SHADOW_OFF 5
#define CARD_R 14
#define GRID_X0 MARGIN
#define GRID_Y0 80
#define UNIT 150
#define GAP 12
#define COL_X(c) (GRID_X0 + (c) * (UNIT + GAP))  // 24/186/348/510
#define ROW_Y(r) (GRID_Y0 + (r) * (UNIT + GAP))  // 80/242/404/566/728/890 -> đáy 1040
#define TILE_PX(c) ((c) * UNIT + ((c) - 1) * GAP)

#define FOOTER_DIV_Y 1146
#define FOOTER_TOP 1150

// Trang đèn
#define BACK_RECT ((ui_rect_t){0, 12, 190, 92})
#define SLIDER_CARD_Y(i) (174 + (i) * 196)
#define SLIDER_CARD_H 176
#define SLIDER_LABEL_TOP(i) (SLIDER_CARD_Y(i) + 18)
#define SLIDER_CTRL_Y(i) (SLIDER_CARD_Y(i) + 74)
#define BTN_SIZE 76
#define TRACK_H 16

void ui_state_init(ui_state_t *st) {
    st->page = PAGE_HOME;
    st->brightness = 14;
    st->warmth = 9;
    st->wifi_on = false;
    st->bt_on = false;
    st->placeholder_tile = TILE_NONE;
    st->highlight = -1;
    st->continue_title[0] = '\0';
    st->continue_pct = -1;
    st->continue_author[0] = '\0';
    st->continue_sub[0] = '\0';
    memset(st->recent, 0, sizeof(st->recent));
    st->home_recent_idx = -1;
    snprintf(st->clock_str, sizeof(st->clock_str), "--:--");
    st->date_str[0] = '\0';
    st->battery_pct = -1;
    st->active_tab = TAB_DOC;
    st->origin_tab = TAB_DOC;
    for (int t = 0; t < TAB_COUNT; t++) {
        st->tab_highlight[t] = -1;
    }
    st->home_action = HOME_ACT_NONE;
    st->book_open = false;
    st->book_count = 0;
    st->webfile_on = false;
    st->wifi_ssid[0] = '\0';
    st->wifi_line[0] = '\0';
    st->webfile_line[0] = '\0';
    st->portal_line[0] = '\0';
    st->phone_line[0] = '\0';
    st->cloud_line[0] = '\0';
    st->idle_line[0] = '\0';
    st->about_line[0] = '\0';
    st->sleepscr_line[0] = '\0';
    st->bt_line[0] = '\0';
    st->kblang_line[0] = '\0';
    st->tz_line[0] = '\0';
    st->theme_line[0] = '\0';
}

ui_rect_t ui_back_rect(void) {
    return BACK_RECT;
}

bool ui_rect_contains(ui_rect_t r, int x, int y) {
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

// ------------------------------------------------------- bảng tile home
// Mô hình dữ liệu theo TAB-UI-SPEC mục 5.2: mỗi tile là 1 descriptor
// {id, tab, cột, hàng, số cột, số hàng, nhãn, icon, trang đích /
// hành động}. Thứ tự trong bảng = thứ tự đọc (trái->phải, trên->
// dưới) trong từng tab — cũng là thứ tự highlight bằng nút VOL.
typedef enum {
    HT_CONTINUE = 0,  // hero Dang doc kieu LeafHome (tab Doc)
    HT_LIB_BTN,       // nut pill "Thu vien >" (tab Doc)
    HT_RECENT_0,      // o sach mo gan day 0..2 (tab Doc)
    HT_RECENT_1,
    HT_RECENT_2,
    HT_LIBRARY,
    HT_RECENT,
    HT_NEWBOOKS,
    HT_BATT,
    HT_CLOCKTILE,
    HT_WIFI_MINI,
    HT_LIGHT_MINI,
    HT_BOOKMARKS,
    HT_TOC,
    HT_USB,  // tab Truyền sách
    HT_WEBFILE,
    HT_PORTAL,
    HT_PHONE,
    HT_CLOUD,
    HT_TSTATUS,
    HT_NETINFO,
    HT_LIGHTBAR,  // tab Thiết bị
    HT_WIFI,
    HT_BT,
    HT_BATT2,
    HT_DATETIME,
    HT_IDLE,
    HT_ABOUT,
    HT_SETTINGS,  // tab Cài đặt
    HT_BUTTONS,
    HT_FONT,
    HT_TOUCHMAP,
    HT_OTA,
    HT_ABOUT2,
    HT_KBLANG,
    HT_SLEEPSCR,
    HT_THEME,
    HT_GO_TRUYEN,   // kiểu hub (không thanh đáy): ô mở tab Truyền
    HT_GO_THIETBI,  // ... tab Thiết bị
    HT_GO_CAIDAT,   // ... tab Cài đặt
    HT_COUNT
} home_tile_id_t;

typedef enum {
    ICON_NONE = 0,
    ICON_BOOK,
    ICON_TRANSFER,
    ICON_LIGHT,
    ICON_WIFI,
    ICON_BT,
    ICON_SETTINGS
} home_icon_t;

typedef struct {
    home_tile_id_t id;
    home_tab_t tab;
    uint8_t col, row, cols, rows;
    const char *label;
    page_t page;     // PAGE_HOME = tile thông tin / hành động đặc biệt
    home_act_t act;  // HOME_ACT_USB_SESSION cho tile USB, còn lại NONE
    home_icon_t icon;
    ui_rect_t custom_rect;  // w > 0: dung toa do tu do (tab Doc kieu LeafHome)
} home_tile_t;

static const home_tile_t HOME_TILES[] = {
    // --- Tab Doc (bo cuc theo LeafHome: the Dang doc + luoi 3 cuon gan day + 4 o loi tat) ---
    {HT_CONTINUE, TAB_DOC, 0, 0, 0, 0, "Đọc tiếp", PAGE_READER, HOME_ACT_NONE, ICON_NONE, {24, 108, 636, 276}},
    {HT_LIB_BTN, TAB_DOC, 0, 0, 0, 0, "Thư viện →", PAGE_LIBRARY, HOME_ACT_NONE, ICON_NONE, {476, 396, 184, 44}},
    {HT_RECENT_0, TAB_DOC, 0, 0, 0, 0, "Sách gần đây 1", PAGE_HOME, HOME_ACT_OPEN_RECENT, ICON_NONE, {24, 448, 200, 386}},
    {HT_RECENT_1, TAB_DOC, 0, 0, 0, 0, "Sách gần đây 2", PAGE_HOME, HOME_ACT_OPEN_RECENT, ICON_NONE, {242, 448, 200, 386}},
    {HT_RECENT_2, TAB_DOC, 0, 0, 0, 0, "Sách gần đây 3", PAGE_HOME, HOME_ACT_OPEN_RECENT, ICON_NONE, {460, 448, 200, 386}},
    {HT_WIFI_MINI, TAB_DOC, 0, 0, 0, 0, "WiFi", PAGE_WIFI, HOME_ACT_NONE, ICON_NONE, {24, 848, 312, 90}},
    {HT_LIGHT_MINI, TAB_DOC, 0, 0, 0, 0, "Đèn", PAGE_LIGHT, HOME_ACT_NONE, ICON_NONE, {348, 848, 312, 90}},
    {HT_BOOKMARKS, TAB_DOC, 0, 0, 0, 0, "Đánh dấu", PAGE_PANEL, HOME_ACT_NONE, ICON_NONE, {24, 950, 312, 90}},
    {HT_TOC, TAB_DOC, 0, 0, 0, 0, "Mục lục", PAGE_TOC, HOME_ACT_NONE, ICON_NONE, {348, 950, 312, 90}},
    // --- Tab Truyền sách (danh sach cai dat kieu LeafHome, moi hang >= 88 px) ---
    {HT_USB, TAB_TRUYEN, 0, 0, 0, 0, "Chép qua cáp USB", PAGE_HOME, HOME_ACT_USB_SESSION, ICON_NONE, {24, 110, 636, 92}},
    {HT_WEBFILE, TAB_TRUYEN, 0, 0, 0, 0, "Gửi qua WiFi", PAGE_TRANSFER_WIFI, HOME_ACT_NONE, ICON_NONE, {24, 212, 636, 92}},
    {HT_PHONE, TAB_TRUYEN, 0, 0, 0, 0, "Kết nối với điện thoại", PAGE_TRANSFER_PHONE, HOME_ACT_NONE, ICON_NONE, {24, 314, 636, 92}},
    {HT_PORTAL, TAB_TRUYEN, 0, 0, 0, 0, "Nhận sách qua Portal", PAGE_PORTAL, HOME_ACT_NONE, ICON_NONE, {24, 460, 636, 92}},
    {HT_CLOUD, TAB_TRUYEN, 0, 0, 0, 0, "Đồng bộ Cloud", PAGE_CLOUD, HOME_ACT_NONE, ICON_NONE, {24, 562, 636, 92}},
    {HT_NETINFO, TAB_TRUYEN, 0, 0, 0, 0, "Mạng WiFi", PAGE_WIFI, HOME_ACT_NONE, ICON_NONE, {24, 708, 636, 92}},
    {HT_TSTATUS, TAB_TRUYEN, 0, 0, 0, 0, "Trạng thái truyền", PAGE_HOME, HOME_ACT_NONE, ICON_NONE, {24, 810, 636, 92}},
    // --- Tab Thiết bị (danh sach cai dat kieu LeafHome, moi hang >= 88 px) ---
    {HT_LIGHTBAR, TAB_THIETBI, 0, 0, 0, 0, "Đèn nền", PAGE_LIGHT, HOME_ACT_NONE, ICON_NONE, {24, 110, 636, 116}},
    {HT_WIFI, TAB_THIETBI, 0, 0, 0, 0, "WiFi", PAGE_WIFI, HOME_ACT_NONE, ICON_NONE, {24, 236, 636, 92}},
    {HT_BT, TAB_THIETBI, 0, 0, 0, 0, "Bluetooth", PAGE_BLUETOOTH, HOME_ACT_NONE, ICON_NONE, {24, 338, 636, 92}},
    {HT_BATT2, TAB_THIETBI, 0, 0, 0, 0, "Pin", PAGE_HOME, HOME_ACT_NONE, ICON_NONE, {24, 484, 636, 90}},
    {HT_DATETIME, TAB_THIETBI, 0, 0, 0, 0, "Ngày giờ", PAGE_DATETIME, HOME_ACT_NONE, ICON_NONE, {24, 584, 636, 90}},
    {HT_IDLE, TAB_THIETBI, 0, 0, 0, 0, "Tự tắt & khoá", PAGE_SETTINGS, HOME_ACT_NONE, ICON_NONE, {24, 684, 636, 90}},
    {HT_ABOUT, TAB_THIETBI, 0, 0, 0, 0, "Thông tin máy", PAGE_ABOUT, HOME_ACT_NONE, ICON_NONE, {24, 784, 636, 90}},
    // --- Tab Cài đặt (danh sach cai dat kieu LeafHome, moi hang >= 88 px) ---
    {HT_FONT, TAB_CAI_DAT, 0, 0, 0, 0, "Font & hiển thị", PAGE_FONT, HOME_ACT_NONE, ICON_NONE, {24, 108, 636, 88}},
    {HT_TOUCHMAP, TAB_CAI_DAT, 0, 0, 0, 0, "Vùng chạm đọc sách", PAGE_TOUCHMAP, HOME_ACT_NONE, ICON_NONE, {24, 204, 636, 88}},
    {HT_BUTTONS, TAB_CAI_DAT, 0, 0, 0, 0, "Gán nút bấm", PAGE_BUTTONS, HOME_ACT_NONE, ICON_NONE, {24, 300, 636, 88}},
    {HT_SETTINGS, TAB_CAI_DAT, 0, 0, 0, 0, "Cài đặt chung", PAGE_SETTINGS, HOME_ACT_NONE, ICON_NONE, {24, 438, 636, 88}},
    {HT_SLEEPSCR, TAB_CAI_DAT, 0, 0, 0, 0, "Màn hình ngủ", PAGE_HOME, HOME_ACT_CYCLE_SLEEPSCR, ICON_NONE, {24, 534, 636, 88}},
    {HT_KBLANG, TAB_CAI_DAT, 0, 0, 0, 0, "Bàn phím", PAGE_HOME, HOME_ACT_CYCLE_KBLANG, ICON_NONE, {24, 630, 636, 88}},
    {HT_THEME, TAB_CAI_DAT, 0, 0, 0, 0, "Giao diện", PAGE_HOME, HOME_ACT_CYCLE_THEME, ICON_NONE, {24, 726, 636, 88}},
    {HT_OTA, TAB_CAI_DAT, 0, 0, 0, 0, "Cập nhật FW", PAGE_OTA, HOME_ACT_NONE, ICON_NONE, {24, 864, 636, 88}},
    {HT_ABOUT2, TAB_CAI_DAT, 0, 0, 0, 0, "Về máy", PAGE_ABOUT, HOME_ACT_NONE, ICON_NONE, {24, 960, 636, 88}},
};

/* Tab Đọc theo từng kiểu giao diện (ui_themes.inc vẽ). Cùng id ô với
 * bảng gốc nên chạm/highlight/hành động ở main không đổi; chỉ đổi chỗ.
 * Tenor và Tối dùng bảng gốc. */
#define DOC_T(id, lab, pg, act, x, y, w, h) \
    {id, TAB_DOC, 0, 0, 0, 0, lab, pg, act, ICON_NONE, {x, y, w, h}}
#define DOC_MINIS(y, h, w, x0, dx) \
    DOC_T(HT_WIFI_MINI, "WiFi", PAGE_WIFI, HOME_ACT_NONE, x0, y, w, h), \
    DOC_T(HT_LIGHT_MINI, "Đèn", PAGE_LIGHT, HOME_ACT_NONE, x0 + dx, y, w, h), \
    DOC_T(HT_BOOKMARKS, "Đánh dấu", PAGE_PANEL, HOME_ACT_NONE, x0 + 2 * dx, y, w, h), \
    DOC_T(HT_TOC, "Mục lục", PAGE_TOC, HOME_ACT_NONE, x0 + 3 * dx, y, w, h)
#define DOC_RECENTS(y, h, w, x0, dx) \
    DOC_T(HT_RECENT_0, "Sách gần đây 1", PAGE_HOME, HOME_ACT_OPEN_RECENT, x0, y, w, h), \
    DOC_T(HT_RECENT_1, "Sách gần đây 2", PAGE_HOME, HOME_ACT_OPEN_RECENT, x0 + dx, y, w, h), \
    DOC_T(HT_RECENT_2, "Sách gần đây 3", PAGE_HOME, HOME_ACT_OPEN_RECENT, x0 + 2 * dx, y, w, h)
#define DOC_CONT(x, y, w, h) DOC_T(HT_CONTINUE, "Đọc tiếp", PAGE_READER, HOME_ACT_NONE, x, y, w, h)
#define DOC_LIB(x, y, w, h) DOC_T(HT_LIB_BTN, "Thư viện", PAGE_LIBRARY, HOME_ACT_NONE, x, y, w, h)

static const home_tile_t DOC_KINDLE[] = {
    DOC_CONT(14, 120, 656, 338),
    DOC_LIB(400, 456, 260, 56),
    DOC_RECENTS(516, 370, 216, 14, 220),
    DOC_MINIS(904, 136, 150, 24, 162),
};
/* Lyra (CrossPoint): thẻ đọc tiếp, hàng 3 bìa, rồi danh sách nút. */
static const home_tile_t DOC_CROSSPOINT[] = {
    DOC_CONT(24, 80, 636, 340),
    DOC_RECENTS(436, 284, 204, 24, 216),
    DOC_LIB(24, 744, 636, 56),
    DOC_T(HT_WIFI_MINI, "WiFi", PAGE_WIFI, HOME_ACT_NONE, 24, 806, 636, 56),
    DOC_T(HT_LIGHT_MINI, "Đèn", PAGE_LIGHT, HOME_ACT_NONE, 24, 868, 636, 56),
    DOC_T(HT_BOOKMARKS, "Đánh dấu", PAGE_PANEL, HOME_ACT_NONE, 24, 930, 636, 56),
    DOC_T(HT_TOC, "Mục lục", PAGE_TOC, HOME_ACT_NONE, 24, 992, 636, 56),
};
/* Phòng tranh: nút Thư viện đứng TRƯỚC bìa cả màn để chạm trúng nó. */
static const home_tile_t DOC_GALLERY[] = {
    DOC_LIB(460, 20, 200, 56),
    DOC_CONT(0, 0, FB_W, 1062),
};
static const home_tile_t DOC_PALM[] = {
    DOC_CONT(24, 70, 636, 296),
    DOC_LIB(24, 436, 159, 280),
    DOC_RECENTS(436, 280, 159, 183, 159),
    DOC_MINIS(726, 280, 159, 24, 159),
};
static const home_tile_t DOC_BB[] = {
    DOC_CONT(24, 166, 636, 280),
    DOC_LIB(24, 466, 159, 280),
    DOC_RECENTS(466, 280, 159, 183, 159),
    DOC_MINIS(756, 280, 159, 24, 159),
};

/* --- Kiểu hub (03/12): không thanh đáy, ô HT_GO_* mở 3 mục kia. --- */
#define DOC_GO(id, lab, x, y, w, h) DOC_T(id, lab, PAGE_HOME, HOME_ACT_NONE, x, y, w, h)
#define GO_TRUYEN(x, y, w, h) DOC_GO(HT_GO_TRUYEN, "Truyền sách", x, y, w, h)
#define GO_THIETBI(x, y, w, h) DOC_GO(HT_GO_THIETBI, "Thiết bị", x, y, w, h)
#define GO_CAIDAT(x, y, w, h) DOC_GO(HT_GO_CAIDAT, "Cài đặt", x, y, w, h)
#define DOC_WIFI(x, y, w, h) DOC_T(HT_WIFI_MINI, "WiFi", PAGE_WIFI, HOME_ACT_NONE, x, y, w, h)
#define DOC_LIGHT(x, y, w, h) DOC_T(HT_LIGHT_MINI, "Đèn", PAGE_LIGHT, HOME_ACT_NONE, x, y, w, h)
#define DOC_MARK(x, y, w, h) DOC_T(HT_BOOKMARKS, "Đánh dấu", PAGE_PANEL, HOME_ACT_NONE, x, y, w, h)
#define DOC_TOCT(x, y, w, h) DOC_T(HT_TOC, "Mục lục", PAGE_TOC, HOME_ACT_NONE, x, y, w, h)
#define DOC_REC(i, x, y, w, h) DOC_T(HT_RECENT_0 + (i), "Sách gần đây", PAGE_HOME, HOME_ACT_OPEN_RECENT, x, y, w, h)

/* Danh sách (điện thoại tối giản): mỗi dòng một việc, chữ to. */
static const home_tile_t DOC_LIST[] = {
    DOC_CONT(24, 84, 636, 176),
    DOC_LIB(24, 268, 636, 98),
    GO_TRUYEN(24, 366, 636, 98),
    GO_THIETBI(24, 464, 636, 98),
    GO_CAIDAT(24, 562, 636, 98),
    DOC_WIFI(24, 660, 636, 98),
    DOC_LIGHT(24, 758, 636, 98),
    DOC_MARK(24, 856, 636, 98),
    DOC_TOCT(24, 954, 636, 98),
};
/* Máy nhạc: thẻ "đang đọc" rồi danh sách đi sâu, dòng chọn đảo màu. */
/* ROW_: bung PL_ROW/TM_ROW thành 4 đối số trước khi gọi macro ô */
#define ROW_(m, ...) m(__VA_ARGS__)
#define PL_ROW(i) 0, 372 + (i) * 88, FB_W, 88
static const home_tile_t DOC_PLAYER[] = {
    DOC_CONT(0, 62, FB_W, 300),
    ROW_(DOC_LIB, PL_ROW(0)),
    ROW_(DOC_REC, 0, PL_ROW(1)),
    ROW_(DOC_REC, 1, PL_ROW(2)),
    ROW_(DOC_REC, 2, PL_ROW(3)),
    ROW_(GO_TRUYEN, PL_ROW(4)),
    ROW_(GO_THIETBI, PL_ROW(5)),
    ROW_(GO_CAIDAT, PL_ROW(6)),
    ROW_(DOC_WIFI, PL_ROW(7)),
    ROW_(DOC_LIGHT, PL_ROW(8)),
};
/* Đồng hồ: giờ lớn, dòng đang đọc, 4 công tắc vuông, 4 nút tròn. */
static const home_tile_t DOC_CLOCK[] = {
    DOC_CONT(24, 262, 636, 170),
    DOC_WIFI(24, 452, 306, 190),
    DOC_LIGHT(354, 452, 306, 190),
    DOC_MARK(24, 656, 306, 190),
    DOC_TOCT(354, 656, 306, 190),
    DOC_LIB(24, 872, 159, 230),
    GO_TRUYEN(183, 872, 159, 230),
    GO_THIETBI(342, 872, 159, 230),
    GO_CAIDAT(501, 872, 159, 230),
};
/* Nhật báo: bài chính = sách đang đọc, tin vắn = 3 sách gần đây, mục lục. */
static const home_tile_t DOC_NEWS[] = {
    DOC_CONT(24, 204, 636, 420),
    DOC_REC(0, 24, 676, 204, 210),
    DOC_REC(1, 240, 676, 204, 210),
    DOC_REC(2, 456, 676, 204, 210),
    DOC_LIB(24, 946, 306, 76),
    GO_TRUYEN(354, 946, 306, 76),
    GO_THIETBI(24, 1026, 306, 76),
    GO_CAIDAT(354, 1026, 306, 76),
    DOC_WIFI(24, 1106, 306, 76),
    DOC_LIGHT(354, 1106, 306, 76),
};
/* Terminal: "$ cat" ra sách đang đọc, "$ ls" ra các mục. */
#define TM_ROW(i) 0, 440 + (i) * 70, FB_W, 70
static const home_tile_t DOC_TERM[] = {
    DOC_CONT(0, 140, FB_W, 246),
    ROW_(DOC_LIB, TM_ROW(0)),
    ROW_(DOC_REC, 0, TM_ROW(1)),
    ROW_(DOC_REC, 1, TM_ROW(2)),
    ROW_(DOC_REC, 2, TM_ROW(3)),
    ROW_(GO_TRUYEN, TM_ROW(4)),
    ROW_(GO_THIETBI, TM_ROW(5)),
    ROW_(GO_CAIDAT, TM_ROW(6)),
    ROW_(DOC_WIFI, TM_ROW(7)),
    ROW_(DOC_LIGHT, TM_ROW(8)),
};

static int s_theme = UI_THEME_TENOR;

void ui_set_theme(int theme) {
    s_theme = (theme >= 0 && theme < UI_THEME_COUNT) ? theme : UI_THEME_TENOR;
}

int ui_get_theme(void) { return s_theme; }

const char *ui_theme_name(int theme) {
    static const char *const N[] = {
        "Tenor",     "Kindle",   "CrossPoint", "Phòng tranh", "Tối",
        "PalmOS",    "BlackBerry", "Danh sách", "Máy nhạc",   "Đồng hồ",
        "Nhật báo",  "Terminal", "Ngẫu nhiên"};
    _Static_assert(sizeof(N) / sizeof(N[0]) == UI_THEME_RANDOM + 1,
                   "thiếu tên kiểu");
    if (theme < 0 || theme > UI_THEME_RANDOM) return "?";
    return N[theme];
}

/* Kiểu "hub" (Mike 03/12: "không nhất thiết lúc nào cũng tab + tiles"):
 * không có thanh đáy; trang chính (tab Đọc) tự có ô dẫn sang 3 mục kia
 * (HT_GO_*), còn ở mục con thì dải trên cùng thành "← Trang chính".
 * Tab vẫn là tab — main không cần biết kiểu nào là hub. */
static bool theme_is_hub(int th) {
    return th >= UI_THEME_LIST && th < UI_THEME_COUNT;
}

bool ui_theme_is_hub(void) { return theme_is_hub(s_theme); }

/* Vùng chạm "← Trang chính" ở mục con của kiểu hub (dải trạng thái). */
static const ui_rect_t HUB_BACK = {0, 0, 300, STATUS_DIVIDER_Y};

/* Bảng tab Đọc của kiểu đang dùng; NULL = bảng gốc HOME_TILES. */
static const home_tile_t *doc_table(int *n) {
#define T_(a) (*n = (int)(sizeof(a) / sizeof(a[0])), a)
    switch (s_theme) {
        case UI_THEME_KINDLE: return T_(DOC_KINDLE);
        case UI_THEME_CROSSPOINT: return T_(DOC_CROSSPOINT);
        case UI_THEME_GALLERY: return T_(DOC_GALLERY);
        case UI_THEME_PALM: return T_(DOC_PALM);
        case UI_THEME_BLACKBERRY: return T_(DOC_BB);
        case UI_THEME_LIST: return T_(DOC_LIST);
        case UI_THEME_PLAYER: return T_(DOC_PLAYER);
        case UI_THEME_CLOCK: return T_(DOC_CLOCK);
        case UI_THEME_NEWS: return T_(DOC_NEWS);
        case UI_THEME_TERM: return T_(DOC_TERM);
        default: return NULL;
    }
#undef T_
}

#define HOME_TILE_TOTAL (sizeof(HOME_TILES) / sizeof(HOME_TILES[0]))

static ui_rect_t home_tile_rect_of(const home_tile_t *d) {
    if (d->custom_rect.w > 0) {
        return d->custom_rect;
    }
    ui_rect_t r = {COL_X(d->col), ROW_Y(d->row), TILE_PX(d->cols),
                   TILE_PX(d->rows)};
    return r;
}

// Descriptor thứ idx (thứ tự đọc) trong tab; NULL nếu idx quá cỡ.
static const home_tile_t *home_tile_at(int tab, int idx) {
    if (idx < 0) {
        return NULL;
    }
    int tn;
    const home_tile_t *tt = tab == TAB_DOC ? doc_table(&tn) : NULL;
    if (tt) {
        return idx < tn ? &tt[idx] : NULL;
    }
    for (unsigned i = 0; i < HOME_TILE_TOTAL; i++) {
        if (HOME_TILES[i].tab == tab) {
            if (idx == 0) {
                return &HOME_TILES[i];
            }
            idx--;
        }
    }
    return NULL;
}

int ui_home_tile_count(int tab) {
    int n = 0;
    if (tab == TAB_DOC && doc_table(&n)) {
        return n;
    }
    for (unsigned i = 0; i < HOME_TILE_TOTAL; i++) {
        if (HOME_TILES[i].tab == tab) {
            n++;
        }
    }
    return n;
}

ui_rect_t ui_home_tile_rect(int tab, int idx) {
    const home_tile_t *d = home_tile_at(tab, idx);
    if (!d) {
        ui_rect_t none = {0, 0, 0, 0};
        return none;
    }
    return home_tile_rect_of(d);
}

const char *ui_home_tile_label(int tab, int idx) {
    const home_tile_t *d = home_tile_at(tab, idx);
    return d ? d->label : "?";
}

static const char *const TAB_LABELS[TAB_COUNT] = {
    "Đọc", "Truyền", "Thiết bị", "Cài đặt",
};
/* Nae 30/11: ô thanh đáy chỉ ~150 px; "Truyền sách" (177 px chữ thường)
 * tràn sang ô bên — rút thành "Truyền". Tab đang chọn cũng chữ thường
 * 14: chữ đậm 17 "Thiết bị" 151 px chạm viền thẻ. */

/* Ô của tab t trong thanh đáy: 4 ô bằng nhau, vẽ và hit-test dùng chung. */
static ui_rect_t tab_rect(int t) {
    int x0 = 10, w = (FB_W - 2 * x0) / TAB_COUNT;
    ui_rect_t r = {x0 + t * w, DOCK_Y + 10, w, DOCK_H - 18};
    return r;
}

int ui_home_hit_tab(int x, int y) {
    if (theme_is_hub(s_theme) || y < DOCK_Y) {
        return -1;
    }
    for (int t = 0; t < TAB_COUNT; t++) {
        if (ui_rect_contains(tab_rect(t), x, y)) return t;
    }
    return -1;
}

int ui_home_hit_tile(int tab, int x, int y) {
    int n = ui_home_tile_count(tab);
    for (int idx = 0; idx < n; idx++) {
        if (ui_rect_contains(ui_home_tile_rect(tab, idx), x, y)) {
            return idx;
        }
    }
    return -1;
}

ui_rect_t ui_home_lightbar_rect(void) {
    for (unsigned i = 0; i < HOME_TILE_TOTAL; i++) {
        if (HOME_TILES[i].id == HT_LIGHTBAR) {
            return home_tile_rect_of(&HOME_TILES[i]);
        }
    }
    ui_rect_t none = {0, 0, 0, 0};
    return none;
}

// Hai nút [−]/[+] trong hàng Đèn nhanh (tab Thiết bị): 74x56 ở bên phải
// (chừa chỗ cho nút công tắc Bật/Tắt ở mép phải), dùng CHUNG một hàm sinh rect.
#define LIGHTBAR_BTN_W 74
#define LIGHTBAR_BTN_H 56
static ui_rect_t lightbar_btn_rect(const home_tile_t *d, bool plus) {
    ui_rect_t t = home_tile_rect_of(d);
    ui_rect_t r = {t.x + t.w - (plus ? 204 : 286),
                   t.y + (t.h - LIGHTBAR_BTN_H) / 2, LIGHTBAR_BTN_W,
                   LIGHTBAR_BTN_H};
    return r;
}

static ui_rect_t lightbar_toggle_rect(ui_rect_t t) {
    ui_rect_t r = {t.x + t.w - 120, t.y + (t.h - 46) / 2, 102, 46};
    return r;
}

// ---------------------------------------------------------------- biểu tượng
// Icon Phosphor (MIT) dựng sẵn thành ảnh 4 bit (main/icons_gen.c, sinh bằng
// tools/icons/gen_icons.py). 02/12 thay icon vẽ bằng nét — mem chê xấu.
// Trộn theo độ phủ với màu nền đang có để viền mịn trên mọi nền xám.
static void icon_blit(fb_t *fb, const ui_icon_t *ic, int cx, int cy,
                      uint8_t g) {
    int x0 = cx - ic->w / 2, y0 = cy - ic->h / 2;
    int bw = (ic->w + 1) / 2;
    for (int y = 0; y < ic->h; y++) {
        for (int x = 0; x < ic->w; x++) {
            uint8_t a = ic->data[y * bw + x / 2];
            a = (x & 1) ? (uint8_t)(a >> 4) : (uint8_t)(a & 0x0F);
            if (!a) continue;
            int bg = fb_get_pixel(fb, x0 + x, y0 + y);
            int v = bg + ((int)g - bg) * a / 15;
            fb_set_pixel(fb, x0 + x, y0 + y, (uint8_t)v);
        }
    }
}

static void icon_book(fb_t *fb, int cx, int cy, uint8_t g) {
    icon_blit(fb, &ICON_BOOK_BIG, cx, cy, g);
}

// ------------------------------------------------ ham ve dung chung (LeafHome)
void ui_draw_header(fb_t *fb, const char *title, const char *right_text) {
    fb_clear(fb, FB_GRAY_WHITE);
    text_draw_top(fb, &vi_bold_21, UI_MARGIN, 30, "←", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    int right_w = 0;
    if (right_text && right_text[0]) {
        right_w = text_width(&vi_regular_14, right_text);
        if (right_w > 220) {
            right_w = 220;
        }
        char rbuf[64];
        text_truncate(&vi_regular_14, right_text, rbuf, sizeof(rbuf), right_w);
        text_draw_right(fb, &vi_regular_14, FB_W - UI_MARGIN, 40, rbuf,
                        FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
    int max_tw = FB_W - UI_MARGIN - 92 - (right_w > 0 ? right_w + 16 : 0);
    if (max_tw < 80) {
        max_tw = 80;
    }
    char tbuf[96];
    text_truncate(&vi_bold_21, title ? title : "", tbuf, sizeof(tbuf), max_tw);
    text_draw_top(fb, &vi_bold_21, 92, 30, tbuf, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, UI_MARGIN, UI_SUB_DIVIDER_Y, UI_CONTENT_W, 2, 10);
}

void ui_draw_section(fb_t *fb, int x, int y, int w, const char *title,
                     const char *right_text) {
    int right_w = 0;
    if (right_text && right_text[0]) {
        right_w = text_width(&vi_regular_14, right_text);
        if (right_w > w / 2) {
            right_w = w / 2;
        }
        char rbuf[64];
        text_truncate(&vi_regular_14, right_text, rbuf, sizeof(rbuf), right_w);
        text_draw_right(fb, &vi_regular_14, x + w, y, rbuf, FB_GRAY_BLACK,
                        FB_GRAY_WHITE, 0);
    }
    int max_tw = w - (right_w > 0 ? right_w + 12 : 0);
    if (max_tw < 40) {
        max_tw = 40;
    }
    char tbuf[80];
    text_truncate(&vi_regular_14, title ? title : "", tbuf, sizeof(tbuf),
                  max_tw);
    text_draw_top(fb, &vi_regular_14, x, y, tbuf, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
}

void ui_draw_card_box(fb_t *fb, ui_rect_t r, bool highlighted, bool dark) {
    uint8_t face = dark ? FB_GRAY_BLACK : FB_GRAY_WHITE;
    fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, UI_CARD_R, face);
    if (!dark) {
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, UI_CARD_R, 2,
                           FB_GRAY_BLACK);
    }
    if (highlighted) {
        fb_draw_round_rect(fb, r.x + 5, r.y + 5, r.w - 10, r.h - 10,
                           UI_CARD_R > 2 ? UI_CARD_R - 2 : UI_CARD_R, 4,
                           dark ? FB_GRAY_WHITE : FB_GRAY_BLACK);
    }
}

void ui_draw_pill(fb_t *fb, ui_rect_t r, const char *label, bool active_dark,
                  bool dimmed) {
    int rad = r.h / 2;
    if (rad > 24) {
        rad = 24;
    }
    if (active_dark) {
        uint8_t bg = dimmed ? 8 : FB_GRAY_BLACK;
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, rad, bg);
        text_draw_in_box_pad(fb, r.x, r.y, r.w, r.h, 10, label ? label : "",
                             FB_GRAY_WHITE, bg);
    } else {
        uint8_t fg = dimmed ? 9 : FB_GRAY_BLACK;
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, rad, FB_GRAY_WHITE);
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, rad, 2, fg);
        text_draw_in_box_pad(fb, r.x, r.y, r.w, r.h, 10, label ? label : "",
                             fg, FB_GRAY_WHITE);
    }
}

void ui_draw_toggle_pill(fb_t *fb, ui_rect_t r, bool on) {
    int rad = r.h / 2;
    int knob_r = rad - 7;
    if (knob_r < 6) {
        knob_r = 6;
    }
    if (on) {
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, rad, FB_GRAY_BLACK);
        fb_fill_circle(fb, r.x + r.w - rad, r.y + rad, knob_r, FB_GRAY_WHITE);
        /* Chu nam tron phan nen trai num, khong de len num tron. */
        int tx = r.x + 6;
        int tw = r.w - 2 * rad - 6;
        if (tw > 20) {
            text_draw_centered(fb, &vi_regular_14, tx + tw / 2,
                               r.y + (r.h - vi_regular_14.advance_y) / 2,
                               "Bật", FB_GRAY_WHITE, FB_GRAY_BLACK, 0);
        }
    } else {
        fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, rad, FB_GRAY_WHITE);
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, rad, 2, FB_GRAY_BLACK);
        fb_fill_circle(fb, r.x + rad, r.y + rad, knob_r, FB_GRAY_BLACK);
        int tx = r.x + 2 * rad;
        int tw = r.w - 2 * rad - 6;
        if (tw > 20) {
            text_draw_centered(fb, &vi_regular_14, tx + tw / 2,
                               r.y + (r.h - vi_regular_14.advance_y) / 2,
                               "Tắt", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        }
    }
}

void ui_draw_row(fb_t *fb, ui_rect_t r, const char *title, const char *sub,
                 const char *right_text, bool highlighted, bool dark) {
    ui_draw_card_box(fb, r, highlighted, dark);
    uint8_t fg = dark ? FB_GRAY_WHITE : FB_GRAY_BLACK;
    uint8_t bg = dark ? FB_GRAY_BLACK : FB_GRAY_WHITE;
    int right_w = 0;
    if (right_text && right_text[0]) {
        right_w = text_width(&vi_regular_14, right_text);
        int max_rw = r.w / 2 - 20;
        if (right_w > max_rw) {
            right_w = max_rw;
        }
        char rbuf[64];
        text_truncate(&vi_regular_14, right_text, rbuf, sizeof(rbuf), right_w);
        right_w = text_width(&vi_regular_14, rbuf);
        text_draw_right(fb, &vi_regular_14, r.x + r.w - 20,
                        r.y + (r.h - vi_regular_14.advance_y) / 2, rbuf, fg,
                        bg, 0);
    }
    int text_x = r.x + 20;
    int text_w = r.w - 40 - (right_w > 0 ? right_w + 18 : 0);
    if (text_w < 60) {
        text_w = 60;
    }
    char tbuf[96];
    text_truncate(&vi_bold_17, title ? title : "", tbuf, sizeof(tbuf), text_w);
    if (sub && sub[0]) {
        int ty = (r.h < 90) ? (r.y + 8) : (r.y + 10);
        int sy = r.y + r.h - 40;
        if (sy < ty + 38) {
            sy = ty + 38;
        }
        text_draw_top(fb, &vi_bold_17, text_x, ty, tbuf, fg, bg, 0);
        char sbuf[128];
        text_truncate(&vi_regular_14, sub, sbuf, sizeof(sbuf), text_w);
        text_draw_top(fb, &vi_regular_14, text_x, sy, sbuf, fg, bg, 0);
    } else {
        text_draw_top(fb, &vi_bold_17, text_x,
                      r.y + (r.h - vi_bold_17.advance_y) / 2, tbuf, fg, bg, 0);
    }
}

void ui_draw_toggle_row(fb_t *fb, ui_rect_t r, const char *title,
                        const char *sub, bool on, bool highlighted) {
    ui_draw_card_box(fb, r, highlighted, false);
    const int pill_w = 112;
    const int pill_h = 46;
    ui_rect_t pill = {r.x + r.w - 18 - pill_w, r.y + (r.h - pill_h) / 2,
                      pill_w, pill_h};
    ui_draw_toggle_pill(fb, pill, on);

    int text_x = r.x + 20;
    int text_w = pill.x - text_x - 16;
    if (text_w < 60) {
        text_w = 60;
    }
    char tbuf[96];
    text_truncate(&vi_bold_17, title ? title : "", tbuf, sizeof(tbuf), text_w);
    if (sub && sub[0]) {
        int ty = (r.h < 90) ? (r.y + 8) : (r.y + 10);
        int sy = r.y + r.h - 40;
        text_draw_top(fb, &vi_bold_17, text_x, ty, tbuf, FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        char sbuf[128];
        text_truncate(&vi_regular_14, sub, sbuf, sizeof(sbuf), text_w);
        text_draw_top(fb, &vi_regular_14, text_x, sy, sbuf, FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
    } else {
        text_draw_top(fb, &vi_bold_17, text_x,
                      r.y + (r.h - vi_bold_17.advance_y) / 2, tbuf,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
}

void ui_draw_progress_bar(fb_t *fb, int x, int y, int w, int h, int pct) {
    fb_fill_rect(fb, x, y, w, h, 13);
    fb_draw_rect(fb, x, y, w, h, 1, 9);
    if (pct > 0) {
        int fw = w * pct / 100;
        if (fw < 4) fw = 4;
        if (fw > w) fw = w;
        fb_fill_rect(fb, x, y, fw, h, FB_GRAY_BLACK);
    }
}

// ---------------------------------------------------------------- trang chính
static void render_status_bar(fb_t *fb, const ui_state_t *st) {
    // XOÁ TRẮNG toàn dải trạng thái TRƯỚC khi vẽ: text_draw không tự
    // xoá nền sau glyph (draw_bg=0), nên nếu một đường vẽ nào chạm
    // lại dải này trên framebuffer chưa clear thì giờ mới vẽ ĐÈ lên
    // giờ cũ thành chữ chồng (lỗi audit 30/11: "14:2?2"). Xoá ở đây
    // thì mọi đường vẽ đều sạch.
    fb_fill_rect(fb, 0, 0, FB_W, STATUS_DIVIDER_Y + 2, FB_GRAY_WHITE);
    // GĐ4: giờ + pin THẬT — main nạp vào ui_state trước khi vẽ
    // (periph: RTC PCF8563 + offset, gauge BQ27220).
    text_draw_top(fb, &vi_regular_14, MARGIN, 14, st->clock_str,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    if (st->date_str[0]) {
        /* Nae 30/11: trước cố định MARGIN+58 mà "18:51" rộng hơn 58 px
         * nên ngày đè lên giờ thành "18:5T22". Đặt sau bề rộng thật. */
        text_draw_top(fb, &vi_regular_14,
                      MARGIN + text_width(&vi_regular_14, st->clock_str) + 14,
                      14, st->date_str,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
    char batt[40];
    // Trạng thái WiFi/BT gọn ở phía phải, trước % pin (TAB-UI-SPEC
    // mục 2.1) — chữ đen đậm như mọi chữ cần đọc khác.
    snprintf(batt, sizeof(batt), "%s%sPin %d%%",
             st->wifi_on ? "WiFi · " : "", st->bt_on ? "BT · " : "",
             st->battery_pct >= 0 ? st->battery_pct : 0);
    if (st->battery_pct < 0) {
        snprintf(batt, sizeof(batt), "%s%sPin --",
                 st->wifi_on ? "WiFi · " : "", st->bt_on ? "BT · " : "");
    }
    text_draw_right(fb, &vi_regular_14, FB_W - MARGIN, 14, batt,
                    FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    fb_fill_rect(fb, MARGIN, STATUS_DIVIDER_Y, CONTENT_W, 2, 8);
}


// ---- Bộ icon theo kiểu (Mike 03/12: mỗi giao diện một bộ icon đặc
// trưng). Ô (slot) khớp SLOTS trong tools/icons/gen_icons.py.
typedef enum {
    IS_HOME = 0, IS_TRANSFER, IS_DEVICE, IS_SETTINGS, IS_LIBRARY, IS_WIFI,
    IS_LIGHT, IS_BOOKMARK, IS_TOC, IS_BOOK, IS_BATTERY, IS_CLOCK
} icon_slot_t;

static int theme_pack(int th);  /* ui_themes.inc */

// Vẽ icon cỡ `size` (<= cỡ gốc) tâm (cx, cy): thu nhỏ bằng lọc hộp
// (trung bình độ phủ các điểm gốc rơi vào một điểm đích), rồi trộn với
// nền như icon_blit. on = bản đặc nếu bộ có.
static void icon_slot_draw(fb_t *fb, int slot, bool on, int cx, int cy,
                           int size, uint8_t g) {
    const ui_icon_t *ic = ICONPACK[theme_pack(s_theme)][slot][on ? 1 : 0];
    if (!ic) ic = ICONPACK[theme_pack(s_theme)][slot][0];
    if (!ic) return;
    int S = ic->w, bw = (S + 1) / 2;
    if (size > S) size = S;
    int x0 = cx - size / 2, y0 = cy - size / 2;
    for (int y = 0; y < size; y++) {
        int sy0 = y * S / size, sy1 = (y + 1) * S / size;
        for (int x = 0; x < size; x++) {
            int sx0 = x * S / size, sx1 = (x + 1) * S / size;
            int sum = 0, cnt = 0;
            for (int yy = sy0; yy < sy1; yy++) {
                const uint8_t *row = ic->data + yy * bw;
                for (int xx = sx0; xx < sx1; xx++) {
                    uint8_t a = row[xx / 2];
                    sum += (xx & 1) ? (a >> 4) : (a & 0x0F);
                    cnt++;
                }
            }
            if (!cnt || !sum) continue;
            int a = (sum + cnt / 2) / cnt;
            if (!a) continue;
            int bg = fb_get_pixel(fb, x0 + x, y0 + y);
            fb_set_pixel(fb, x0 + x, y0 + y,
                         (uint8_t)(bg + ((int)g - bg) * a / 15));
        }
    }
}

// Biểu tượng thanh đáy 48 px, tâm (cx, cy): tab đang chọn dùng bản đặc.
static void dock_icon(fb_t *fb, int t, bool on, int cx, int cy, uint8_t g) {
    static const int SL[] = {IS_HOME, IS_TRANSFER, IS_DEVICE, IS_SETTINGS};
    if (t < 0 || t > 3) t = 3;
    icon_slot_draw(fb, SL[t], on, cx, cy, 48, g);
}

// Thẻ "nổi": bóng xám lệch xuống-phải, mặt thẻ bo góc, viền đen.
static void draw_card(fb_t *fb, ui_rect_t r, uint8_t face, int border) {
    fb_fill_round_rect(fb, r.x + SHADOW_OFF, r.y + SHADOW_OFF, r.w, r.h,
                       CARD_R, SHADOW_GRAY);
    fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, CARD_R, face);
    if (border > 0) {
        fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, CARD_R, border,
                           FB_GRAY_BLACK);
    }
}

static void render_tab_strip(fb_t *fb, const ui_state_t *st) {
    fb_fill_rect(fb, 0, DOCK_Y, FB_W, DOCK_H, DOCK_BG);
    fb_fill_rect(fb, 0, DOCK_Y, FB_W, 2, FB_GRAY_BLACK);
    for (int t = 0; t < TAB_COUNT; t++) {
        ui_rect_t r = tab_rect(t);
        bool active = (t == st->active_tab);
        int cx = r.x + r.w / 2;
        if (active) {
            ui_rect_t c = {r.x + 6, r.y, r.w - 12 - SHADOW_OFF,
                           r.h - SHADOW_OFF};
            draw_card(fb, c, FB_GRAY_WHITE, 3);
            dock_icon(fb, t, true, cx - SHADOW_OFF / 2, r.y + 36, FB_GRAY_BLACK);
            text_draw_centered(fb, &vi_regular_14, cx - SHADOW_OFF / 2,
                               r.y + 70, TAB_LABELS[t], FB_GRAY_BLACK,
                               FB_GRAY_WHITE, 0);
        } else {
            dock_icon(fb, t, false, cx, r.y + 38, FB_GRAY_BLACK);
            text_draw_centered(fb, &vi_regular_14, cx, r.y + 72,
                               TAB_LABELS[t], FB_GRAY_BLACK, DOCK_BG, 0);
        }
    }
}

static ui_cover_painter_t s_cover_painter;
static ui_recent_cover_painter_t s_recent_cover_painter;

/* Bìa: gọi painter của main và nhớ ô đã vẽ thật để kiểu Tối đảo ngược
 * lại đúng ô ảnh (ảnh âm bản trông như phim, không phải nền tối). */
#define THEME_COVER_MAX 8
static ui_rect_t s_cover_drawn[THEME_COVER_MAX];
static int s_cover_drawn_n;

static bool paint_continue_cover(fb_t *fb, const ui_state_t *st,
                                 ui_rect_t box) {
    bool ok = st->continue_pct >= 0 && s_cover_painter &&
              s_cover_painter(fb, box);
    if (ok && s_cover_drawn_n < THEME_COVER_MAX) {
        s_cover_drawn[s_cover_drawn_n++] = box;
    }
    return ok;
}

static bool paint_recent_cover(fb_t *fb, int slot, ui_rect_t box) {
    bool ok = s_recent_cover_painter && s_recent_cover_painter(fb, slot, box);
    if (ok && s_cover_drawn_n < THEME_COVER_MAX) {
        s_cover_drawn[s_cover_drawn_n++] = box;
    }
    return ok;
}


void ui_set_cover_painter(ui_cover_painter_t fn) {
    s_cover_painter = fn;
}

void ui_set_recent_cover_painter(ui_recent_cover_painter_t fn) {
    s_recent_cover_painter = fn;
}

static void draw_progress_bar(fb_t *fb, int x, int y, int w, int h, int pct) {
    fb_fill_rect(fb, x, y, w, h, 13);
    fb_draw_rect(fb, x, y, w, h, 1, 9);
    if (pct > 0) {
        int fw = w * pct / 100;
        if (fw < 4) fw = 4;
        if (fw > w) fw = w;
        fb_fill_rect(fb, x, y, fw, h, FB_GRAY_BLACK);
    }
}

// The "Dang doc" kieu LeafHome: bia trai (162x244 ~ ti le 92x136dp),
// ben phai: ten sach (toi da 2 dong vi_bold_21), tac gia (vi_regular_14),
// dong tien do + thanh pbHero + nut pill den "Doc tiep".
static void render_hero(fb_t *fb, const ui_state_t *st, ui_rect_t r,
                        bool highlighted) {
    draw_card(fb, r, FB_GRAY_WHITE, 3);
    if (highlighted) {
        fb_draw_rect(fb, r.x + 6, r.y + 6, r.w - 12, r.h - 12, 6,
                     FB_GRAY_BLACK);
    }
    const int pad = 16;
    const int cov_h = r.h - 2 * pad; /* 244 */
    const int cov_w = cov_h * 2 / 3; /* 162 */
    ui_rect_t cov = {r.x + pad, r.y + pad, cov_w, cov_h};
    bool have_cover = paint_continue_cover(fb, st, cov);
    if (!have_cover) {
        fb_fill_rect(fb, cov.x, cov.y, cov.w, cov.h, 14);
        fb_draw_rect(fb, cov.x, cov.y, cov.w, cov.h, 2, FB_GRAY_BLACK);
        icon_book(fb, cov.x + cov.w / 2, cov.y + cov.h / 2, FB_GRAY_BLACK);
    }
    int lx = cov.x + cov.w + 20;
    int tw = r.x + r.w - pad - lx;
    if (st->continue_pct < 0) {
        text_draw_top(fb, &vi_bold_17, lx, r.y + 20, "Chưa có sách đang đọc",
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        text_draw_top(fb, &vi_regular_14, lx, r.y + 76,
                      "Chạm để vào Thư viện chọn sách", FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        ui_rect_t btn = {lx, r.y + r.h - pad - 48, 210, 48};
        fb_fill_round_rect(fb, btn.x, btn.y, btn.w, btn.h, 24, FB_GRAY_BLACK);
        text_draw_in_box(fb, btn.x, btn.y, btn.w, btn.h, "Mở Thư viện",
                         FB_GRAY_WHITE, FB_GRAY_BLACK);
        return;
    }

    int nl = text_draw_2lines(fb, &vi_bold_21, lx, r.y + 10, tw,
                              st->continue_title, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
    if (st->continue_author[0]) {
        char abuf[64];
        text_truncate(&vi_regular_14, st->continue_author, abuf, sizeof(abuf),
                      tw);
        text_draw_top(fb, &vi_regular_14, lx, r.y + 10 + nl * 51 + 2, abuf,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }

    char prog[96];
    if (st->continue_sub[0]) {
        snprintf(prog, sizeof(prog), "Đã đọc %d%% · %s", st->continue_pct,
                 st->continue_sub);
    } else {
        snprintf(prog, sizeof(prog), "Đã đọc %d%%", st->continue_pct);
    }
    char pbuf[96];
    text_truncate(&vi_regular_14, prog, pbuf, sizeof(pbuf), tw);
    text_draw_top(fb, &vi_regular_14, lx, r.y + 150, pbuf, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);

    draw_progress_bar(fb, lx, r.y + 190, tw, 10, st->continue_pct);

    ui_rect_t btn = {lx, r.y + r.h - pad - 48, 178, 48};
    fb_fill_round_rect(fb, btn.x, btn.y, btn.w, btn.h, 24, FB_GRAY_BLACK);
    text_draw_in_box(fb, btn.x, btn.y, btn.w, btn.h, "Đọc tiếp",
                     FB_GRAY_WHITE, FB_GRAY_BLACK);
}

static void render_lib_pill(fb_t *fb, ui_rect_t r, const char *label,
                            bool highlighted) {
    fb_fill_round_rect(fb, r.x, r.y, r.w, r.h, 20, FB_GRAY_WHITE);
    fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 20, highlighted ? 4 : 2,
                       FB_GRAY_BLACK);
    text_draw_in_box(fb, r.x, r.y, r.w, r.h, label, FB_GRAY_BLACK,
                     FB_GRAY_WHITE);
}

static void render_recent_book(fb_t *fb, const ui_state_t *st, int slot_idx,
                               ui_rect_t r, bool highlighted) {
    const ui_recent_book_t *b = &st->recent[slot_idx];
    if (!b->valid) {
        if (highlighted) {
            fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 10, 4, FB_GRAY_BLACK);
        } else if (slot_idx == 0 && st->book_count == 0) {
            fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 10, 2, 11);
            text_draw_in_box(fb, r.x + 10, r.y + 10, r.w - 20, r.h - 20,
                             "Chưa có sách trên thẻ", FB_GRAY_BLACK,
                             FB_GRAY_WHITE);
        }
        return;
    }

    fb_draw_round_rect(fb, r.x, r.y, r.w, r.h, 10, 2, 10);
    if (highlighted) {
        fb_draw_round_rect(fb, r.x - 4, r.y - 4, r.w + 8, r.h + 8, 12, 4,
                           FB_GRAY_BLACK);
    }

    ui_rect_t cov = {r.x + 10, r.y + 10, r.w - 20, 270};
    bool have_cover = paint_recent_cover(fb, slot_idx, cov);
    if (!have_cover) {
        fb_fill_rect(fb, cov.x, cov.y, cov.w, cov.h, 14);
        fb_draw_rect(fb, cov.x, cov.y, cov.w, cov.h, 2, FB_GRAY_BLACK);
        const char *tag = b->is_epub ? "EPUB" : "TXT";
        int tw = text_width(&vi_regular_14, tag);
        fb_fill_rect(fb, cov.x + 8, cov.y + 8, tw + 14, 34, FB_GRAY_BLACK);
        text_draw_top(fb, &vi_regular_14, cov.x + 15, cov.y + 8, tag,
                      FB_GRAY_WHITE, FB_GRAY_BLACK, 0);
        text_draw_in_box(fb, cov.x + 6, cov.y + 52, cov.w - 12, cov.h - 90,
                         b->title, FB_GRAY_BLACK, 14);
    }

    if (b->pct > 0) {
        char bstr[12];
        if (b->pct >= 100) {
            snprintf(bstr, sizeof(bstr), "Xong");
        } else {
            snprintf(bstr, sizeof(bstr), "%d%%", b->pct);
        }
        int bw = text_width(&vi_regular_14, bstr) + 12;
        int bh = 32;
        int bx = cov.x + cov.w - bw - 6;
        int by = cov.y + cov.h - bh - 6;
        fb_fill_rect(fb, bx, by, bw, bh, FB_GRAY_BLACK);
        text_draw_top(fb, &vi_regular_14, bx + 6, by - 1, bstr,
                      FB_GRAY_WHITE, FB_GRAY_BLACK, 0);
    }

    int bar_y = cov.y + cov.h + 8;
    draw_progress_bar(fb, cov.x, bar_y, cov.w, 8, b->pct);
    text_draw_2lines(fb, &vi_regular_14, cov.x, bar_y + 16, cov.w, b->title,
                     FB_GRAY_BLACK, FB_GRAY_WHITE);
}

static const char *const TILE_LABELS[TILE_COUNT] = {
    "Đọc tiếp", "Thư viện", "Truyền file", "Đèn", "WiFi", "Bluetooth", "Cài đặt",
};

const char *ui_tile_label(tile_id_t id) {
    if (id < 0 || id >= TILE_COUNT) {
        return "?";
    }
    return TILE_LABELS[id];
}

// Dòng trạng thái của 1 tile (tối đa 2 dòng cho tile 2x2 WiFi/BT).
// Mọi dòng đều vẽ MỰC ĐEN ĐẬM ở tầng render này — xem render_home_tile.
static void tile_status(const ui_state_t *st, const home_tile_t *d,
                        char *out, size_t out_size, char *out2,
                        size_t out2_size) {
    out[0] = '\0';
    if (out2) {
        out2[0] = '\0';
    }
    switch (d->id) {
        case HT_LIBRARY:
            if (st->book_count > 0) {
                snprintf(out, out_size, "%d cuốn sách", st->book_count);
            } else {
                snprintf(out, out_size, "Chạm để mở");
            }
            break;
        case HT_RECENT:
            if (st->continue_pct >= 0) {
                text_truncate(&vi_regular_14, st->continue_title, out,
                              out_size, 276);
            } else {
                snprintf(out, out_size, "Chưa có sách");
            }
            break;
        case HT_NEWBOOKS:
            snprintf(out, out_size, "Mới chép vào thẻ");
            break;
        case HT_WIFI_MINI:
            if (!st->wifi_on) {
                snprintf(out, out_size, "Đang tắt");
            } else if (st->wifi_ssid[0]) {
                snprintf(out, out_size, "%s", st->wifi_ssid);
            } else if (st->wifi_line[0]) {
                snprintf(out, out_size, "%s", st->wifi_line);
            } else {
                snprintf(out, out_size, "Đang bật");
            }
            break;
        case HT_LIGHT_MINI:
            /* Nae 30/11: ô 1x1 chỉ chứa ~112 px chữ; "Sáng 14/24" bị cắt. */
            if (st->brightness > 0) {
                snprintf(out, out_size, "Sáng %d/%d", st->brightness,
                         UI_LEVEL_MAX);
            } else {
                snprintf(out, out_size, "Đang tắt");
            }
            break;
        case HT_BOOKMARKS:
            snprintf(out, out_size, "%s",
                     st->book_open ? "Của sách đang đọc" : "Chưa mở sách");
            break;
        case HT_TOC:
            snprintf(out, out_size, "%s",
                     st->book_open ? "Mục lục sách" : "Chưa mở sách");
            break;
        case HT_USB:
            snprintf(out, out_size, "Cắm cáp để máy tính thấy thẻ SD");
            break;
        case HT_WEBFILE:
            snprintf(out, out_size, "%s",
                     st->webfile_line[0] ? st->webfile_line
                                         : "Mở trang web cùng mạng WiFi");
            break;
        case HT_PORTAL:
            snprintf(out, out_size, "%s",
                     st->portal_line[0] ? st->portal_line
                                        : "Đẩy sách từ web portal");
            break;
        case HT_PHONE:
            snprintf(out, out_size, "%s",
                     st->phone_line[0] ? st->phone_line
                                       : "Phát WiFi cho điện thoại");
            break;
        case HT_CLOUD:
            snprintf(out, out_size, "%s",
                     st->cloud_line[0] ? st->cloud_line : "OneDrive");
            break;
        case HT_TSTATUS:
            snprintf(out, out_size, "%s",
                     st->webfile_on && st->webfile_line[0]
                         ? st->webfile_line
                         : (st->portal_line[0] ? st->portal_line
                                               : "Chưa có lần truyền nào"));
            break;
        case HT_NETINFO:
            snprintf(out, out_size, "%s",
                     st->wifi_line[0] ? st->wifi_line : "Đang tắt");
            break;
        case HT_WIFI:
            if (st->wifi_on && st->wifi_line[0]) {
                snprintf(out, out_size, "%s", st->wifi_line);
            } else {
                snprintf(out, out_size, "%s",
                         st->wifi_on ? "Đang bật · chưa nối" : "Đang tắt");
            }
            break;
        case HT_BT:
            if (st->bt_line[0]) {
                snprintf(out, out_size, "%s", st->bt_line);
            } else {
                snprintf(out, out_size, "%s",
                         st->bt_on ? "Đang bật" : "Đang tắt");
            }
            break;
        case HT_BATT2:
            if (st->battery_pct >= 0) {
                snprintf(out, out_size, "Dung lượng còn %d%%", st->battery_pct);
            } else {
                snprintf(out, out_size, "Chưa đọc được gauge pin");
            }
            break;
        case HT_DATETIME:
            snprintf(out, out_size, "%s · %s%s%s",
                     st->date_str[0] ? st->date_str : "--/--",
                     st->clock_str,
                     st->tz_line[0] ? " · " : "",
                     st->tz_line[0] ? st->tz_line : "");
            break;
        case HT_IDLE:
            if (st->idle_line[0]) {
                snprintf(out, out_size, "%s", st->idle_line);
                for (char *p = out; *p; p++) {
                    if (*p == '\n') *p = ' ';
                }
            } else {
                snprintf(out, out_size, "Thang tự tắt máy");
            }
            break;
        case HT_ABOUT:
        case HT_ABOUT2:
            snprintf(out, out_size, "%s",
                     st->about_line[0] ? st->about_line
                                       : "Phiên bản máy");
            break;
        case HT_SETTINGS:
            snprintf(out, out_size, "Tự tắt, khoá, múi giờ, làm mới");
            break;
        case HT_BUTTONS:
            snprintf(out, out_size, "Nút âm lượng và phím mặt trước");
            break;
        case HT_FONT:
            snprintf(out, out_size, "Chọn font đọc trong thẻ SD");
            break;
        case HT_TOUCHMAP:
            snprintf(out, out_size, "Mẫu Kindle / Neo Reader");
            break;
        case HT_OTA:
            snprintf(out, out_size, "Kiểm tra & cập nhật OTA qua WiFi");
            break;
        case HT_KBLANG:
            snprintf(out, out_size, "Kiểu gõ: %s (chạm để đổi)",
                     st->kblang_line[0] ? st->kblang_line : "EN / Telex / VNI");
            break;
        case HT_THEME:
            snprintf(out, out_size, "Màn chính: %s (chạm để đổi)",
                     st->theme_line[0] ? st->theme_line : "Tenor");
            break;
        case HT_SLEEPSCR:
            snprintf(out, out_size, "Chế độ: %s (chạm để đổi)",
                     st->sleepscr_line[0] ? st->sleepscr_line
                                          : "Bìa / đồng hồ");
            break;
        default:
            break;
    }
}

// Hàng Đèn nền (tab Thiết bị): trái ghi tiêu đề + 1 dòng thông số Sáng/Vàng,
// phải có [−], [+] và công tắc Bật/Tắt bo tròn. Chạm [−]/[+]: chỉnh nhanh;
// chạm phần còn lại của hàng: 1 chạm bật/tắt, đúp mở trang Đèn.
static void render_lightbar(fb_t *fb, const ui_state_t *st,
                            const home_tile_t *d, ui_rect_t r,
                            bool highlighted) {
    ui_draw_card_box(fb, r, highlighted, false);

    ui_rect_t minus = lightbar_btn_rect(d, false);
    ui_rect_t plus = lightbar_btn_rect(d, true);
    ui_rect_t tog = lightbar_toggle_rect(r);

    int text_x = r.x + 20;
    int text_w = minus.x - text_x - 14;
    if (text_w < 80) text_w = 80;

    char tbuf[48];
    text_truncate(&vi_bold_17, d->label, tbuf, sizeof(tbuf), text_w);
    text_draw_top(fb, &vi_bold_17, text_x, r.y + 18, tbuf,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    char sub[64], sbuf[64];
    if (st->brightness > 0) {
        snprintf(sub, sizeof(sub), "Sáng %d/%d · Vàng %d/%d",
                 st->brightness, UI_LEVEL_MAX, st->warmth, UI_LEVEL_MAX);
    } else {
        snprintf(sub, sizeof(sub), "Đang tắt · Vàng %d/%d",
                 st->warmth, UI_LEVEL_MAX);
    }
    text_truncate(&vi_regular_14, sub, sbuf, sizeof(sbuf), text_w);
    text_draw_top(fb, &vi_regular_14, text_x, r.y + 62, sbuf,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);

    ui_draw_pill(fb, minus, "−", false, false);
    ui_draw_pill(fb, plus, "+", false, false);
    ui_draw_toggle_pill(fb, tog, st->brightness > 0);
}

#include "ui_themes.inc"

// Vẽ 1 tile/hàng trang chính. Tab Đọc giữ nguyên phong cách đã duyệt;
// các tab Truyền / Thiết bị / Cài đặt dùng hàng bo góc viền mảnh kiểu
// danh sách LeafHome/Kindle.
static void render_home_tile(fb_t *fb, const ui_state_t *st,
                             const home_tile_t *d, int idx) {
    ui_rect_t r = home_tile_rect_of(d);
    bool highlighted = (st->highlight == idx);
    if (d->id == HT_CONTINUE) {
        render_hero(fb, st, r, highlighted);
        return;
    }
    if (d->id == HT_LIB_BTN) {
        render_lib_pill(fb, r, d->label, highlighted);
        return;
    }
    if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
        render_recent_book(fb, st, (int)(d->id - HT_RECENT_0), r, highlighted);
        return;
    }
    if (d->id == HT_LIGHTBAR) {
        render_lightbar(fb, st, d, r, highlighted);
        return;
    }

    char s1[96], s2[96];
    tile_status(st, d, s1, sizeof(s1), s2, sizeof(s2));

    if (d->tab != TAB_DOC) {
        if (d->id == HT_WIFI) {
            ui_draw_toggle_row(fb, r, d->label, s1, st->wifi_on, highlighted);
            return;
        }
        if (d->id == HT_BT) {
            ui_draw_toggle_row(fb, r, d->label, s1, st->bt_on, highlighted);
            return;
        }
        const char *right = NULL;
        char rbuf[32];
        if (d->id == HT_BATT2) {
            if (st->battery_pct >= 0) {
                snprintf(rbuf, sizeof(rbuf), "%d%%", st->battery_pct);
            } else {
                snprintf(rbuf, sizeof(rbuf), "--");
            }
            right = rbuf;
        } else if (d->id == HT_SLEEPSCR) {
            right = st->sleepscr_line[0] ? st->sleepscr_line : "Đổi";
        } else if (d->id == HT_KBLANG) {
            right = st->kblang_line[0] ? st->kblang_line : "Đổi";
        } else if (d->id == HT_THEME) {
            right = "Đổi";
        } else if (d->id == HT_WEBFILE) {
            right = st->webfile_on ? "Đang bật >" : ">";
        } else if (d->id == HT_NETINFO) {
            right = st->wifi_on ? "Đang bật >" : ">";
        } else if (d->page != PAGE_HOME || d->act != HOME_ACT_NONE) {
            right = ">";
        }
        ui_draw_row(fb, r, d->label, s1, right, highlighted, false);
        return;
    }

    // Tab Đọc (giữ nguyên)
    draw_card(fb, r, FB_GRAY_WHITE, 3);
    if (highlighted) {
        fb_draw_rect(fb, r.x + 6, r.y + 6, r.w - 12, r.h - 12, 6,
                     FB_GRAY_BLACK);
    }
    char lbuf[64];
    text_truncate(&vi_bold_17, d->label, lbuf, sizeof(lbuf), r.w - 36);
    int label_y = (r.h < 120) ? (r.y + 10) : (r.y + 16);
    int status_y1 = (r.h < 120) ? (r.y + 50) : (r.y + r.h - 46);
    text_draw_top(fb, &vi_bold_17, r.x + 18, label_y, lbuf,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    if (s1[0]) {
        char tbuf[96];
        text_truncate(&vi_regular_14, s1, tbuf, sizeof(tbuf), r.w - 36);
        text_draw_top(fb, &vi_regular_14, r.x + 18, status_y1, tbuf,
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    }
}

void ui_render_home(fb_t *fb, const ui_state_t *st) {
    fb_clear(fb, FB_GRAY_WHITE);
    s_cover_drawn_n = 0;
    bool hub = theme_is_hub(s_theme);
    int ds = dock_style_of(s_theme);
    if (hub) {
        /* không thanh đáy */
    } else if (ds < 0) {
        render_tab_strip(fb, st);
    } else {
        render_dock_flat(fb, st, ds);
    }
    if (st->active_tab == TAB_DOC && doc_table(&(int){0})) {
        theme_render_doc(fb, st, s_theme);
        return;
    }
    if (hub) {
        theme_hub_header(fb, st, s_theme);
    } else {
        render_status_bar(fb, st);
    }
    if (st->active_tab == TAB_DOC) {
        text_draw_top(fb, &vi_regular_14, MARGIN, 72, "ĐANG ĐỌC GẦN ĐÂY",
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        if (st->book_count > 0) {
            char cnt[32];
            snprintf(cnt, sizeof(cnt), "%d cuốn sách", st->book_count);
            text_draw_right(fb, &vi_regular_14, FB_W - MARGIN, 72, cnt,
                            FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        }
        text_draw_top(fb, &vi_regular_14, MARGIN, 402, "SÁCH MỞ GẦN ĐÂY",
                      FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    } else if (st->active_tab == TAB_TRUYEN) {
        ui_draw_section(fb, MARGIN, 74, CONTENT_W, "CHÉP SÁCH TRỰC TIẾP", NULL);
        ui_draw_section(fb, MARGIN, 424, CONTENT_W, "ĐỒNG BỘ QUA MẠNG", NULL);
        ui_draw_section(fb, MARGIN, 672, CONTENT_W, "MẠNG & TRẠNG THÁI", NULL);
    } else if (st->active_tab == TAB_THIETBI) {
        ui_draw_section(fb, MARGIN, 74, CONTENT_W, "ĐÈN & KẾT NỐI",
                        "Đúp: mở trang");
        ui_draw_section(fb, MARGIN, 448, CONTENT_W, "HỆ THỐNG", NULL);
    } else if (st->active_tab == TAB_CAI_DAT) {
        ui_draw_section(fb, MARGIN, 74, CONTENT_W, "ĐỌC SÁCH & ĐIỀU KHIỂN", NULL);
        ui_draw_section(fb, MARGIN, 404, CONTENT_W, "HỆ THỐNG & GIAO DIỆN", NULL);
        ui_draw_section(fb, MARGIN, 830, CONTENT_W, "PHẦN MỀM & THÔNG TIN", NULL);
    }
    int n = ui_home_tile_count(st->active_tab);
    for (int idx = 0; idx < n; idx++) {
        render_home_tile(fb, st, home_tile_at(st->active_tab, idx), idx);
    }
    if (s_theme == UI_THEME_DARK) {
        /* Tối: đảo cả trang, rồi đảo lại ô bìa để ảnh không thành âm bản. */
        invert_all(fb);
        for (int i = 0; i < s_cover_drawn_n; i++) {
            invert_rect(fb, s_cover_drawn[i]);
        }
    }
}

// ---------------------------------------------------------------- trang đèn
static ui_rect_t slider_minus_rect(int i) {
    ui_rect_t r = {MARGIN + 18, SLIDER_CTRL_Y(i), BTN_SIZE, BTN_SIZE};
    return r;
}
static ui_rect_t slider_plus_rect(int i) {
    ui_rect_t r = {FB_W - MARGIN - 18 - BTN_SIZE, SLIDER_CTRL_Y(i), BTN_SIZE, BTN_SIZE};
    return r;
}
static ui_rect_t slider_track_rect(int i) {
    ui_rect_t r = {142, SLIDER_CTRL_Y(i) + (BTN_SIZE - TRACK_H) / 2, 400, TRACK_H};
    return r;
}
static ui_rect_t slider_track_hit_rect(int i) {
    ui_rect_t r = {130, SLIDER_CTRL_Y(i), 424, BTN_SIZE};
    return r;
}

ui_rect_t ui_light_region(light_hit_t hit) {
    switch (hit) {
        case LIGHT_HIT_BACK: return BACK_RECT;
        case LIGHT_HIT_BRIGHT_MINUS: return slider_minus_rect(0);
        case LIGHT_HIT_BRIGHT_PLUS: return slider_plus_rect(0);
        case LIGHT_HIT_BRIGHT_TRACK: return slider_track_hit_rect(0);
        case LIGHT_HIT_WARM_MINUS: return slider_minus_rect(1);
        case LIGHT_HIT_WARM_PLUS: return slider_plus_rect(1);
        case LIGHT_HIT_WARM_TRACK: return slider_track_hit_rect(1);
        default: break;
    }
    ui_rect_t none = {0, 0, 0, 0};
    return none;
}

ui_rect_t ui_light_slider_rect(int slider) {
    ui_rect_t r = {MARGIN, SLIDER_CARD_Y(slider), CONTENT_W, SLIDER_CARD_H};
    return r;
}

light_hit_t ui_light_hit(int x, int y) {
    // Thứ tự: nút − / + trước, thang sau (vùng thang rộng hơn, ôm cả núm).
    static const light_hit_t order[] = {
        LIGHT_HIT_BACK,
        LIGHT_HIT_BRIGHT_MINUS, LIGHT_HIT_BRIGHT_PLUS, LIGHT_HIT_BRIGHT_TRACK,
        LIGHT_HIT_WARM_MINUS, LIGHT_HIT_WARM_PLUS, LIGHT_HIT_WARM_TRACK,
    };
    for (unsigned i = 0; i < sizeof(order) / sizeof(order[0]); i++) {
        if (ui_rect_contains(ui_light_region(order[i]), x, y)) {
            return order[i];
        }
    }
    return LIGHT_HIT_NONE;
}

int ui_light_track_level(int slider, int x) {
    ui_rect_t t = slider_track_rect(slider);
    int rel = x - t.x;
    if (rel < 0) rel = 0;
    if (rel > t.w) rel = t.w;
    return (rel * UI_LEVEL_MAX + t.w / 2) / t.w;
}

static void render_slider(fb_t *fb, int i, const char *label, int level) {
    ui_rect_t card = ui_light_slider_rect(i);
    ui_draw_card_box(fb, card, false, false);

    char buf[16];
    snprintf(buf, sizeof(buf), "%d / %d", level, UI_LEVEL_MAX);
    text_draw_top(fb, &vi_bold_17, card.x + 20, SLIDER_LABEL_TOP(i), label,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    text_draw_right(fb, &vi_regular_14, card.x + card.w - 20,
                    SLIDER_LABEL_TOP(i) + 4, buf, FB_GRAY_BLACK,
                    FB_GRAY_WHITE, 0);

    ui_rect_t minus = slider_minus_rect(i);
    ui_rect_t plus = slider_plus_rect(i);
    ui_rect_t track = slider_track_rect(i);
    ui_draw_pill(fb, minus, "−", false, false);
    ui_draw_pill(fb, plus, "+", false, false);

    fb_fill_rect(fb, track.x, track.y, track.w, track.h, 12);
    int fill_w = track.w * level / UI_LEVEL_MAX;
    if (fill_w > 0) {
        fb_fill_rect(fb, track.x, track.y, fill_w, track.h, FB_GRAY_BLACK);
    }
    int knob_x = track.x + fill_w;
    int knob_y = track.y + track.h / 2;
    fb_fill_circle(fb, knob_x, knob_y, 17, FB_GRAY_BLACK);
    fb_fill_circle(fb, knob_x, knob_y, 7, FB_GRAY_WHITE);
}

void ui_render_light(fb_t *fb, const ui_state_t *st) {
    ui_draw_header(fb, "Đèn nền", st->brightness > 0 ? "Đang bật" : "Đang tắt");
    ui_draw_section(fb, MARGIN, 134, CONTENT_W, "ĐIỀU CHỈNH ĐỘ SÁNG & MÀU", NULL);
    render_slider(fb, 0, "Độ sáng", st->brightness);
    render_slider(fb, 1, "Độ vàng", st->warmth);

    ui_rect_t note_card = {MARGIN, 574, CONTENT_W, 128};
    ui_draw_card_box(fb, note_card, false, false);
    int ny = text_draw_wrapped(
        fb, &vi_regular_14, note_card.x + 20, note_card.y + 20,
        note_card.w - 40, vi_regular_14.advance_y, 2,
        "Chạm thang để chọn mức, hoặc bấm − / +.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
    text_draw_wrapped(
        fb, &vi_regular_14, note_card.x + 20, ny + 6, note_card.w - 40,
        vi_regular_14.advance_y, 2,
        "Máy tự nhớ mức đèn cho lần mở sau.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
}

// ---------------------------------------------------------------- trang placeholder
// Trang tạm cho tile chưa có chức năng thật: tiêu đề = nhãn tile, nút
// Back ở góc trên-trái (cùng hình học với trang đèn), vài dòng ghi chú.
static void ui_render_placeholder(fb_t *fb, const ui_state_t *st) {
    const char *label = ui_tile_label(st->placeholder_tile);
    ui_draw_header(fb, label, NULL);
    ui_rect_t card = {MARGIN, 160, CONTENT_W, 200};
    ui_draw_card_box(fb, card, false, false);
    int y = text_draw_wrapped(
        fb, &vi_bold_17, card.x + 20, card.y + 24, card.w - 40,
        vi_bold_17.advance_y, 2, "Tính năng này chưa làm.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
    text_draw_wrapped(
        fb, &vi_regular_14, card.x + 20, y + 10, card.w - 40,
        vi_regular_14.advance_y, 2, "Chạm ← ở góc trên-trái để quay lại.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
}

// ---------------------------------------------------------------- chung
void ui_render(fb_t *fb, const ui_state_t *st) {
    if (st->page == PAGE_LIGHT) {
        ui_render_light(fb, st);
    } else if (st->page == PAGE_PLACEHOLDER) {
        ui_render_placeholder(fb, st);
    } else {
        ui_render_home(fb, st);
    }
}

static bool set_level(int *level, int v) {
    if (v < 0) v = 0;
    if (v > UI_LEVEL_MAX) v = UI_LEVEL_MAX;
    if (*level == v) {
        return false;
    }
    *level = v;
    return true;
}

bool ui_handle_tap(ui_state_t *st, int x, int y) {
    if (st->page == PAGE_HOME) {
        // 1) Dải tab trước (hit-test 2 tầng — TAB-UI-SPEC mục 5.2).
        //    Kiểu hub: không có dải, "← Trang chính" ở mục con về tab Đọc.
        int t = ui_home_hit_tab(x, y);
        if (theme_is_hub(s_theme) && st->active_tab != TAB_DOC &&
            ui_rect_contains(HUB_BACK, x, y)) {
            t = TAB_DOC;
        }
        if (t >= 0) {
            if (t == st->active_tab) {
                return false;
            }
            st->tab_highlight[st->active_tab] = st->highlight;
            st->active_tab = t;
            st->origin_tab = t;
            st->highlight = st->tab_highlight[t];
            st->home_action = HOME_ACT_TAB_SWITCHED;
            return true;
        }
        // 2) Tile trong tab đang hiện.
        int idx = ui_home_hit_tile(st->active_tab, x, y);
        if (idx < 0) {
            return false;
        }
        const home_tile_t *d = home_tile_at(st->active_tab, idx);
        if (!d) {
            return false;
        }
        // Tile Đèn nhanh: hai nút [−]/[+] xét TRƯỚC thân tile.
        if (d->id == HT_LIGHTBAR) {
            if (ui_rect_contains(lightbar_btn_rect(d, false), x, y)) {
                st->home_action = HOME_ACT_BRIGHT_DOWN;
                return true;
            }
            if (ui_rect_contains(lightbar_btn_rect(d, true), x, y)) {
                st->home_action = HOME_ACT_BRIGHT_UP;
                return true;
            }
        }
        // Tile USB: main phải chạy start_usb_session (đóng sách,
        // unmount thẻ) — ui chỉ đặt cờ nhờ.
        if (d->act == HOME_ACT_USB_SESSION) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_USB_SESSION;
            return true;
        }
        if (d->id >= HT_RECENT_0 && d->id <= HT_RECENT_2) {
            int slot = (int)(d->id - HT_RECENT_0);
            if (slot < 0 || slot >= UI_HOME_RECENT_MAX ||
                !st->recent[slot].valid) {
                return false;
            }
            st->origin_tab = st->active_tab;
            st->home_recent_idx = slot;
            st->home_action = HOME_ACT_OPEN_RECENT;
            return true;
        }
        // Ô WiFi / Bluetooth / Đèn: chạm 1 lần bật/tắt, chạm đúp mở trang
        // cài đặt tương ứng (main xử lý cửa sổ đúp + hoàn lại nếu đúp).
        if (d->id == HT_WIFI || d->id == HT_WIFI_MINI) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_TILE_WIFI;
            return true;
        }
        if (d->id == HT_BT) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_TILE_BT;
            return true;
        }
        if (d->id == HT_LIGHT_MINI || d->id == HT_LIGHTBAR) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_TILE_LIGHT;
            return true;
        }
        if (d->id == HT_SLEEPSCR) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_CYCLE_SLEEPSCR;
            return true;
        }
        if (d->id == HT_KBLANG) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_CYCLE_KBLANG;
            return true;
        }
        if (d->id >= HT_GO_TRUYEN && d->id <= HT_GO_CAIDAT) {
            static const int GO[] = {TAB_TRUYEN, TAB_THIETBI, TAB_CAI_DAT};
            int g = GO[d->id - HT_GO_TRUYEN];
            st->tab_highlight[st->active_tab] = st->highlight;
            st->active_tab = g;
            st->origin_tab = g;
            st->highlight = st->tab_highlight[g];
            st->home_action = HOME_ACT_TAB_SWITCHED;
            return true;
        }
        if (d->id == HT_THEME) {
            st->origin_tab = st->active_tab;
            st->home_action = HOME_ACT_CYCLE_THEME;
            return true;
        }
        if (d->page != PAGE_HOME) {
            // Đánh dấu / Mục lục chỉ có nghĩa khi sách đang mở.
            if ((d->id == HT_BOOKMARKS || d->id == HT_TOC) &&
                !st->book_open) {
                return false;
            }
            st->origin_tab = st->active_tab;
            st->page = d->page;
            return true;
        }
        return false;  // tile thông tin / chưa có trang đích
    }
    if (st->page == PAGE_PLACEHOLDER) {
        if (ui_rect_contains(ui_back_rect(), x, y)) {
            st->page = PAGE_HOME;
            return true;
        }
        return false;
    }
    // PAGE_LIGHT
    switch (ui_light_hit(x, y)) {
        case LIGHT_HIT_BACK:
            st->page = PAGE_HOME;
            return true;
        case LIGHT_HIT_BRIGHT_MINUS: return set_level(&st->brightness, st->brightness - 1);
        case LIGHT_HIT_BRIGHT_PLUS: return set_level(&st->brightness, st->brightness + 1);
        case LIGHT_HIT_BRIGHT_TRACK: return set_level(&st->brightness, ui_light_track_level(0, x));
        case LIGHT_HIT_WARM_MINUS: return set_level(&st->warmth, st->warmth - 1);
        case LIGHT_HIT_WARM_PLUS: return set_level(&st->warmth, st->warmth + 1);
        case LIGHT_HIT_WARM_TRACK: return set_level(&st->warmth, ui_light_track_level(1, x));
        default:
            return false;
    }
}
