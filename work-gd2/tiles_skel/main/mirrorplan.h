// mirrorplan.h — Planner THUẦN C cho mirror engine (quyết định
// 6.16 + báo cáo NGHIEN-CUU-SYNCTHING-KHONG-VPS.md mục 2.2/2.3).
//
// Không phụ thuộc ESP-IDF / hệ điều hành / file system: nhận danh
// sách THAY ĐỔI phía remote (từ delta feed của provider: thêm /
// đổi / tombstone xoá, kèm remote id + size) và STATE local (ánh
// xạ path -> {remote_id, size} của lần đồng bộ thành công gần
// nhất), trả về danh sách HÀNH ĐỘNG đã qua mọi cổng an toàn:
//
//   - Phạm vi: path không hợp lệ (rỗng, tuyệt đối, chứa thành
//     phần ".." hoặc ký tự '\') -> BỎ QUA hoàn toàn (không hành
//     động, không tính vào thống kê xoá). Engine còn lọc trước:
//     chỉ .epub/.txt, đệ quy <= 2 cấp thư mục.
//   - Chưa có BASELINE (lần đầu / sau resync): CHỈ tải xuống,
//     không sinh hành động xoá nào — kể cả khi delta có tombstone.
//   - Cầu dao xoá hàng loạt (học rclone bisync --max-delete):
//     số mục xoá trong batch > MIRROR_BULK_DELETE_MAX (10) HOẶC
//     > 20% số sách trong phạm vi -> TOÀN BỘ phần xoá chuyển
//     thành TRASH_HELD (chờ người dùng xác nhận trên máy), phần
//     tải vẫn chạy bình thường.
//   - File anchor (.metalio-sync-anchor) từng thấy mà nay biến
//     mất (opts.anchor_ok = false) -> phần xoá cũng bị GIỮ như
//     cầu dao (hủy phần xoá tự động, chờ xác nhận).
//   - Thứ tự bất biến trong danh sách ra: MỌI hành động tải
//     (DOWNLOAD_*) đứng trước MỌI hành động xoá (TRASH_*).
//
// Khớp bản ghi:
//   - Đổi tên (rename): change không khớp path nào trong state
//     nhưng remote_id khớp một bản ghi state ở path khác -> tải
//     bản mới (DOWNLOAD_NEW) + xoá bản cũ (qua cổng xoá như
//     tombstone thường).
//   - Change thường khớp path trong state: id (khi cả hai phía
//     đều có) và size đều bằng -> đã khớp, bỏ qua; khác -> tải đè.
//   - Tombstone khớp state theo remote_id trước, theo path sau;
//     không khớp bản ghi nào -> bỏ qua (máy chưa từng có file đó).
//   - Một bản ghi state đã được một hành động tải "bao phủ"
//     (overwrite / rename-source) thì tombstone trùng lên nó bị
//     bỏ qua, trừ rename-source vốn là ứng viên xoá theo thiết kế.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Ngưỡng cầu dao xoá hàng loạt (báo cáo nghiên cứu mục 2.3.3):
 * > 10 cuốn hoặc > 20% (= 1/5) số sách trong phạm vi. */
#define MIRROR_BULK_DELETE_MAX 10
#define MIRROR_BULK_DELETE_PCT_DEN 5 /* > n_known/5 = > 20% */

typedef struct {
    const char *path;      /* đường dẫn tương đối trong phạm vi,
                            * '/' làm dấu phân cách, vd
                            * "Sach A.epub" hoặc "Muc/Sach B.txt" */
    const char *remote_id; /* id phía provider; NULL/"" = không có */
    uint32_t size;         /* byte phía remote (bỏ qua khi deleted) */
    bool deleted;          /* true = tombstone xoá từ delta feed */
} mirror_change_t;

typedef struct {
    const char *path;
    const char *remote_id;
    uint32_t size;
} mirror_known_t;

typedef enum {
    MIRROR_ACT_DOWNLOAD_NEW = 0, /* tải về file mới (chưa có trong state) */
    MIRROR_ACT_DOWNLOAD_OVERWRITE, /* tải đè bản đã có (nội dung đổi) */
    MIRROR_ACT_TRASH,            /* chuyển bản local vào thùng rác */
    MIRROR_ACT_TRASH_HELD,       /* như TRASH nhưng CHỜ XÁC NHẬN —
                                  * engine không được thực thi ngay */
} mirror_act_kind_t;

typedef struct {
    mirror_act_kind_t kind;
    int change_idx; /* chỉ số vào mảng changes: DOWNLOAD_* dùng;
                     * -1 với TRASH_* */
    int known_idx;  /* chỉ số vào mảng known: TRASH_* và
                     * DOWNLOAD_OVERWRITE dùng; -1 còn lại */
} mirror_action_t;

typedef struct {
    bool has_baseline; /* false = chưa từng đồng bộ trọn vẹn:
                        * khoá toàn bộ phần xoá */
    bool anchor_ok;    /* false = file anchor từng thấy đã biến
                        * mất phía remote: giữ phần xoá chờ xác
                        * nhận */
} mirror_plan_opts_t;

/*
 * Dựng kế hoạch. out/out_cap: mảng hành động của phía gọi (có thể
 * NULL/0 nếu chỉ cần đếm). *out_count nhận TỔNG số hành động (kể
 * cả phần vượt out_cap); *out_downloads / *out_deletes /
 * *out_held (có thể NULL) nhận số hành động tải / xoá thực thi
 * ngay (TRASH) / xoá bị giữ (TRASH_HELD).
 * Trả 0 khi thành công, -1 khi tham số sai.
 */
int mirror_plan(const mirror_change_t *changes, int n_changes,
                const mirror_known_t *known, int n_known,
                const mirror_plan_opts_t *opts, mirror_action_t *out,
                int out_cap, int *out_count, int *out_downloads,
                int *out_deletes, int *out_held);

/* --- Quyết định ghi bền sau phiên (thuần, host-test được) ------
 * Engine chỉ được ghi STATE khi delta đã đọc trọn (delta_complete)
 * — state phản ánh đúng các hành động ĐÃ hoàn tất (engine cập nhật
 * bản sao trong RAM theo từng hành động xong rồi mới ghi).
 * CURSOR chỉ được ghi khi delta trọn VÀ không hành động nào lỗi:
 * lỗi thì lần sau delta phát lại từ cursor cũ, planner đối chiếu
 * với state đã cập nhật sẽ bỏ qua phần đã xong (idempotent).
 * BASELINE chỉ được đặt khi cùng điều kiện với cursor. */
typedef struct {
    bool delta_complete;
    bool any_action_failed;
} mirror_session_outcome_t;

bool mirror_may_save_state(const mirror_session_outcome_t *o);
bool mirror_may_save_cursor(const mirror_session_outcome_t *o);
bool mirror_may_set_baseline(const mirror_session_outcome_t *o);

const char *mirror_act_str(mirror_act_kind_t kind);

#ifdef __cplusplus
}
#endif
