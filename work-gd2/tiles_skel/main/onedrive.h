// onedrive.h — Adapter Microsoft Graph / OneDrive cho mirror
// engine (quyết định 6.16, làm đầu tiên trong các cloud).
//
// Ủy quyền: DEVICE CODE FLOW chính thức của Microsoft cho thiết
// bị không trình duyệt:
//   POST login.microsoftonline.com/consumers/oauth2/v2.0/devicecode
//   -> máy hiện USER CODE + URL microsoft.com/link, người dùng
//   nhập mã trên điện thoại/máy tính -> máy poll token endpoint
//   (xử lý authorization_pending / slow_down / expired) -> nhận
//   access + refresh token. Refresh token lưu NVS namespace
//   "cloud"; access token chỉ ở RAM, tự refresh khi gần hết hạn.
//   TOKEN KHÔNG BAO GIỜ ĐƯỢC LOG.
//
// client_id là TÀI SẢN CẤU HÌNH của ứng dụng Azure (public
// client) — đọc từ dòng 1 của /sdcard/onedrive.txt. Chưa có file
// / client_id trống -> onedrive_configured() = false, trang Cloud
// báo rõ "chưa cấu hình", KHÔNG bịa giá trị.
//
// Đồng bộ: delta feed thư mục "Metalio Books" ở gốc Drive
// (GET /me/drive/items/<folderId>/delta, lần đầu resolve id qua
// /me/drive/root:/Metalio Books:). CHỈ ĐỌC phía remote: thư mục
// chưa tồn tại -> ESP_ERR_NOT_FOUND, máy không tự tạo. Delta trả
// tombstone qua facet "deleted". Cursor hỏng -> HTTP 410 ->
// *resync = true. Tải file qua /items/<id>/content (302 redirect
// tới URL ký sẵn; esp_http_client tự theo redirect).
//
// Giới hạn hash: Graph cho file hash quickXorHash (KHÔNG tương
// thích SHA-256) -> engine chỉ đối chiếu KÍCH THƯỚC sau tải.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define OD_FOLDER_NAME "Metalio Books"
#define OD_ANCHOR_NAME ".metalio-sync-anchor"
#define OD_PATH_MAX 192
#define OD_ID_MAX 96
#define OD_CURSOR_MAX 1536
#define OD_MAX_CHANGES 512

typedef enum {
    OD_AUTH_UNLINKED = 0, /* chưa có refresh token */
    OD_AUTH_STARTING,     /* đang xin device code */
    OD_AUTH_WAITING,      /* đã có user code — đang chờ người dùng
                           * nhập + poll token */
    OD_AUTH_LINKED,       /* đã có refresh token */
    OD_AUTH_ERROR,        /* lần liên kết gần nhất thất bại */
} od_auth_state_t;

/* Nạp refresh token + tài khoản từ NVS. Gọi 1 lần sau store_init. */
void onedrive_init(void);

/* client_id đã cấu hình chưa (file /sdcard/onedrive.txt dòng 1). */
bool onedrive_configured(void);

bool onedrive_is_linked(void);
const char *onedrive_account(void); /* email/UPN, "" nếu chưa rõ */

od_auth_state_t onedrive_auth_state(void);
const char *onedrive_auth_user_code(void);  /* khi WAITING */
const char *onedrive_auth_verify_url(void); /* khi WAITING */
int onedrive_auth_seconds_left(void);       /* khi WAITING */
const char *onedrive_auth_message(void);    /* trạng thái / lỗi */

/* Bắt đầu luồng device code (task nền). ESP_ERR_INVALID_STATE nếu
 * đang chờ/lặp, ESP_ERR_NOT_FOUND nếu chưa cấu hình client_id. */
esp_err_t onedrive_start_link(void);
/* Hủy vòng poll đang chờ (người dùng bấm hủy trên trang). */
void onedrive_cancel_link(void);
/* Hủy liên kết: xoá refresh token + tài khoản khỏi NVS. */
esp_err_t onedrive_unlink(void);

/* --- API cho mirror engine (gọi từ task nền của engine) -------- */

typedef struct {
    char path[OD_PATH_MAX]; /* đường dẫn tương đối trong thư mục
                             * mirror, '/' phân cách; "" khi
                             * tombstone không rõ path (khớp bằng
                             * id ở planner) */
    char id[OD_ID_MAX];
    uint32_t size;
    bool deleted;
} od_change_t;

/*
 * Đọc delta TRỌN (mọi trang nextLink) của thư mục mirror.
 *   cursor_in: "" = từ đầu (resolve thư mục; chưa có thư mục ->
 *   ESP_ERR_NOT_FOUND); khác "" = deltaLink lần trước (URL đầy đủ).
 *   out/cap: mảng change (tối đa OD_MAX_CHANGES; vượt -> ESP_ERR_
 *   INVALID_SIZE). File anchor KHÔNG nằm trong out — trạng thái
 *   của nó ra qua *anchor_seen / *anchor_deleted.
 *   *resync = true khi server trả 410 (cursor hỏng): caller xoá
 *   state và gọi lại với cursor "".
 * Lỗi mạng/xác thực -> esp_err_t tương ứng, *resync giữ false.
 */
esp_err_t onedrive_delta(const char *cursor_in, od_change_t *out,
                         int cap, int *n_out, char *cursor_out,
                         size_t cursor_out_sz, bool *resync,
                         bool *anchor_deleted, bool *anchor_seen);

/* Tải một file remote vào đường dẫn .part local (ghi đè). Trả số
 * byte đã ghi qua *out_bytes. Lỗi -> file .part có thể còn dở,
 * caller tự xoá. */
esp_err_t onedrive_download(const char *remote_id,
                            const char *part_path,
                            uint32_t *out_bytes);

#ifdef __cplusplus
}
#endif
