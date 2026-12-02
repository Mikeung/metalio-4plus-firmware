// display_epd.h — Backend hiển thị THẬT cho khung tiles (GĐ2 tích hợp).
//
// Thay vai trò của display_stub ở vòng khung: cấp framebuffer logic
// 684x1216 (PSRAM) cho lớp ui/fb/text, và "present" bằng cách:
//   1. chép (kèm xoay 90°) vùng cần vẽ từ framebuffer logic sang
//      framebuffer native 1216x684 của epd_hl;
//   2. bật điện panel (panel_power_on — trình tự TPS của stock),
//      gọi epd_hl_update_area / epd_hl_update_screen ở MODE_GC16,
//      log mã lỗi + thời gian của MỌI lần update;
//   3. tắt điện panel ngay khi vẽ xong (điện chỉ bật trong lúc refresh,
//      đúng mô hình máy đọc sách + giữ ngân sách rail của kiến trúc an
//      toàn GĐ1: mỗi chu trình ~2 giây, xa dưới ngưỡng watchdog 45 s).
//
// Điều kiện tiên quyết (main lo trước khi gọi init):
//   - PSRAM sẵn sàng; bus I2C đã tạo; panel_power_bind() đã gọi;
//   - epd_init(&metalio_epd_board, &metalio_display, EPD_LUT_64K) đã
//     chạy — EPD_LUT_64K là điều kiện của patch #33 (đường LUT nhanh),
//     thiếu là rơi về đường C fallback chậm đã đo ở GĐ1.
#pragma once

#include "esp_err.h"
#include "fb.h"
#include "ui.h"  // ui_rect_t

// Cấp framebuffer logic (PSRAM) + epd_hl_init với waveform stock.
// Trả fb_t cho lớp UI, NULL nếu cấp phát/init lỗi.
fb_t *display_epd_init(void);

// Chu trình boot: bật điện -> epd_clear() (đưa panel về trắng đã biết)
// -> chép toàn framebuffer logic -> update GC16 toàn màn -> tắt điện.
// Dùng cho lần vẽ đầu tiên sau boot.
esp_err_t display_epd_boot_present(const fb_t *fb, const char *what);

// Vẽ lại sau tương tác: ui_area == NULL -> update toàn màn; ngược lại
// chép đúng vùng UI đó rồi update vùng native tương ứng. Mỗi lần gọi
// là một chu trình bật->vẽ->tắt điện riêng. Trả ESP_OK khi update
// thành công tuyệt đối (err == EPD_DRAW_SUCCESS); ESP_FAIL khi update
// trả lỗi (chi tiết đã log) hoặc bật điện lỗi (trả mã lỗi gốc).
esp_err_t display_epd_present(const fb_t *fb, const ui_rect_t *ui_area,
                              const char *what);

// P4 (làn panel-fix): yêu cầu present KẾ TIẾP chạy một chu trình
// clear toàn phần GC16 từ nền trắng (epd_clear + set_all_white)
// trước khi vẽ nội dung — như present lúc boot. Powerman gọi khi
// máy vừa thức khỏi screen-off/khoá; present đầu tiên sau ngủ sâu
// đã là boot present (vốn có clear). Cờ tự xoá sau một present.
/* Ve toan man bang waveform 48 khung day du (lam moi chong bong ma);
 * display_epd_present dung ban rut gon nhanh. */
esp_err_t display_epd_present_full(const fb_t *fb, const char *what);
/* Lat trang sach / chuyen trang / chuyen tab: GL16 37 khung da loc
 * pha dao nen (giu 16 muc xam va chu den dam, khong nhay den);
 * display_epd_present (UI nhanh) dung DU 20 khung;
 * display_epd_present_fast dung DU-8 cuc ngan cho go phim. */
esp_err_t display_epd_present_text(const fb_t *fb, const ui_rect_t *ui_area,
                                   const char *what);
esp_err_t display_epd_present_fast(const fb_t *fb, const ui_rect_t *ui_area,
                                   const char *what);

void display_epd_request_wake_clear(void);

/* Callback bao ban khi EPDiy dang day DMA/LCD (dung cho TTS tam nghi
 * phia song song vtts_par de tranh tranh bang thong PSRAM). */
typedef void (*display_busy_cb_t)(bool busy);
void display_epd_set_busy_cb(display_busy_cb_t cb);

// Chụp màn hình từ xa: dump framebuffer logic (684x1216, 4bpp) ra
// console dạng base64 giữa hai marker ==SHOT BEGIN== / ==SHOT END==,
// để tool phía Mac/VM tái tạo PNG pixel-perfect (phục vụ bài quảng bá
// tuyển tester). Không làm gì nếu display chưa init xong.
void display_epd_dump_shot(void);
