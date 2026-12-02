// docmd5.h — Partial-MD5 dinh danh file sach (dung cho cache bia library).
//
// Thuat toan lay mau partial-MD5 (12 mau 1024 byte, dung ROM MD5 API
// esp_rom_md5 cua IDF):
//
//   step = 1024, sample size = 1024 byte
//   for i = -1 .. 10:
//       offset = (i < 0) ? 0 : (step << (2*i))  // 0, 1024, 4096, 16384, ...
//       doc toi da 1024 byte tai offset, nap vao MD5 neu doc duoc
//   document = md5 hex thuong (32 ky tu)
//
// File rong (0 byte) hoac seek vuot EOF -> mau bi bo qua.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define DOCMD5_HEX_LEN 32

/* Partial-MD5 cua FILE tai path. false neu khong mo duoc file. */
bool doc_partial_md5_file(const char *path, char out_hex[DOCMD5_HEX_LEN + 1]);

/* MD5 hex cua mot vung nho (dung cho kiem chung + auth phu). */
void doc_md5_hex(const void *data, size_t len, char out_hex[DOCMD5_HEX_LEN + 1]);

#ifdef __cplusplus
}
#endif
