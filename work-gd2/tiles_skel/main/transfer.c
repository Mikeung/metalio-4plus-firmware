// transfer.c — xem transfer.h. Phong cách vẽ bám library/readcfg
// (tiêu đề + "←", hàng viền xám).
#include "transfer.h"

#include <stdio.h>
#include <string.h>

#include "devcode.h"
#include "esp_log.h"
#include "fonts.h"
#include "mirror.h"
#include "onedrive.h"
#include "phonelink.h"
#include "portal_client.h"
#include "text.h"
#include "ui.h"
#include "usb_msc.h"
#include "webfile.h"
#include "wifi_manager.h"

static const char *TAG = "transfer";

#define TR_MARGIN UI_MARGIN
#define TR_CONTENT_W UI_CONTENT_W
#define TR_ROW_TOP 166
#define TR_ROW_H 120
#define TR_ROW_GAP 16

static ui_rect_t row_rect(int i) {
    ui_rect_t r = {TR_MARGIN, TR_ROW_TOP + i * (TR_ROW_H + TR_ROW_GAP),
                   TR_CONTENT_W, TR_ROW_H};
    return r;
}

void transfer_render(fb_t *fb) {
    ui_draw_header(fb, "Truyền sách", NULL);
    ui_draw_section(fb, TR_MARGIN, 130, TR_CONTENT_W,
                    "CHỌN PHƯƠNG THỨC TRUYỀN", NULL);
    ui_draw_row(fb, row_rect(0), "Chép qua cáp USB",
                "USB Mass Storage: máy tính thấy thẻ SD như ổ đĩa", ">",
                false, false);
    char wifi_sub[96];
    if (webfile_active()) {
        char ip[16] = "?";
        wifi_manager_get_ip(ip, sizeof(ip));
        snprintf(wifi_sub, sizeof(wifi_sub), "Đang chạy: http://%s:%d", ip,
                 WEBFILE_PORT);
    } else {
        snprintf(wifi_sub, sizeof(wifi_sub),
                 "Mở trang web trên điện thoại/máy tính cùng WiFi");
    }
    ui_draw_row(fb, row_rect(1), "Gửi qua WiFi", wifi_sub, ">", false, false);
    char portal_sub[96];
    if (portal_key_mismatch()) {
        snprintf(portal_sub, sizeof(portal_sub),
                 "Mã máy: %s — lỗi 409 (key_mismatch)", device_code());
    } else if (portal_is_registered()) {
        snprintf(portal_sub, sizeof(portal_sub), "Mã máy: %s (đã đăng ký)",
                 device_code());
    } else {
        snprintf(portal_sub, sizeof(portal_sub),
                 "Mã máy: %s (bật WiFi để đăng ký)", device_code());
    }
    ui_draw_row(fb, row_rect(2), "Nhận sách qua Portal", portal_sub, ">",
                false, false);
    char phone_sub[96];
    if (phonelink_is_active()) {
        snprintf(phone_sub, sizeof(phone_sub), "Đang bật: %s",
                 phonelink_ssid());
    } else {
        snprintf(phone_sub, sizeof(phone_sub),
                 "Máy phát WiFi riêng, điện thoại nối vào quản lý");
    }
    ui_draw_row(fb, row_rect(3), "Kết nối với điện thoại", phone_sub, ">",
                false, false);
    char cloud_sub[96];
    if (onedrive_is_linked()) {
        snprintf(cloud_sub, sizeof(cloud_sub), "OneDrive: %s",
                 onedrive_account());
    } else if (!onedrive_configured()) {
        snprintf(cloud_sub, sizeof(cloud_sub),
                 "OneDrive: chưa cấu hình client_id");
    } else {
        snprintf(cloud_sub, sizeof(cloud_sub), "OneDrive: chưa liên kết");
    }
    ui_draw_row(fb, row_rect(4), "Đồng bộ Cloud (OneDrive)", cloud_sub, ">",
                false, false);
    text_draw_wrapped(
        fb, &vi_regular_14, TR_MARGIN, 1060, TR_CONTENT_W,
        vi_regular_14.advance_y, 3,
        "Sách chép vào thư mục gốc của thẻ hoặc thư mục Books sẽ tự xuất "
        "hiện trong Thư viện.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
}

transfer_action_t transfer_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return TR_ACT_BACK;
    }
    if (ui_rect_contains(row_rect(0), x, y)) {
        ESP_LOGI(TAG, "USB MSC: nguoi dung chon chep qua cap USB — "
                      "main se thu bat dau phien");
        return TR_ACT_OPEN_USB;
    }
    if (ui_rect_contains(row_rect(1), x, y)) {
        ESP_LOGI(TAG, "truyen qua WiFi: mo trang may chu webfile");
        return TR_ACT_OPEN_WIFI;
    }
    if (ui_rect_contains(row_rect(2), x, y)) {
        ESP_LOGI(TAG, "nhan qua Portal: mo trang Portal (GD5-D)");
        return TR_ACT_OPEN_PORTAL;
    }
    if (ui_rect_contains(row_rect(3), x, y)) {
        ESP_LOGI(TAG, "ket noi dien thoai: mo trang phien SoftAP "
                      "(6.18)");
        return TR_ACT_OPEN_PHONE;
    }
    if (ui_rect_contains(row_rect(4), x, y)) {
        ESP_LOGI(TAG, "dong bo cloud: mo trang OneDrive mirror "
                      "(GD5-E)");
        return TR_ACT_OPEN_CLOUD;
    }
    return TR_ACT_NONE;
}

