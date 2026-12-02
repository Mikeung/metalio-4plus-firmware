// portal_client.h — Client phía máy cho Web Portal đẩy sách
// (tài khoản theo mã máy — hợp đồng 01/12).
//
// Giao thức (tham-khao/hopdong-portal-id.md + tham-khao/portal-app.py):
//   - Lần đầu khởi động, store.c sinh mã máy 8 ký tự Crockford base32
//     (0-9 A-Z bỏ I L O U) bằng esp_random() + khoá 32 byte ngẫu nhiên,
//     lưu NVS ("gd3": pt_id, pt_key, pt_reg, pt_fw). Không đổi trừ khi
//     người dùng chọn "Gỡ liên kết".
//   - Khi có WiFi (hoặc kéo tay): nếu chưa đăng ký (hoặc đổi FW), máy
//     gọi POST /api/v1/device/register {"id","key"(64 hex),"fw":FW_VERSION_STR}.
//       200 -> ghi cờ đã đăng ký (pt_reg = 1).
//       409 key_mismatch -> hiện lỗi rõ, KHÔNG tự sinh mã mới.
//   - Mọi API máy khác (status, pending, download, ack, commands, upload,
//     inventory, unlink) dùng header: Authorization: Bearer <id>:<key>.
//   - Bộ đệm mạng/JSON cấp phát ở PSRAM (MALLOC_CAP_SPIRAM).
//   - URL portal: mặc định https://metalio.special-equip.com/push;
//     ghi đè bằng dòng 1 của /sdcard/portal.txt.
//   - KHÔNG log khoá máy (pt_key / key_hex) ở bất kỳ đâu.
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PORTAL_PHASE_IDLE = 0,
    PORTAL_PHASE_RUNNING,
    PORTAL_PHASE_DONE,  /* poll doc xong -> tu ve IDLE */
    PORTAL_PHASE_ERROR, /* poll doc xong -> tu ve IDLE */
} portal_phase_t;

typedef struct {
    portal_phase_t phase;
    char message[160]; /* thong bao ket qua (hien o trang Portal) */
    int new_books;     /* so sach moi da keo + so sach da xoa (DONE) */
    int failed;        /* so sach/lenh loi trong phien (DONE) */
} portal_result_t;

/* Nap/sinh ma may + khoa tu NVS (store.c). Goi 1 lan sau store_init. */
void portal_client_init(void);

/* Ma may hien tai dang "XXXX-XXXX" (tu nap neu chua init). */
const char *portal_device_code(void);

bool portal_is_registered(void);
bool portal_key_mismatch(void);

/* Trang thai chay hien tai (snapshot cho main ve lai trang). */
portal_phase_t portal_phase(void);
bool portal_busy(void);

/* Chuoi trang thai gan nhat (trang Portal + tile Portal hien). */
const char *portal_status_text(void);

/* Bat dau phien keo sach (task nen): register (neu chua) -> status ->
 * pending/download/ack -> commands -> inventory. */
esp_err_t portal_start_pull(void);

/* Bat dau bao cao danh muc sach len portal (task nen: register neu chua
 * -> POST /api/v1/inventory). */
esp_err_t portal_start_report(void);

/* Go lien ket (task nen): goi POST /api/v1/unlink neu da dang ky va co
 * WiFi, sau do sinh ma may + khoa moi trong NVS. */
esp_err_t portal_start_unlink(void);

/* Main goi khi WiFi vua chuyen sang CONNECTED: neu khong ban thi tu
 * bat dau dang ky + keo sach. */
void portal_on_wifi_connected(void);

/* Main loop poll: khi DONE/ERROR, dien *out va xoa trang thai ve IDLE. */
portal_phase_t portal_poll(portal_result_t *out);

/* --- Trang PAGE_PORTAL (ve + cham trong module nay) --- */
typedef enum {
    PORTAL_ACT_NONE = 0,
    PORTAL_ACT_BACK,    /* ve trang chinh */
    PORTAL_ACT_CHANGED, /* trang thai doi — ve lai trang */
} portal_action_t;

void portal_enter(void);
void portal_render(fb_t *fb);
portal_action_t portal_handle_tap(int x, int y);

#ifdef __cplusplus
}
#endif
