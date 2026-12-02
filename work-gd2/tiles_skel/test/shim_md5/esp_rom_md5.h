/* esp_rom_md5.h — SHIM chi dung cho host test (test/host_test_md5.c).
 *
 * Cung cap dung API esp_rom_md5 cua IDF (md5_context_t +
 * esp_rom_md5_init/update/final) bang mot ban cai dat MD5 tham chieu
 * RFC 1321 chay tren host, de docmd5.c that cua firmware duoc kiem
 * chung nguyen van tren PC. KHONG dung trong firmware. */
#pragma once

#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t state[4];
    uint64_t bits;
    uint8_t buf[64];
    size_t buflen;
} md5_context_t;

static inline uint32_t shim_md5_rol(uint32_t x, int n) {
    return (x << n) | (x >> (32 - n));
}

static inline void shim_md5_block(uint32_t st[4], const uint8_t *p) {
    static const uint32_t K[64] = {
        0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf,
        0x4787c62a, 0xa8304613, 0xfd469501, 0x698098d8, 0x8b44f7af,
        0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e,
        0x49b40821, 0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa,
        0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8, 0x21e1cde6,
        0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8,
        0x676f02d9, 0x8d2a4c8a, 0xfffa3942, 0x8771f681, 0x6d9d6122,
        0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
        0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039,
        0xe6db99e5, 0x1fa27cf8, 0xc4ac5665, 0xf4292244, 0x432aff97,
        0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d,
        0x85845dd1, 0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1,
        0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
    static const uint8_t S[64] = {
        7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
        5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
        4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
        6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
    uint32_t m[16];
    for (int i = 0; i < 16; i++) {
        m[i] = (uint32_t)p[i * 4] | ((uint32_t)p[i * 4 + 1] << 8) |
               ((uint32_t)p[i * 4 + 2] << 16) |
               ((uint32_t)p[i * 4 + 3] << 24);
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3];
    for (int i = 0; i < 64; i++) {
        uint32_t f;
        int g;
        if (i < 16) {
            f = (b & c) | (~b & d);
            g = i;
        } else if (i < 32) {
            f = (d & b) | (~d & c);
            g = (5 * i + 1) & 15;
        } else if (i < 48) {
            f = b ^ c ^ d;
            g = (3 * i + 5) & 15;
        } else {
            f = c ^ (b | ~d);
            g = (7 * i) & 15;
        }
        uint32_t tmp = d;
        d = c;
        c = b;
        b = b + shim_md5_rol(a + f + K[i] + m[g], S[i]);
        a = tmp;
    }
    st[0] += a;
    st[1] += b;
    st[2] += c;
    st[3] += d;
}

static inline void esp_rom_md5_init(md5_context_t *ctx) {
    ctx->state[0] = 0x67452301;
    ctx->state[1] = 0xefcdab89;
    ctx->state[2] = 0x98badcfe;
    ctx->state[3] = 0x10325476;
    ctx->bits = 0;
    ctx->buflen = 0;
}

static inline void esp_rom_md5_update(md5_context_t *ctx, const void *data,
                                      uint32_t len) {
    const uint8_t *p = (const uint8_t *)data;
    ctx->bits += (uint64_t)len * 8;
    while (len > 0) {
        size_t take = 64 - ctx->buflen;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->buflen, p, take);
        ctx->buflen += take;
        p += take;
        len -= (uint32_t)take;
        if (ctx->buflen == 64) {
            shim_md5_block(ctx->state, ctx->buf);
            ctx->buflen = 0;
        }
    }
}

static inline void esp_rom_md5_final(uint8_t *digest, md5_context_t *ctx) {
    uint64_t bits = ctx->bits;
    uint8_t pad = 0x80;
    esp_rom_md5_update(ctx, &pad, 1);
    uint8_t zero = 0;
    while (ctx->buflen != 56) {
        esp_rom_md5_update(ctx, &zero, 1);
    }
    uint8_t le[8];
    for (int i = 0; i < 8; i++) {
        le[i] = (uint8_t)(bits >> (8 * i));
    }
    /* buflen dang 56 -> update 8 byte nay se day qua block cuoi */
    const uint8_t *p = le;
    uint32_t left = 8;
    while (left > 0) {
        size_t take = 64 - ctx->buflen;
        if (take > left) {
            take = left;
        }
        memcpy(ctx->buf + ctx->buflen, p, take);
        ctx->buflen += take;
        p += take;
        left -= (uint32_t)take;
        if (ctx->buflen == 64) {
            shim_md5_block(ctx->state, ctx->buf);
            ctx->buflen = 0;
        }
    }
    for (int i = 0; i < 4; i++) {
        digest[i * 4] = (uint8_t)(ctx->state[i] & 0xFF);
        digest[i * 4 + 1] = (uint8_t)((ctx->state[i] >> 8) & 0xFF);
        digest[i * 4 + 2] = (uint8_t)((ctx->state[i] >> 16) & 0xFF);
        digest[i * 4 + 3] = (uint8_t)((ctx->state[i] >> 24) & 0xFF);
    }
}
