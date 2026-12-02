/*
 * ve_c_fallback.c — Ban C thuan cho 3 ham "VE" cua EPDiy upstream.
 *
 * Upstream chi co ban assembly Xtensa Vector Extensions (lut.S / diff.S,
 * danh cho ESP32-S3) cho 3 ham nay; tren cac target LCD khong phai S3
 * (cu the: ESP32-S31 RISC-V) chung khong ton tai va link loi. File nay
 * do du an tu viet, cai dat lai dung ngu nghia cua ban assembly:
 *
 * - calc_epd_input_1ppB_1k_S3_VE_aligned: giong he tinh toan cua ham
 *   scalar lookup_pixels_in_VE_LUT trong lut.c cua upstream (ban VE
 *   duoc tron lan voi ban scalar tren cung mot dong o cac canh chua
 *   can chinh nen hai ban bat buoc trung khop tung byte):
 *   moi word input 32-bit (4 byte lech 1ppB) -> 1 byte output gom 4
 *   ket qua LUT dong goi dich 6/4/2/0.
 * - epd_interlace_4bpp_line_VE: giong he _interlace_line_unaligned
 *   trong render.c cua upstream (cung la ban tham chieu ma assembly
 *   song song hoa): interlaced[x] = (to_nibble << 4) | from_nibble,
 *   col_dirtyness[i] |= to[i] ^ from[i], tra ve OR cua moi byte XOR.
 * - epd_apply_line_mask_VE: line[i] &= mask[i] (assembly chi lam tung
 *   khoi 16 byte; ban C lam moi do dai).
 *
 * Chi bien dich khi RENDER_METHOD_LCD ma khong phai ESP32-S3.
 */
#include <esp_attr.h>
#include <stdint.h>
#include <string.h>

#include "render_method.h"

#if defined(RENDER_METHOD_LCD) && !defined(CONFIG_IDF_TARGET_ESP32S3)

/*
 * (PATCHES.md #23) Hot-loop optimisation of the LUT lookup, byte-exact
 * against the scalar reference (proven by host_test):
 * the scalar terms are (uint8_t)(entry << 6/4/2/0); after the 8-bit
 * truncation each term depends only on the LOW byte of the padded
 * 32-bit LUT entry — (E<<6)&0xFF = (E&0x3)<<6, (E<<4)&0xFF =
 * (E&0xF)<<4, (E<<2)&0xFF = (E&0x3F)<<2 — and OR-ing the untruncated
 * terms then truncating once gives the same low byte, since OR is
 * bitwise. So the loop below loads entry low bytes (offset 4*idx,
 * little-endian) instead of full words, and processes 4 input words
 * per iteration so the 16 LUT loads issue back-to-back. The packed
 * output word is stored through memcpy, which stays correct for any
 * epd_input alignment.
 */
static inline uint8_t epd_pack4_from_1k_lut(const uint8_t* lut_bytes, uint32_t in) {
    uint32_t b3 = lut_bytes[((in >> 24) & 0xFF) * 4];
    uint32_t b2 = lut_bytes[((in >> 16) & 0xFF) * 4];
    uint32_t b1 = lut_bytes[((in >> 8) & 0xFF) * 4];
    uint32_t b0 = lut_bytes[(in & 0xFF) * 4];
    return (uint8_t)((b3 << 6) | (b2 << 4) | (b1 << 2) | b0);
}

/*
 * (PATCHES.md #31) All three functions in this file are per-line hot
 * paths, and upstream marks every comparable lookup/mask function in
 * lut.c/render.c with __attribute__((optimize("O3"))) — the project
 * builds at CONFIG_COMPILER_OPTIMIZATION_DEBUG (-Og), so without the
 * attribute these were the ONLY hot render functions compiled -Og.
 * Flash #10 measured the LUT segment at 41-47 us/line against a
 * ~32 us/line drain budget; the attribute aligns this file with
 * upstream's own convention for the same code paths. Semantics are
 * unchanged (host_test still proves byte-exactness).
 */
__attribute__((optimize("O3"))) void IRAM_ATTR calc_epd_input_1ppB_1k_S3_VE_aligned(
    const uint32_t* ld, uint8_t* epd_input, const uint8_t* conversion_lut, uint32_t epd_width
) {
    const uint8_t* lut_bytes = conversion_lut;
    uint32_t n = epd_width / 4;
    uint32_t i = 0;
    for (; i + 4 <= n; i += 4) {
        uint32_t in0 = ld[i];
        uint32_t in1 = ld[i + 1];
        uint32_t in2 = ld[i + 2];
        uint32_t in3 = ld[i + 3];
        uint32_t packed = (uint32_t)epd_pack4_from_1k_lut(lut_bytes, in0)
            | ((uint32_t)epd_pack4_from_1k_lut(lut_bytes, in1) << 8)
            | ((uint32_t)epd_pack4_from_1k_lut(lut_bytes, in2) << 16)
            | ((uint32_t)epd_pack4_from_1k_lut(lut_bytes, in3) << 24);
        memcpy(epd_input + i, &packed, sizeof(packed));
    }
    for (; i < n; i++) {
        epd_input[i] = epd_pack4_from_1k_lut(lut_bytes, ld[i]);
    }
}

__attribute__((optimize("O3"))) uint32_t epd_interlace_4bpp_line_VE(
    const uint8_t* to, const uint8_t* from, uint8_t* interlaced, uint8_t* col_dirtyness,
    int fb_width
) {
    uint32_t dirty = 0;
    for (int i = 0; i < fb_width / 2; i++) {
        uint8_t d = (uint8_t)(to[i] ^ from[i]);
        col_dirtyness[i] |= d;
        dirty |= d;
    }
    for (int x = 0; x < fb_width; x++) {
        uint8_t t = (x % 2) ? (to[x / 2] >> 4) : (to[x / 2] & 0x0F);
        uint8_t f = (x % 2) ? (from[x / 2] >> 4) : (from[x / 2] & 0x0F);
        interlaced[x] = (uint8_t)((t << 4) | f);
    }
    return dirty;
}

__attribute__((optimize("O3"))) void epd_apply_line_mask_VE(
    uint8_t* line, const uint8_t* mask, int mask_len
) {
    // (PATCHES.md #23) word-wise AND for the aligned bulk (bitwise AND
    // is per-byte, so this is semantics-identical for every length);
    // the byte loop keeps the original behaviour for any tail or
    // unaligned pointers.
    int i = 0;
    if ((((uintptr_t)line | (uintptr_t)mask) & 0x3) == 0) {
        int words = mask_len / 4;
        uint32_t* line32 = (uint32_t*)line;
        const uint32_t* mask32 = (const uint32_t*)mask;
        for (int w = 0; w < words; w++) {
            line32[w] &= mask32[w];
        }
        i = words * 4;
    }
    for (; i < mask_len; i++) {
        line[i] &= mask[i];
    }
}

#endif  // RENDER_METHOD_LCD && !ESP32S3
