// png_gray.h — Giải mã PNG tối thiểu -> ảnh xám 8-bit (THUẦN C: nén
// IDAT và cấp phát do caller cung cấp, nên chạy được trên host cho
// host test; trên máy thật caller là module epub với ROM tinfl +
// heap PSRAM).
//
// Phạm vi hỗ trợ (đủ cho ảnh bìa EPUB thông thường):
//   - color type 0 (xám), 2 (RGB), 3 (palette), 4 (xám+alpha),
//     6 (RGBA); bit depth 1/2/4/8/16 (chuẩn hoá về 8-bit);
//   - KHÔNG hỗ trợ Adam7 interlace (trả PNG_ERR_INTERLACED — bìa
//     interlace rất hiếm; caller log rõ và bỏ qua bìa);
//   - alpha: trộn lên nền trắng (đúng ngữ cảnh hiển thị trên giấy
//     trắng của e-ink);
//   - trần: mỗi chiều <= 8192 px, tổng <= 16 triệu pixel, dữ liệu
//     sau giải nén <= 64 MB.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void *(*png_alloc_fn)(void *ctx, size_t n);
typedef void (*png_free_fn)(void *ctx, void *p);
// Giải nén 1 luồng zlib (có header zlib + adler32 ở cuối như IDAT).
// Trả 0 khi thành công và ghi đúng out_len byte.
typedef int (*png_inflate_fn)(void *ctx, const uint8_t *in, size_t in_len,
                              uint8_t *out, size_t out_len);

typedef enum {
    PNG_OK = 0,
    PNG_ERR_ARG,
    PNG_ERR_FORMAT,      // không phải PNG / chunk hỏng / CRC bỏ qua
    PNG_ERR_INTERLACED,  // Adam7 — chưa hỗ trợ
    PNG_ERR_UNSUPPORTED, // color type / bit depth lạ
    PNG_ERR_TOO_BIG,     // vượt trần kích thước đã chọn
    PNG_ERR_INFLATE,
    PNG_ERR_NOMEM,
} png_err_t;

typedef struct {
    uint8_t *gray;  // w*h byte, 0 = đen, 255 = trắng (sở hữu: caller)
    uint32_t w;
    uint32_t h;
} png_gray_t;

png_err_t png_decode_gray(const uint8_t *data, size_t len,
                          png_inflate_fn inflate, void *inflate_ctx,
                          png_alloc_fn alloc, png_free_fn free_fn,
                          void *alloc_ctx, png_gray_t *out);
void png_gray_release(png_gray_t *img, png_free_fn free_fn, void *alloc_ctx);
const char *png_err_name(png_err_t err);
