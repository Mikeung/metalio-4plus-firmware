// docmd5.c — xem docmd5.h. Thuat toan lay mau partial-MD5:
// 12 mau 1024 byte tai offset 0 (i = -1) va 1024 << (2i) cho i = 0..10.
#define _POSIX_C_SOURCE 200809L /* fseeko/off_t ca tren host lan IDF */

#include "docmd5.h"

#include <stdint.h>
#include <stdio.h>
#include <sys/types.h>

#include "esp_rom_md5.h"

#define DOCMD5_SAMPLE 1024
#define DOCMD5_STEP 1024

static void digest_hex(const uint8_t digest[16],
                       char out_hex[DOCMD5_HEX_LEN + 1]) {
    static const char hexd[] = "0123456789abcdef";
    for (int i = 0; i < 16; i++) {
        out_hex[i * 2] = hexd[digest[i] >> 4];
        out_hex[i * 2 + 1] = hexd[digest[i] & 0x0F];
    }
    out_hex[DOCMD5_HEX_LEN] = '\0';
}

void doc_md5_hex(const void *data, size_t len,
                 char out_hex[DOCMD5_HEX_LEN + 1]) {
    uint8_t digest[16];
    md5_context_t ctx;
    esp_rom_md5_init(&ctx);
    esp_rom_md5_update(&ctx, data, (uint32_t)len);
    esp_rom_md5_final(digest, &ctx);
    digest_hex(digest, out_hex);
}

bool doc_partial_md5_file(const char *path,
                          char out_hex[DOCMD5_HEX_LEN + 1]) {
    if (path == NULL || out_hex == NULL) {
        return false;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return false;
    }
    uint8_t sample[DOCMD5_SAMPLE];
    md5_context_t ctx;
    esp_rom_md5_init(&ctx);
    for (int i = -1; i <= 10; i++) {
        /* i = -1 -> 0 (LuaJIT bit.lshift(1024, -2) tran 32 bit thanh 0);
         * i >= 0 -> 1024 << (2i). */
        uint64_t off = (i < 0) ? 0
                               : ((uint64_t)DOCMD5_STEP << (2 * i));
        if (fseeko(f, (off_t)off, SEEK_SET) != 0) {
            continue; /* seek loi/vuot EOF: bo mau */
        }
        size_t n = fread(sample, 1, sizeof(sample), f);
        if (n > 0) {
            esp_rom_md5_update(&ctx, sample, (uint32_t)n);
        }
    }
    fclose(f);
    uint8_t digest[16];
    esp_rom_md5_final(digest, &ctx);
    digest_hex(digest, out_hex);
    return true;
}
