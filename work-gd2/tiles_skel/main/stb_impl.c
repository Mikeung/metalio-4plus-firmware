// stb_impl.c — TU duy nhất chứa phần hiện thực của stb_truetype
// (v1.26, public domain — Sean Barrett; xem stb_truetype.h và
// THIRD_PARTY_NOTICES.md ở gốc project). Mọi TU khác chỉ include
// header để lấy khai báo.
//
// stb_truetype không kiểm tra biên offset trong file font (cảnh báo
// ngay đầu header gốc): module ttf_font.c của dự án bọc thêm lớp kiểm
// chứng riêng (trần kích thước file, stbtt_InitFont, rasterize thử
// glyph tiếng Việt) trước khi font được dùng.
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#include "stb_truetype.h"
#pragma GCC diagnostic pop
