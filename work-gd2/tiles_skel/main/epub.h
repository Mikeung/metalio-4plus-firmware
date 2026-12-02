// epub.h — Engine EPUB (nap tung chuong) cho Metalio 4 Plus.
//
// Luồng xử lý:
//   .epub (ZIP) -> META-INF/container.xml -> OPF (metadata + manifest
//   + spine) -> lập bảng chương + kích thước nén/chưa nén từng chương;
//   chỉ giải nén + trích text (InflateStream 32 KB kiểu CrossPoint MIT
//   + xhtml_stream) và phân trang ĐÚNG chương đang đọc qua
//   reader_open_chapter(). Lân cận nạp khi lật qua biên chương / nhảy
//   chương. Vị trí đọc lưu theo (chương, offset trong chương).
//   Tên chương lấy từ NCX (EPUB2) hoặc nav.xhtml (EPUB3), thiếu thì
//   "Phần N".
//
// Thành phần bên ngoài (kiểm kê trong ESP-IDF v6.1 local, chi tiết ở
// THIRD_PARTY_NOTICES.md ở gốc project):
//   - giải nén deflate: miniz/tinfl trong ROM ESP32-S31 (MIT) qua
//     header esp_rom — cấu trúc ZIP (EOCD/central directory) do
//     module này tự đọc vì ROM miniz tắt archive API;
//   - giải mã JPEG bìa: TJpgDec trong ROM (ChaN, license tự do kèm
//     ghi công) qua header rom/tjpgd.h;
//   - giải mã PNG bìa: png_gray.c viết riêng cho dự án (dùng tinfl
//     cho IDAT), không hỗ trợ Adam7.
// Mọi lỗi EPUB (zip hỏng, thiếu container, spine rỗng...) đều log lý
// do rõ ràng và trả mã lỗi — caller quay về Thư viện an toàn.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "fb.h"
#include "ui.h"

// Gioi han an toan cho MOT chuong don le (sach nap tung chuong nen
// tong do dai ca sach khong con bi gioi han o 12 MB).
#define EPUB_CHAPTER_MAX_BYTES (8 * 1024 * 1024)
#define EPUB_CHAPTER_NAME_MAX 96

bool epub_is_open(void);
const char *epub_author(void);
// Mở .epub tại `path` trên thẻ SD và chỉ giải nén + phân trang chương
// mục tiêu. start_chap >= 0: mở trực tiếp chương đó tại start_offset
// (offset trong chương). start_chap < 0: chuyển đổi một lần từ dữ liệu
// cũ (start_offset là offset toàn sách trong NVS cũ).
esp_err_t epub_open(const char *path, int start_chap, uint32_t start_offset,
                    int font_idx);
// Giải phóng tài nguyên phía epub (bảng zip/chương/ảnh bìa).
void epub_close(void);

/* --- Chuong ------------------------------------------------------- */
int epub_chapter_count(void);
const char *epub_chapter_name(int idx);
uint32_t epub_chapter_offset(int idx);
// Chương đang nạp hiện tại (0-based), -1 nếu chưa mở.
int epub_current_chapter(void);
// Nhảy tới đầu chương idx (nạp chương nếu khác chương hiện tại).
bool epub_goto_chapter(int idx);
// Nhảy tới (idx, local_off) — dùng cho nhảy bookmark.
bool epub_goto_chapter_offset(int idx, uint32_t local_off);
// Lật sang chương kế (+1, trang đầu) hoặc chương trước (-1, trang cuối)
// khi chạm biên trang của chương hiện tại.
bool epub_turn_page_across(int dir);
// Nhảy chương kế/trước (dir = +1/-1) từ chương hiện tại. Trả chỉ số
// chương mới, -1 nếu đã ở biên (không nhảy).
int epub_chapter_step(int dir);

/* --- Bia sach ------------------------------------------------------ */
bool epub_has_cover(void);
// Vẽ trang bìa toàn màn vào fb: giải mã lười lần đầu (JPEG qua
// TJpgDec ROM / PNG qua png_gray), thu về khung hình, khuếch tán sai
// số Floyd-Steinberg 4-bit (16 mức xám cho GC16). Không có bìa / giải
// mã lỗi -> vẽ trang ghi chú lý do (đã log) và trả mã lỗi tương ứng.
esp_err_t epub_render_cover(fb_t *fb);
// Ve bia sach toan man hinh cho man hinh ngu (khong co tieu de/nut
// cham quay lai, thu/phong giu ti le khop 684x1216). Khong co bia
// hoac loi -> tra ma loi, khong ve trang ghi chu vao fb.
esp_err_t epub_render_cover_fullscreen(fb_t *fb);
// Bia sach dang mo, thu vua `box` (cat can giua), khuếch tán sai số
// Floyd-Steinberg 4-bit (16 muc xam cho GC16). false = khong co bia / loi.
bool epub_draw_cover_thumb(fb_t *fb, ui_rect_t box);

// Giai ma anh bia thu nho cho luoi Thu vien ma KHONG dong sach dang mo:
// chi doc ZIP/OPF + anh bia trong `path`, thu vua (dst_w x dst_h) va
// khuếch tán sai số Floyd-Steinberg 4-bit vao `out_4bpp` (kich thuoc
// ((dst_w + 1) / 2) * dst_h byte, nibble thap = x chan).
// Tra ESP_OK khi doc duoc EPUB (ke ca khi khong co bia -> *has_cover_out=false);
// tra loi khi file hong/het RAM (caller khong nen ghi cache am).
esp_err_t epub_probe_cover_thumb(const char *path, int dst_w, int dst_h,
                                 uint8_t *out_4bpp, char *title_out,
                                 size_t title_cap, bool *has_cover_out);
// Doc nhanh tieu de OPF (dc:title) cua file .epub ma khong giai ma bia
// hay dong sach dang mo.
esp_err_t epub_probe_title(const char *path, char *title_out, size_t title_cap);

/* --- Trang Muc luc -------------------------------------------------- */
void epub_toc_enter(void);
void epub_render_toc(fb_t *fb);

typedef enum {
    EPUB_TOC_NONE = 0,
    EPUB_TOC_BACK,
    EPUB_TOC_JUMP,  // chương chọn ở epub_toc_jump_index()
    EPUB_TOC_PAGE_CHANGED,
} epub_toc_action_t;

epub_toc_action_t epub_toc_handle_tap(int x, int y);
int epub_toc_jump_index(void);
bool epub_toc_turn_page(int dir);  // VOL: lật trang danh sách mục lục
