// host_test_devcode.c — Kiem chung thuan toan sinh ma may
// (main/devcode.c, ham devcode_from_mac) tren host.
//
// Khong tham so: chay bo vector co dinh (MAC -> ma ky vong, cac
// gia tri ky vong tinh bang cung thuan toan o dang Python doc lap
// trong mock_portal_device_test.py — hai phia phai khop nhau).
// Mot tham so "XX:XX:XX:XX:XX:XX": in ma may cua MAC do ra stdout
// (mock test Python goi de doi chieu C <-> Python).
//
// Build: gcc -DDEVCODE_NO_ESP -I main test/host_test_devcode.c
//          main/devcode.c -o test/host_test_devcode
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "devcode.h"

static const struct {
    uint8_t mac[6];
    const char *expect;
} VECTORS[] = {
    {{0x02, 0x11, 0x22, 0x33, 0x44, 0x55}, "MTL-24H3-6H2N"},
    {{0x00, 0x00, 0x00, 0x00, 0x00, 0x00}, "MTL-0000-0000"},
    {{0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}, "MTL-ZZZZ-ZZZZ"},
    {{0x1C, 0x29, 0x04, 0x11, 0x22, 0x33}, "MTL-5421-28HK"},
    /* Byte 0 (OUI cao) KHONG tham gia: doi byte 0 -> ma giu nguyen
     * (40 bit thap la mac[1..5]). */
    {{0xAA, 0x11, 0x22, 0x33, 0x44, 0x55}, "MTL-24H3-6H2N"},
};

int main(int argc, char **argv) {
    if (argc == 2) {
        unsigned b[6];
        if (sscanf(argv[1], "%x:%x:%x:%x:%x:%x", &b[0], &b[1], &b[2],
                   &b[3], &b[4], &b[5]) != 6) {
            fprintf(stderr, "MAC khong hop le: %s\n", argv[1]);
            return 2;
        }
        uint8_t mac[6];
        for (int i = 0; i < 6; i++) {
            mac[i] = (uint8_t)b[i];
        }
        char out[DEVCODE_STR_LEN];
        devcode_from_mac(mac, out);
        printf("%s\n", out);
        return 0;
    }
    int fails = 0;
    for (size_t i = 0; i < sizeof(VECTORS) / sizeof(VECTORS[0]); i++) {
        char out[DEVCODE_STR_LEN];
        devcode_from_mac(VECTORS[i].mac, out);
        bool ok = strcmp(out, VECTORS[i].expect) == 0 &&
                  strlen(out) == DEVCODE_STR_LEN - 1;
        printf("[%s] MAC %02X:%02X:%02X:%02X:%02X:%02X -> %s "
               "(ky vong %s)\n",
               ok ? "PASS" : "FAIL", VECTORS[i].mac[0],
               VECTORS[i].mac[1], VECTORS[i].mac[2], VECTORS[i].mac[3],
               VECTORS[i].mac[4], VECTORS[i].mac[5], out,
               VECTORS[i].expect);
        if (!ok) {
            fails++;
        }
    }
    printf("==== devcode: %s ====\n", fails == 0 ? "PASS" : "FAIL");
    return fails == 0 ? 0 : 1;
}
