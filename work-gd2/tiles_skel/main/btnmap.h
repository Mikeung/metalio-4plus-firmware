// btnmap.h — Gán nút theo profile (GĐ4-B, quyết định 6.13).
//
// Mỗi nút VOL+/VOL− × mỗi kiểu nhấn (ngắn / đúp / giữ) gán được một
// hành động. Nút POWER (expander P17) và AI (GPIO61) KHÔNG gán
// lại — giữ hành vi hiện tại, module này không quản.
//
// PHÍM CẢM ỨNG MẶT TRƯỚC (FRONT-L/M/R — dải kính dưới màn hình):
// từ đợt KEYS2 (30/11, Mike yêu cầu) phím trước gán lại được như
// nút cứng, qua HAI bản đồ riêng lưu NVS (blob bt_fmap / bt_fout —
// blob bt_map 6 ô VOL giữ nguyên không đổi định dạng):
//   - Trong ngữ cảnh ĐỌC SÁCH: bản đồ 9 ô (3 phím × 3 kiểu nhấn)
//     dùng cùng tập hành động btn_action_t như VOL, tra qua
//     btnmap_action_for. Mặc định = bảng cũ:
//       L: ngắn = Trang trước, giữ = Chương trước
//       M: ngắn = Mở panel đọc, đúp = Về màn hình chính
//       R: ngắn = Trang sau, giữ = Chương sau
//   - Ngoài ngữ cảnh đọc: bản đồ 9 ô riêng với tập hành động điều
//     hướng (front_out_action_t: Không gán / Back / Về màn hình
//     chính). Mặc định đúng hành vi cứng cũ: ngắn L/R = Back,
//     ngắn M = Home, đúp/giữ = Không gán.
// Trang "Nút bấm" có thêm 2 view cho hai bản đồ này + mục khôi
// phục mặc định từng bản đồ.
//
// 3 combo mẫu do PM quyết (Mike đã duyệt) + chế độ Tuỳ chỉnh toàn
// phần:
//   - Combo 1 "Tiêu chuẩn" (mặc định): ngắn = lật trang (VOL+ sau,
//     VOL− trước); giữ = nhảy chương; đúp VOL+ = panel đọc; đúp
//     VOL− = về màn hình chính.
//   - Combo 2 "Đọc một tay": cả hai nút ngắn = trang sau; giữ VOL−
//     = trang trước; giữ VOL+ = chương sau; đúp (cả hai) = bookmark.
//     (Giữ VOL− là trang trước nên chương trước không có ô — đúng
//     bản combo đã chốt.)
//   - Combo 3 "Đèn & màn hình": ngắn = lật trang; giữ VOL+/VOL− =
//     tăng/giảm sáng trực tiếp; đúp VOL+ = bật/tắt đèn; đúp VOL− =
//     full refresh.
//
// LỚP NGỮ CẢNH (thiết kế chốt của vòng này): profile CHỈ áp dụng
// trong ngữ cảnh ĐỌC SÁCH (PAGE_READER). Các ngữ cảnh khác giữ
// nguyên hành vi cũ, profile không can thiệp:
//   - danh sách (Thư viện / Mục lục / Cài đặt / Font): VOL theo quy
//     ước danh sách cũ (ngắn = di chuyển khung chọn hoặc lật trang
//     danh sách tuỳ trang, giữ = lật trang danh sách) — trong ngữ
//     cảnh danh sách, "lật trang" vốn đã có nghĩa là cuộn theo
//     trang danh sách;
//   - trang chính: ngắn = di chuyển khung chọn tile;
//   - trang Đèn: ngắn = tăng/giảm độ sáng.
// Bền hoá qua store (bt_prof + bt_map); module này chỉ giữ trạng
// thái chạy + bảng combo.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "button_classifier.h"  // input_button_t, input_event_type_t

/* Hành động gán được cho một ô nút×kiểu nhấn. Giá trị số được LƯU
 * vào NVS (blob bt_map) — không đổi thứ tự/giá trị khi đã phát hành. */
typedef enum {
    BACT_NONE = 0,        // Không gán
    BACT_PAGE_NEXT,       // Trang sau
    BACT_PAGE_PREV,       // Trang trước
    BACT_CHAPTER_NEXT,    // Chương sau
    BACT_CHAPTER_PREV,    // Chương trước
    BACT_PANEL,           // Mở panel đọc
    BACT_BOOKMARK,        // Đánh dấu trang (bookmark)
    BACT_FULL_REFRESH,    // Làm mới toàn phần
    BACT_HOME,            // Về màn hình chính
    BACT_LIGHT_PAGE,      // Mở panel Đèn
    BACT_BRIGHT_UP,       // Tăng sáng (trực tiếp)
    BACT_BRIGHT_DOWN,     // Giảm sáng (trực tiếp)
    BACT_LIGHT_TOGGLE,    // Bật / tắt đèn
    BACT_COUNT
} btn_action_t;

/* Ô gán: (nút, kiểu nhấn). Thứ tự khớp blob của store:
 * chỉ số ô = nút (0 = VOL+, 1 = VOL−) * 3 + kiểu nhấn
 * (INPUT_EVT_NHAN_NGAN = 0, NHAN_DUP = 1, NHAN_GIU = 2). */
