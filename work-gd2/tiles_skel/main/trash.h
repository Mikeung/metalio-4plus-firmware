// trash.h — Thùng rác dùng chung /sdcard/.synctrash.
//
// Tách ra từ mirror.c (GĐ5-E) để portal_client.c (xoá sách từ xa,
// quyết định 6.17) dùng CHUNG một cơ chế với mirror OneDrive
// (6.16) — không viết trùng logic:
//
//   - "Xoá" ở mọi kênh = chuyển file vào /.synctrash kèm tiền tố
//     epoch ("<epoch>__<tên phẳng hoá>"), giữ 30 ngày khôi phục
//     được, sau đó trash_purge_old() mới dọn thật (chỉ khi RTC
//     hợp lệ). Mọi lần chuyển đều có log.
//   - trash_move_abs(): file nguồn đã không còn cũng coi là
//     ESP_OK (mục tiêu "file không còn ở vị trí cũ" đã đạt).
#pragma once

#include "esp_err.h"
#include "library.h" /* LIB_MOUNT_POINT */

#ifdef __cplusplus
extern "C" {
#endif

#define TRASH_DIR LIB_MOUNT_POINT "/.synctrash"
#define TRASH_KEEP_SECONDS (30 * 24 * 3600)

/* Đếm số mục hiện có trong thùng rác. */
int trash_count(void);

/* Dọn vĩnh viễn các mục quá 30 ngày (gọi ở đầu phiên đồng bộ). */
void trash_purge_old(void);

/* Dọn sạch toàn bộ thùng rác ngay (người dùng bấm ở trang Cloud). */
void trash_purge_all(void);

/* Chuyển file ở đường dẫn tuyệt đối src_abs vào thùng rác; label
 * là tên hiển thị dùng để phẳng hoá thành tên trong thùng rác
 * (thường là đường dẫn tương đối của file). */
esp_err_t trash_move_abs(const char *src_abs, const char *label);

#ifdef __cplusplus
}
#endif