/* --- Trang con USB: trang thai phien MSC --------------------------- */
static char s_usb_error[128];

void transfer_usb_set_error(const char *msg) {
    snprintf(s_usb_error, sizeof(s_usb_error), "%s", msg ? msg : "");
    if (s_usb_error[0]) {
        ESP_LOGW(TAG, "USB MSC: trang thai loi — %s", s_usb_error);
    }
}

void transfer_render_usb(fb_t *fb) {
    ui_draw_header(fb, "Chép qua cáp USB",
                   usb_msc_active() ? "Đang bật" : NULL);
    ui_draw_section(fb, TR_MARGIN, 128, TR_CONTENT_W, "TRẠNG THÁI KẾT NỐI",
                    NULL);
    ui_rect_t st_card = {TR_MARGIN, 162, TR_CONTENT_W, 174};
    ui_draw_card_box(fb, st_card, false, false);
    const int cx = st_card.x + 20;
    const int cw = st_card.w - 40;
    int y = st_card.y + 18;

    if (usb_msc_active()) {
        y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                              vi_bold_17.advance_y, 2,
                              "Đang nối USB — chép sách vào thẻ.",
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
        y += 8;
        char st[96];
        snprintf(st, sizeof(st), "Trạng thái: %s",
                 usb_msc_host_attached()
                     ? "máy tính đã nhận ổ đĩa (tự thoát sau 3p rỗi)"
                     : "đang chờ máy tính kết nối (tự thoát sau 20s)…");
        text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                          vi_regular_14.advance_y, 2, st, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);

        ui_draw_section(fb, TR_MARGIN, 356, TR_CONTENT_W, "HƯỚNG DẪN", NULL);
        ui_rect_t guide = {TR_MARGIN, 390, TR_CONTENT_W, 290};
        ui_draw_card_box(fb, guide, false, false);
        int gy = text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, guide.y + 20, guide.w - 40,
            vi_regular_14.advance_y, 3,
            "Chép file .txt / .epub vào thư mục gốc của thẻ hoặc thư mục "
            "Books.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, gy + 14, guide.w - 40,
            vi_regular_14.advance_y, 4,
            "Kết thúc: eject an toàn ổ đĩa trên máy tính, hoặc nhấn nút bất "
            "kỳ trên máy, hoặc chạm ←. Sau khi kết thúc, máy tự quét lại thư "
            "viện.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        return;
    }

    y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw, vi_bold_17.advance_y, 2,
                          "Không bật được USB Mass Storage.", FB_GRAY_BLACK,
                          FB_GRAY_WHITE);
    if (s_usb_error[0]) {
        text_draw_wrapped(fb, &vi_regular_14, cx, y + 8, cw,
                          vi_regular_14.advance_y, 2, s_usb_error,
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    }
    ui_draw_section(fb, TR_MARGIN, 356, TR_CONTENT_W, "KHẮC PHỤC & DỰ PHÒNG",
                    NULL);
    ui_rect_t guide = {TR_MARGIN, 390, TR_CONTENT_W, 300};
    ui_draw_card_box(fb, guide, false, false);
    int gy = text_draw_wrapped(
        fb, &vi_regular_14, guide.x + 20, guide.y + 20, guide.w - 40,
        vi_regular_14.advance_y, 3,
        "Kiểm tra thẻ nhớ đã cắm và cáp USB nối đúng cổng dữ liệu, rồi quay "
        "lại thử lại.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
    text_draw_wrapped(
        fb, &vi_regular_14, guide.x + 20, gy + 14, guide.w - 40,
        vi_regular_14.advance_y, 4,
        "Cách chép sách dự phòng: tháo thẻ nhớ, cắm vào máy tính, chép "
        ".txt / .epub vào thư mục gốc hoặc thư mục Books, lắp lại thẻ.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
}

transfer_action_t transfer_usb_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return TR_ACT_USB_END;
    }
    return TR_ACT_NONE;
}

