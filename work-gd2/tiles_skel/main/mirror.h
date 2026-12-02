// mirror.h — Mirror engine đồng bộ cloud MỘT CHIỀU nguồn -> máy
// (quyết định 6.16 + báo cáo nghiên cứu mục 2.2/2.3). Provider
// đầu tiên: OneDrive (onedrive.c); engine không phụ thuộc
// provider ở tầng kế hoạch (mirrorplan.c thuần C).
//
// PHẠM VI CỨNG: thư mục "Metalio Books" trên OneDrive <->
// /sdcard/Books/Synced trên thẻ (đệ quy tối đa 2 cấp thư mục).
// Ngoài phạm vi engine không bao giờ đụng tới.
//
// AN TOÀN XOÁ (bắt buộc theo nghiên cứu):
//   - "Xoá" = chuyển vào thùng rác /sdcard/.synctrash (kèm tiền
//     tố epoch), giữ 30 ngày rồi mới dọn thật; log mọi lần.
//   - Planner áp cổng: chưa baseline -> không xoá; batch xoá
//     > 10 mục hoặc > 20% -> giữ chờ xác nhận trên máy (trang
//     Cloud hiện khối xác nhận); anchor biến mất -> cũng giữ.
//   - Thứ tự bất biến: tải trước, xoá sau, ghi cursor cuối cùng
//     (mirrorplan.c quyết định may_save_*; state chỉ ghi khi
//     delta đã đọc trọn).
//
// STATE DB: file text /sdcard/Books/Synced/.mirror-state —
// ánh xạ path <-> {remote_id, size} + delta cursor + cờ
// baseline/anchor + danh sách xoá đang chờ xác nhận. Ghi qua
// file .tmp rồi rename (an toàn khi mất điện giữa chừng).
//
// PHIÊN chạy trong TASK NÊN (mẫu portal_client): main
// khởi động qua mirror_start_sync(), nhận kết quả qua
// mirror_poll(). Tự chạy khi WiFi vừa CONNECTED nếu đã liên kết.
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MIRROR_PHASE_IDLE = 0,
    MIRROR_PHASE_RUNNING,
    MIRROR_PHASE_DONE,  /* poll đọc xong -> tự về IDLE */
    MIRROR_PHASE_ERROR, /* poll đọc xong -> tự về IDLE */
} mirror_phase_t;

typedef struct {
    mirror_phase_t phase;
    char message[192];
    int downloaded; /* sách đã tải mới/đè thành công */
    int trashed;    /* sách đã chuyển vào thùng rác */
    int held;       /* số mục xoá đang chờ xác nhận sau phiên */
    int failed;     /* hành động lỗi trong phiên */
} mirror_result_t;

/* Nạp state + token (gọi onedrive_init). Gọi 1 lần sau store_init. */
void mirror_init(void);

bool mirror_busy(void);
mirror_phase_t mirror_phase(void);
const char *mirror_status_text(void);

/* Bắt đầu phiên đồng bộ (task nền). Cần: đã liên kết OneDrive +
 * WiFi CONNECTED + thẻ đã mount. */
esp_err_t mirror_start_sync(void);

/* Người dùng xác nhận / hủy phần xoá đang giữ (task nền). */
esp_err_t mirror_confirm_held(void);
esp_err_t mirror_cancel_held(void);

/* Dọn sạch thùng rác ngay (task nền). */
esp_err_t mirror_purge_trash_now(void);

int mirror_held_count(void);
int mirror_trash_count(void); /* đếm tươi khi gọi (vào trang) */

/* Main gọi khi WiFi vừa CONNECTED: đã liên kết + không bận thì
 * tự đồng bộ (như portal tự kéo sách). */
void mirror_on_wifi_connected(void);

/* Main loop poll: khi DONE/ERROR, điền *out và xoá trạng thái. */
mirror_phase_t mirror_poll(mirror_result_t *out);

/* --- Trang PAGE_CLOUD --- */
typedef enum {
    CLOUD_ACT_NONE = 0,
    CLOUD_ACT_BACK,    /* về trang Truyền file */
    CLOUD_ACT_CHANGED, /* trạng thái đổi — vẽ lại trang */
} cloud_action_t;

void mirror_enter(void);
void mirror_render(fb_t *fb);
cloud_action_t mirror_handle_tap(int x, int y);

#ifdef __cplusplus
}
#endif
