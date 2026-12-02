// keyboard.h — Bàn phím chạm dùng chung (GĐ5-C, quyết định 6.14).
//
// Một trang PAGE_KEYBOARD duy nhất cho mọi trường nhập trên máy:
// mật khẩu WiFi, mã ghép đôi Portal, passkey Bluetooth... Mở bằng
// keyboard_open() với tiêu đề + giá trị ban đầu + chế độ trường +
// trang quay về + callback nhận kết quả.
//
// Ngôn ngữ gõ (phím chuyển ngay trên bàn phím, nhớ lựa chọn gần
// nhất vào NVS "kbui"/lang):
//   EN        — gõ nguyên văn;
//   VI-Telex  — engine vi_ime (aa->â, s/f/r/x/j dấu thanh...);
//   VI-VNI    — engine vi_ime (số 1-9 là phím dấu; lớp chữ có thêm
//               hàng số ở trên cùng vì số là phím chức năng).
// Trường mật khẩu: mặc định mở ở EN (gõ nguyên văn), có nút
// Hiện/Ẩn (ẩn = dấu * theo số ký tự), vẫn chuyển ngôn ngữ được.
// Trường số (passkey BLE): bàn phím số 3x4 riêng.
//
// Hành vi phím (giới hạn cơ chế chạm hiện có — FT6336U chỉ phát 1
// tap ở cạnh xuống, không có sự kiện giữ/lặp): Backspace chạm =
// xoá 1 phím thô (engine gỡ dấu từng bước); xoá nhanh bằng nút
// "Xoá hết" ở hàng trường nhập.
//
// Callback chạy NGAY trong keyboard_handle_tap (ngữ cảnh main
// loop). Callback được phép mở tiếp một bàn phím mới (chuỗi nhập
// username -> password): keyboard_handle_tap phát hiện qua bộ đếm
// thế hệ và trả KB_ACT_FULL thay vì KB_ACT_CLOSED.
#pragma once

#include <stdbool.h>

#include "fb.h"
#include "ui.h" /* page_t */

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    KB_FIELD_NORMAL = 0,
    KB_FIELD_PASSWORD,
    KB_FIELD_NUMERIC, /* chi so 0-9 (passkey BLE) */
} kb_field_t;

/* ok=true khi bấm Xong (text = nội dung cuối, chuỗi thuộc về
 * keyboard — sao chép ngay trong callback); ok=false khi Hủy
 * (text = NULL). */
typedef void (*keyboard_cb_t)(bool ok, const char *text, void *ctx);

typedef enum {
    KB_ACT_NONE = 0,
    KB_ACT_FIELD,  /* chi vung truong nhap doi — present theo rect */
    KB_ACT_FULL,   /* ve lai toan trang ban phim */
    KB_ACT_CLOSED, /* ban phim dong — main ve trang quay ve */
} kb_action_t;

void keyboard_open(const char *title, const char *initial,
                   kb_field_t field, page_t return_page,
                   keyboard_cb_t cb, void *ctx);
bool keyboard_is_open(void);
page_t keyboard_return_page(void);
/* Vung truong nhap (de main present rieng khi KB_ACT_FIELD). */
ui_rect_t keyboard_field_rect(void);

void keyboard_render(fb_t *fb);
/* Chi ve lai ruot o nhap (tranh xoa/ve lai toan man khi go tung phim). */
void keyboard_render_field(fb_t *fb);
kb_action_t keyboard_handle_tap(int x, int y);

/* Lay ten kieu go dang luu ("EN" / "Telex" / "VNI") va quay vong cho tab Cai dat. */
const char *keyboard_saved_lang_label(void);
void keyboard_cycle_saved_lang(void);

#ifdef __cplusplus
}
#endif
