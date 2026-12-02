// library.h — Thư viện sách trên thẻ SD (GĐ3-A).
//
// - Mount SDMMC **1-bit** (CLK=GPIO24, CMD=GPIO25, D0=GPIO20 — bản đồ
//   phần cứng GĐ0; D1/D2/D3 chưa chốt nên không dùng 4-bit) + FATFS tại
//   /sdcard. Không có thẻ / mount lỗi -> thư viện rỗng, KHÔNG sập máy.
// - Quét sách ở: thư mục gốc thẻ, /Books (kèm /books nếu /Books không
//   có — trên FAT hai tên là một thư mục). Nhận .txt và .epub (epub chỉ
//   liệt kê ở GĐ3-A). Tự quét lại MỖI LẦN vào trang Thư viện (kiểu
//   Kindle, không import thủ công). Sắp xếp theo tên (không phân biệt
//   hoa thường).
// - Trang luoi bia kieu LeafHome (3x2 = 6 cuon/trang): moi o co anh
//   bia epub (cache thu nho 4bpp vao PSRAM + /sdcard/.cache/cover-<md5>.bin),
//   ten sach toi da 2 dong, thanh & % tien do; cham o = mo sach, nut
//   Trang truoc/sau hoac VOL = doi trang / di chuyen highlight.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "fb.h"
#include "ui.h"

#define LIB_MOUNT_POINT "/sdcard"
#define LIB_PATH_MAX 192
#define LIB_TITLE_MAX 128
#define LIB_MAX_BOOKS 512

typedef struct {
    char path[LIB_PATH_MAX];    // đường dẫn đầy đủ, vd /sdcard/Books/A.txt
    char title[LIB_TITLE_MAX];  // tên file bỏ phần mở rộng
    char md5[33];               // partial-MD5 (tinh luoi cho cache bia)
    bool is_epub;
    uint32_t size;              // byte
} book_entry_t;

typedef enum {
    LIB_ACT_NONE = 0,
    LIB_ACT_BACK,          // chạm nút Back
    LIB_ACT_OPEN_TXT,      // chạm dòng sách .txt — idx ở library_action_index()
    LIB_ACT_OPEN_EPUB,     // chạm dòng sách .epub — idx ở library_action_index()
    LIB_ACT_PAGE_CHANGED,  // highlight/trang danh sách đổi — cần vẽ lại
} library_action_t;

// Mount thẻ nếu chưa mount. Idempotent; lỗi được log rõ và trả về,
// caller vẫn chạy tiếp với thư viện rỗng.
esp_err_t library_ensure_mounted(void);
bool library_is_mounted(void);
/* Tu kiem tra ghi the: ghi 512 byte vao /sdcard/.wtest, doc lai
 * doi chieu, xoa file. Can the da mount. Dung de chan doan loi
 * ghi the (27/11). */
bool library_write_test_run(void);
/* Unmount roi mount lai the (khoi tao lai ca host SDMMC) — dung
 * khi duong ghi the bi ket trang thai (chan doan 27/11). */
esp_err_t library_remount(void);

/* Hoi phuc CUNG khi duong ghi chet timeout (workaround hang 3,
 * diag-reports/sd-idf.md muc 5.3): unmount -> sdmmc_host_deinit()
 * (ban FORCE — huy ca controller, khac deinit_slot cua remount
 * thuong von giu controller) -> mount lai tu dau (init host + init
 * the). Log rieng voi tien to "SD RECOVERY". */
esp_err_t library_hard_recover(void);