/* --- Trang con Truyền qua WiFi: máy chủ webfile (GĐ5-B) ------------ */
#define TR_WIFI_BTN_Y 720
#define TR_WIFI_BTN_H 96

static ui_rect_t wifi_btn_rect(void) {
    ui_rect_t r = {TR_MARGIN, TR_WIFI_BTN_Y, TR_CONTENT_W, TR_WIFI_BTN_H};
    return r;
}

void transfer_render_wifi(fb_t *fb) {
    bool active = webfile_active();
    ui_draw_header(fb, "Gửi sách qua WiFi", active ? "Đang chạy" : "Đang tắt");
    ui_draw_section(fb, TR_MARGIN, 128, TR_CONTENT_W, "MÁY CHỦ CHÉP SÁCH",
                    NULL);
    ui_rect_t st_card = {TR_MARGIN, 162, TR_CONTENT_W, active ? 168 : 136};
    ui_draw_card_box(fb, st_card, false, false);
    const int cx = st_card.x + 20;
    const int cw = st_card.w - 40;

    if (active) {
        char ip[16] = "?";
        wifi_manager_get_ip(ip, sizeof(ip));
        text_draw_top(fb, &vi_bold_17, cx, st_card.y + 18,
                      "Máy chủ đang chạy", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        char url[64];
        snprintf(url, sizeof(url), "http://%s:%d", ip, WEBFILE_PORT);
        text_draw_wrapped(fb, &vi_bold_21, cx, st_card.y + 70, cw,
                          vi_bold_21.advance_y, 2, url, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);

        ui_draw_section(fb, TR_MARGIN, 350, TR_CONTENT_W, "HƯỚNG DẪN", NULL);
        ui_rect_t guide = {TR_MARGIN, 384, TR_CONTENT_W, 290};
        ui_draw_card_box(fb, guide, false, false);
        int gy = text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, guide.y + 20, guide.w - 40,
            vi_regular_14.advance_y, 5,
            "Mở địa chỉ trên bằng trình duyệt của điện thoại hoặc máy tính "
            "cùng mạng WiFi, rồi tải file .epub/.txt lên. Sách vào thư mục "
            "Books và tự hiện trong Thư viện.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, gy + 12, guide.w - 40,
            vi_regular_14.advance_y, 2,
            "Máy chủ tự tắt khi WiFi mất hoặc khi bạn bấm Tắt.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
    } else {
        text_draw_top(fb, &vi_bold_17, cx, st_card.y + 18,
                      "Máy chủ đang tắt", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        text_draw_wrapped(
            fb, &vi_regular_14, cx, st_card.y + 68, cw,
            vi_regular_14.advance_y, 2,
            "Điều kiện: WiFi đang kết nối và thẻ SD đã cắm.", FB_GRAY_BLACK,
            FB_GRAY_WHITE);

        ui_draw_section(fb, TR_MARGIN, 318, TR_CONTENT_W, "HƯỚNG DẪN", NULL);
        ui_rect_t guide = {TR_MARGIN, 352, TR_CONTENT_W, 260};
        ui_draw_card_box(fb, guide, false, false);
        int gy = text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, guide.y + 20, guide.w - 40,
            vi_regular_14.advance_y, 3,
            "Bấm Bật máy chủ để chép sách từ trình duyệt trong cùng mạng "
            "WiFi — không cần cáp, không cần tháo thẻ nhớ.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        const char *err = webfile_last_error();
        if (err && err[0]) {
            text_draw_wrapped(fb, &vi_regular_14, guide.x + 20, gy + 14,
                              guide.w - 40, vi_regular_14.advance_y, 3, err,
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
        }
    }
    ui_draw_pill(fb, wifi_btn_rect(),
                 active ? "Tắt máy chủ" : "Bật máy chủ", !active, false);
}

transfer_action_t transfer_wifi_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return TR_ACT_SUB_BACK;
    }
    if (ui_rect_contains(wifi_btn_rect(), x, y)) {
        ESP_LOGI(TAG, "WiFi transfer: nguoi dung bam nut %s may chu",
                 webfile_active() ? "TAT" : "BAT");
        return TR_ACT_WIFI_TOGGLE;
    }
    return TR_ACT_NONE;
}

/* --- Trang con Kết nối với điện thoại: phiên SoftAP (6.18) --------- */
#define TR_PHONE_BTN_Y 850
#define TR_PHONE_BTN_H 96

static ui_rect_t phone_btn_rect(void) {
    ui_rect_t r = {TR_MARGIN, TR_PHONE_BTN_Y, TR_CONTENT_W, TR_PHONE_BTN_H};
    return r;
}

static char s_phone_note1[160];
static char s_phone_note2[160];

void transfer_phone_set_note(const char *line1, const char *line2) {
    snprintf(s_phone_note1, sizeof(s_phone_note1), "%s",
             line1 ? line1 : "");
    snprintf(s_phone_note2, sizeof(s_phone_note2), "%s",
             line2 ? line2 : "");
}

void transfer_render_phone(fb_t *fb) {
    bool active = phonelink_is_active();
    ui_draw_header(fb, "Kết nối điện thoại", active ? "Đang phát" : "Đang tắt");
    ui_draw_section(fb, TR_MARGIN, 128, TR_CONTENT_W,
                    active ? "THÔNG TIN MẠNG WIFI" : "TRẠNG THÁI KẾT NỐI",
                    NULL);
    if (active) {
        ui_rect_t info_card = {TR_MARGIN, 162, TR_CONTENT_W, 336};
        ui_draw_card_box(fb, info_card, false, false);
        const int cx = info_card.x + 20;
        const int cw = info_card.w - 40;
        int y = info_card.y + 16;
        char line[96];
        snprintf(line, sizeof(line), "Tên mạng (SSID): %s", phonelink_ssid());
        y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                              vi_bold_17.advance_y, 2, line, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
        y += 6;
        snprintf(line, sizeof(line), "Mật khẩu: %s", phonelink_password());
        y = text_draw_wrapped(fb, &vi_bold_21, cx, y, cw,
                              vi_bold_21.advance_y, 2, line, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
        y += 8;
        y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                              vi_regular_14.advance_y, 1,
                              "Mở trình duyệt trên điện thoại, vào địa chỉ:",
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
        y = text_draw_wrapped(fb, &vi_bold_21, cx, y + 4, cw,
                              vi_bold_21.advance_y, 1, phonelink_url(),
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
        int remain = phonelink_session_remaining_s();
        snprintf(line, sizeof(line),
                 "Điện thoại đang nối: %d · Phiên còn ~%d phút",
                 phonelink_station_count(), remain > 0 ? remain / 60 : 0);
        text_draw_wrapped(fb, &vi_regular_14, cx, y + 8, cw,
                          vi_regular_14.advance_y, 1, line, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);

        ui_draw_section(fb, TR_MARGIN, 518, TR_CONTENT_W, "HƯỚNG DẪN", NULL);
        ui_rect_t guide = {TR_MARGIN, 552, TR_CONTENT_W, 250};
        ui_draw_card_box(fb, guide, false, false);
        int gy = text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, guide.y + 20, guide.w - 40,
            vi_regular_14.advance_y, 4,
            "Trên trang web của máy: tải sách lên, xoá sách, hoặc dùng mục "
            "Đồng bộ thư mục để đối chiếu cả thư mục sách với điện thoại.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        text_draw_wrapped(
            fb, &vi_regular_14, guide.x + 20, gy + 12, guide.w - 40,
            vi_regular_14.advance_y, 3,
            "Lưu ý: khi nối vào mạng của máy, điện thoại tạm rời WiFi nhà.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
    } else {
        ui_rect_t guide = {TR_MARGIN, 162, TR_CONTENT_W, 420};
        ui_draw_card_box(fb, guide, false, false);
        const int cx = guide.x + 20;
        const int cw = guide.w - 40;
        int y = text_draw_wrapped(fb, &vi_bold_17, cx, guide.y + 20, cw,
                                  vi_bold_17.advance_y, 2,
                                  "Kết nối đang tắt.", FB_GRAY_BLACK,
                                  FB_GRAY_WHITE);
        y += 12;
        y = text_draw_wrapped(
            fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 5,
            "Bấm Bật kết nối: máy tự phát một mạng WiFi riêng. Nối điện "
            "thoại vào mạng đó rồi mở trình duyệt để tải sách và đồng bộ thư "
            "mục — không cần WiFi nhà.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        y += 12;
        y = text_draw_wrapped(
            fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 3,
            "Nếu WiFi đang nối mạng nhà thì sẽ ngắt để chuyển sang chế độ này.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        const char *err = phonelink_last_error();
        if (err && err[0]) {
            text_draw_wrapped(fb, &vi_regular_14, cx, y + 12, cw,
                              vi_regular_14.advance_y, 3, err, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
        }
    }
    ui_rect_t b = phone_btn_rect();
    ui_draw_pill(fb, b, active ? "Tắt kết nối" : "Bật kết nối", !active,
                 false);
    if (active && s_phone_note1[0]) {
        int ny = b.y + b.h + 18;
        int max_l = (FB_H - 16 - ny) / vi_regular_14.advance_y;
        if (max_l > 0) {
            ny = text_draw_wrapped(fb, &vi_regular_14, TR_MARGIN, ny,
                                   TR_CONTENT_W, vi_regular_14.advance_y,
                                   max_l, s_phone_note1, FB_GRAY_BLACK,
                                   FB_GRAY_WHITE);
        }
        if (s_phone_note2[0]) {
            max_l = (FB_H - 16 - ny) / vi_regular_14.advance_y;
            if (max_l > 0) {
                text_draw_wrapped(fb, &vi_regular_14, TR_MARGIN, ny,
                                  TR_CONTENT_W, vi_regular_14.advance_y,
                                  max_l, s_phone_note2, FB_GRAY_BLACK,
                                  FB_GRAY_WHITE);
            }
        }
    }
}

transfer_action_t transfer_phone_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return TR_ACT_SUB_BACK;
    }
    if (ui_rect_contains(phone_btn_rect(), x, y)) {
        ESP_LOGI(TAG, "dien thoai: nguoi dung bam nut %s ket noi",
                 phonelink_is_active() ? "TAT" : "BAT");
        return TR_ACT_PHONE_TOGGLE;
    }
    return TR_ACT_NONE;
}