#define BTNMAP_BTN_VOL_UP 0
#define BTNMAP_BTN_VOL_DN 1
#define BTNMAP_SLOT_COUNT 6

#define BTNMAP_SLOT(btn_idx, evt_type) ((btn_idx) * 3 + (int)(evt_type))

typedef enum {
    BTN_PROFILE_COMBO1 = 0,  // Tiêu chuẩn (mặc định)
    BTN_PROFILE_COMBO2,      // Đọc một tay
    BTN_PROFILE_COMBO3,      // Đèn & màn hình
    BTN_PROFILE_CUSTOM,      // Tuỳ chỉnh toàn phần
    BTN_PROFILE_COUNT
} btn_profile_t;

// Khởi tạo từ dữ liệu store: profile đang dùng + bản đồ tuỳ chỉnh
// (custom_map == NULL hoặc dữ liệu hỏng -> hạt giống = Combo 1).
void btnmap_init(uint8_t profile, const uint8_t *custom_map);

/* --- Phím cảm ứng mặt trước (KEYS2) --------------------------------
 * Ô của bản đồ phím trước: chỉ số = (phím: 0 = FRONT-L, 1 = FRONT-M,
 * 2 = FRONT-R) * 3 + kiểu nhấn (NGAN = 0, DUP = 1, GIU = 2) — cùng
 * quy ước thứ tự với ô VOL. */
#define BTNMAP_FRONT_SLOT_COUNT 9
#define BTNMAP_FRONT_SLOT(btn_idx, evt_type) \
    ((btn_idx) * 3 + (int)(evt_type))

/* Hành động điều hướng cho phím trước NGOÀI ngữ cảnh đọc. Giá trị
 * số được LƯU vào NVS (blob bt_fout) — không đổi khi đã phát hành. */
typedef enum {
    FOUT_NONE = 0,  // Không gán
    FOUT_BACK,      // Back (đích theo trang hiện tại — main quyết)
    FOUT_HOME,      // Về màn hình chính
    FOUT_COUNT
} front_out_action_t;

// Nạp hai bản đồ phím trước từ store; NULL hoặc dữ liệu hỏng ->
// mặc định (đúng hành vi trước KEYS2). Gọi sau btnmap_init.
void btnmap_front_init(const uint8_t *front_map,
                       const uint8_t *front_out_map);

// Hành động hiệu lực cho một sự kiện nút trong ngữ cảnh đọc:
// VOL tra bảng profile/blob tuỳ chỉnh; FRONT-L/M/R tra bản đồ phím
// trước (mặc định hoặc đã lưu NVS); POWER/AI luôn BACT_NONE.
btn_action_t btnmap_action_for(input_button_t btn,
                               input_event_type_t type);

// Hành động điều hướng của phím trước ngoài ngữ cảnh đọc.
front_out_action_t btnmap_front_out_action_for(input_button_t btn,
                                               input_event_type_t type);

// Truy cập theo ô (phục vụ trang Nút bấm + bền hoá):
btn_action_t btnmap_front_get(int slot);
void btnmap_front_set(int slot, btn_action_t act);
void btnmap_front_reset(void);  // về mặc định trong-đọc
void btnmap_front_export(uint8_t out[BTNMAP_FRONT_SLOT_COUNT]);
front_out_action_t btnmap_front_out_get(int slot);
void btnmap_front_out_set(int slot, front_out_action_t act);
void btnmap_front_out_reset(void);  // về mặc định ngoài-đọc
void btnmap_front_out_export(uint8_t out[BTNMAP_FRONT_SLOT_COUNT]);

const char *btn_front_slot_name(int slot);  // "Cảm ứng Trái · Ngắn"...
const char *btn_front_out_action_name(front_out_action_t act);

uint8_t btnmap_profile(void);
// Đổi profile đang dùng. Sang CUSTOM: giữ nguyên bản đồ tuỳ chỉnh
// hiện có (không ghi đè). Trả profile sau khi đặt (đã kẹp hợp lệ).
uint8_t btnmap_set_profile(uint8_t profile);

// Truy cập theo ô (phục vụ trang Nút bấm + bền hoá):
btn_action_t btnmap_effective_slot(int slot);  // theo profile đang dùng
btn_action_t btnmap_custom_get(int slot);
void btnmap_custom_set(int slot, btn_action_t act);
// Khi người dùng sửa một ô trong lúc đang ở combo: chuyển sang
// CUSTOM với hạt giống = bản đồ combo hiện tại, rồi mới sửa ô đó.
void btnmap_custom_begin_from_current(void);
void btnmap_custom_export(uint8_t out[BTNMAP_SLOT_COUNT]);

const char *btn_action_name(btn_action_t act);    // nhãn tiếng Việt đầy đủ
const char *btn_profile_name(uint8_t profile);    // "Combo 1 — Tiêu chuẩn"...
const char *btn_slot_name(int slot);              // "VOL+ · Ngắn" ...

// Log toàn bộ ánh xạ hiệu lực (phân xử từ xa sau khi flash).
void btnmap_log_effective(const char *why);