/* ------------------------------------------------------------------ */
/* Task luu tru chuyen trach (workaround hang 1, sd-idf.md muc 5.1)   */
/*                                                                    */
/* Moi lan ghi du lieu xuong the tu ngu canh httpd (upload sach,    */
/* cache hash) PHAI di qua task nay: task ghi tung doan <= 4096     */
/* byte (1 descriptor DMA) tu buffer staging DMA-capable, fflush    */
/* sau moi doan — khong con transfer da descriptor nao de vo        */
/* truong hop IDFGH-12983 cua IDF 6.1. Mot phien ghi = begin ->     */
/* write* -> end; phien giu khoa doc quyen toi end. Neu mot doan    */
/* ghi that bai, task tu hoi phuc cung (library_hard_recover) MOT   */
/* lan cho moi file, mo lai file o che do noi tiep va ghi lai doan  */
/* do; that bai nua thi bao loi that.                               */
/* ------------------------------------------------------------------ */
/* Mo phien ghi file (che do "wb" — cat ve 0). */
bool storage_begin(const char *path);
/* Ghi len byte qua staging <= 4096. Chi goi giua begin/end. */
bool storage_write(const uint8_t *data, int len);
/* Ket phien: commit=true -> flush + dong, giu file; commit=false
 * -> dong va xoa file do dang. Tra ket qua tong. */
bool storage_end(bool commit);
/* errno (chuan C) cua lan ghi that bai gan nhat trong storage
 * task — cho bao loi tu xa kieu fix6. 0 neu chua tung that bai. */
int storage_last_errno(void);

// Gỡ mount FATFS + giải phóng card/host SDMMC (GĐ4-B: nhường thẻ
// cho USB Mass Storage). esp_vfs_fat_sdcard_unmount của IDF tự
// free() card và deinit host khi thẻ là volume duy nhất, nên sau
// hàm này handle card cũ coi như đã chết; mount lại bằng
// library_ensure_mounted() như bình thường. Chưa mount -> ESP_OK.
// LƯU Ý: caller phải đóng mọi file đang mở trên thẻ trước (reader
// giữ buffer trong PSRAM nên an toàn; EPUB giữ FILE* nên main phải
// epub_close() trước).
esp_err_t library_unmount(void);

// Thông tin thẻ (nạp lúc mount): tổng dung lượng theo CSD; dung
// lượng trống qua esp_vfs_fat_info (f_getfree đúng API của IDF).
// free_valid = false khi lời gọi báo 0 byte trống trên thẻ vẫn đọc
// được sách/font (dấu hiệu f_getfree sai trên thẻ này — GĐ3-B2 đã
// gặp statvfs trả 0 MB): UI hiện "—" thay vì 0.
uint32_t library_card_total_mb(void);
uint32_t library_card_free_mb(void);
bool library_card_free_valid(void);

// Vào trang Thư viện: mount (nếu cần) + quét lại từ đầu + đặt lại
// trang danh sách/highlight. Gọi mỗi lần điều hướng vào trang này.
void library_enter(void);
// Quet thu vien neu chua quet hoac the/sach vua thay doi (dung cho tab Doc).
void library_ensure_scanned(void);
// Danh dau thu vien can quet lai (tu storage_end hoac sau rename/unlink).
void library_mark_dirty(void);

int library_count(void);
const book_entry_t *library_book(int idx);
const book_entry_t *library_find_by_path(const char *path);
int library_list_page(void);   // 0-based
int library_list_pages(void);
int library_highlight(void);   // idx tuyệt đối, -1 = chưa chọn

// Ve bia thu nho tu cache PSRAM/SD (hoac probe EPUB neu chua co cache)
// vao `box`; tra true neu co bia that. Dien `title_out` neu OPF co ten.
bool library_draw_cover_for_path(fb_t *fb, const char *path, ui_rect_t box,
                                 char *title_out, size_t title_cap);
// Lay ten sach that tu OPF (hoac cache theo partial-MD5) cho tab Doc/Thu vien;
// tra true neu co ten metadata OPF, false thi dien ten file vao `out`.
bool library_get_book_title(const char *path, char *out, size_t cap);

library_action_t library_handle_tap(int x, int y);
int library_action_index(void);
library_action_t library_move_highlight(int dir);    // VOL nhấn ngắn
library_action_t library_turn_list_page(int dir);    // VOL giữ / chạm cạnh

void library_render(fb_t *fb);
// Trang thông báo khi chạm sách EPUB ở GĐ3-A.
void library_render_epub_note(fb_t *fb, const book_entry_t *book);

// Tiện ích: rút tên hiển thị (bỏ thư mục + phần mở rộng) từ đường dẫn.
void library_title_from_path(const char *path, char *out, size_t out_size);
