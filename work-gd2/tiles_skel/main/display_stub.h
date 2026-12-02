// display_stub.h — Backend hiển thị STUB cho vòng khung GĐ2.
//
// Chưa gọi epd thật (driver panel đang thuộc làn GĐ1): backend này chỉ cấp
// phát framebuffer trong PSRAM và "flush" bằng cách tính checksum + ghi log.
// Bản xem trước dạng PGM được xuất bằng tools/preview trên host — dùng CHUNG
// mã vẽ fb/text/ui với firmware nên hình xem trước trung thực với những gì
// code sẽ vẽ lên panel. Khi làn GĐ1 xong, flush sẽ thay bằng: chép/xoay
// buffer logic sang framebuffer của epd_hl rồi epd_hl_update_screen().
#pragma once

#include <stdint.h>

#include "fb.h"

// Cấp phát framebuffer (PSRAM) và trả fb_t đã gắn buffer. NULL nếu hết bộ nhớ.
fb_t *display_stub_init(void);

// "Đẩy" framebuffer ra màn hình: bản stub chỉ tính checksum FNV-1a và log
// kèm nhãn `tag` để đối chiếu giữa các lần vẽ khi chạy trên máy thật.
uint32_t display_stub_flush(const fb_t *fb, const char *tag);
