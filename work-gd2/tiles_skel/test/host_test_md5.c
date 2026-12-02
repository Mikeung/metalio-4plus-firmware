// host_test_md5.c — Kiem chung docmd5 (partial-MD5 chuan KOReader)
// tren host bang DUNG docmd5.c cua firmware + shim esp_rom_md5.
// Gia tri ky vong do gen_partial_md5_vectors.py tinh bang Python
// (hashlib) theo cung dac ta thuat toan, cong vector RFC 1321 cho
// MD5 day du. Cach chay: ./run_host_test_md5.sh
#include <stdio.h>
#include <string.h>

#include "../main/docmd5.h"

static int s_fail;

#define CHECK(cond, ...)                                   \
    do {                                                   \
        if (!(cond)) {                                     \
            printf("FAIL %s:%d: ", __FILE__, __LINE__);    \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
            s_fail++;                                      \
        } else {                                           \
            printf("ok: ");                                \
            printf(__VA_ARGS__);                           \
            printf("\n");                                  \
        }                                                  \
    } while (0)

int main(int argc, char **argv) {
    if (argc < 2) {
        printf("dung: %s <thu muc vectors>\n", argv[0]);
        return 2;
    }
    /* 1) MD5 day du — vector RFC 1321. */
    char hex[DOCMD5_HEX_LEN + 1];
    doc_md5_hex("", 0, hex);
    CHECK(strcmp(hex, "d41d8cd98f00b204e9800998ecf8427e") == 0,
          "md5('') = %s", hex);
    doc_md5_hex("abc", 3, hex);
    CHECK(strcmp(hex, "900150983cd24fb0d6963f7d28e17f72") == 0,
          "md5('abc') = %s", hex);
    const char *fox = "The quick brown fox jumps over the lazy dog";
    doc_md5_hex(fox, strlen(fox), hex);
    CHECK(strcmp(hex, "9e107d9d372bb6826bd81d3542a419d6") == 0,
          "md5(fox) = %s", hex);

    /* 2) Partial-MD5 tung file trong expected.txt: "<file> <hex>". */
    char expath[1024];
    snprintf(expath, sizeof(expath), "%s/expected.txt", argv[1]);
    FILE *ef = fopen(expath, "r");
    if (!ef) {
        printf("FAIL: khong mo duoc %s\n", expath);
        return 1;
    }
    char name[256], want[DOCMD5_HEX_LEN + 1];
    int nfiles = 0;
    while (fscanf(ef, "%255s %32s", name, want) == 2) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", argv[1], name);
        char got[DOCMD5_HEX_LEN + 1];
        bool ok = doc_partial_md5_file(path, got);
        CHECK(ok && strcmp(got, want) == 0,
              "partialMD5(%s) = %s (ky vong %s)", name,
              ok ? got : "(loi mo file)", want);
        nfiles++;
    }
    fclose(ef);
    CHECK(nfiles >= 4, "da kiem %d file mau", nfiles);

    /* 3) File khong ton tai -> false. */
    char got[DOCMD5_HEX_LEN + 1];
    CHECK(!doc_partial_md5_file("/khong/co/file/nay.bin", got),
          "file khong ton tai tra false");

    printf(s_fail ? "HOST TEST MD5: THAT BAI (%d)\n" : "HOST TEST MD5: PASS\n",
           s_fail);
    return s_fail ? 1 : 0;
}
