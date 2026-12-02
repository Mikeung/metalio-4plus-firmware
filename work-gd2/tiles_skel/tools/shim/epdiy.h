// tools/shim/epdiy.h — CHỈ dùng khi biên dịch bản xem trước trên host
// (tools/build_preview.sh). Cung cấp đúng các định nghĩa DỮ LIỆU font của
// epdiy (sao nguyên văn từ components/epdiy/src/epd_internals.h) để các
// header font đã sinh bằng fontconvert.py biên dịch được ngoài target.
// Trên target ESP32, include "epdiy.h" trỏ tới header thật của component.
#pragma once

#include <stdbool.h>
#include <stdint.h>

/// Font data stored PER GLYPH
typedef struct {
    uint16_t width;            ///< Bitmap dimensions in pixels
    uint16_t height;           ///< Bitmap dimensions in pixels
    uint16_t advance_x;        ///< Distance to advance cursor (x axis)
    int16_t left;              ///< X dist from cursor pos to UL corner
    int16_t top;               ///< Y dist from cursor pos to UL corner
    uint32_t compressed_size;  ///< Size of the zlib-compressed font data.
    uint32_t data_offset;      ///< Pointer into EpdFont->bitmap
} EpdGlyph;

/// Glyph interval structure
typedef struct {
    uint32_t first;   ///< The first unicode code point of the interval
    uint32_t last;    ///< The last unicode code point of the interval
    uint32_t offset;  ///< Index of the first code point into the glyph array
} EpdUnicodeInterval;

/// Data stored for FONT AS A WHOLE
typedef struct {
    const uint8_t* bitmap;                ///< Glyph bitmaps, concatenated
    const EpdGlyph* glyph;                ///< Glyph array
    const EpdUnicodeInterval* intervals;  ///< Valid unicode intervals for this font
    uint32_t interval_count;              ///< Number of unicode intervals.
    bool compressed;                      ///< Does this font use compressed glyph bitmaps?
    uint16_t advance_y;                   ///< Newline distance (y axis)
    int ascender;                         ///< Maximal height of a glyph above the base line
    int descender;                        ///< Maximal height of a glyph below the base line
} EpdFont;
