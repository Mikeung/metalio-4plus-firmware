// btnui.h — Trang "Nút bấm" trong Cài đặt (GĐ4-B, mục 6.13;
// KEYS2 thêm phím cảm ứng mặt trước).
//
// Trang có 3 view, chuyển bằng hàng tab dưới tiêu đề:
//   - "Nút cứng": lưới 2x2 chọn hồ sơ (Combo 1 / Combo 2 / Combo 3
//     / Tuỳ chỉnh) + 6 hàng ánh xạ ô VOL (nút × kiểu nhấn).
//   - "Trước · Đọc": 9 hàng bản đồ phím cảm ứng mặt trước trong
//     ngữ cảnh đọc sách (blob bt_fmap) + hàng khôi phục mặc định.
//   - "Trước · Ngoài": 9 hàng bản đồ phím trước ngoài ngữ cảnh đọc
//     (blob bt_fout: Không gán / Back / Về màn hình chính) + hàng
//     khôi phục mặc định.
// Chạm một hàng ánh xạ = quay vòng hành động của ô đó; nếu đang ở
// một combo mà sửa ô VOL thì tự chuyển sang Tuỳ chỉnh (hạt giống =
// bản đồ combo hiện tại) — cùng triết lý với trang Vùng chạm.
// Mọi thay đổi áp dụng ngay qua btnmap; bền hoá do main làm
// (callback qua action BTNUI_ACT_CHANGED -> store_save_button_cfg).
// Chuyển view (BTNUI_ACT_VIEW) chỉ vẽ lại, không lưu NVS.
// Trang này chỉ mở từ Cài đặt; Back quay về Cài đặt.
#pragma once

#include "fb.h"

typedef enum {
    BTNUI_ACT_NONE = 0,
    BTNUI_ACT_BACK,     // về Cài đặt
    BTNUI_ACT_CHANGED,  // profile/ô vừa đổi — main lưu NVS + vẽ lại
    BTNUI_ACT_VIEW,     // vừa chuyển view — main chỉ vẽ lại
} btnui_action_t;

void btnui_render(fb_t *fb);
btnui_action_t btnui_handle_tap(int x, int y);
