// host_test_syncplan.c — Kiem chung logic doi chieu ke hoach dong
// bo thu muc (main/syncplan.c, thuan C) tren host.
//
// Build: xem run_host_test_syncplan.sh (gcc host, -Werror).
#include <stdio.h>
#include <string.h>

#include "syncplan.h"

static int s_fail = 0;
static int s_total = 0;

#define HA "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
#define HB "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"
#define HC "cccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccccc"

static void check(const char *what, int cond) {
    s_total++;
    if (!cond) {
        s_fail++;
        printf("FAIL: %s\n", what);
    }
}

/* Chay mot ca: so sanh va doi chieu trang thai ky vong + danh sach
 * device_only ky vong (theo ten). */
static void run_case(const char *label,
                     const syncplan_entry_t *phone, int n_phone,
                     const syncplan_entry_t *device, int n_device,
                     const syncplan_status_t *expect_status,
                     const char *const *expect_only, int n_expect_only) {
    syncplan_status_t st[16];
    int only[16];
    int n_only = -1;
    int rc = syncplan_compare(phone, n_phone, device, n_device, st,
                              only, 16, &n_only);
    char buf[160];
    snprintf(buf, sizeof(buf), "%s: rc=0", label);
    check(buf, rc == 0);
    if (rc != 0) return;
    for (int i = 0; i < n_phone; i++) {
        snprintf(buf, sizeof(buf), "%s: phone[%d] status", label, i);
        check(buf, st[i] == expect_status[i]);
    }
    snprintf(buf, sizeof(buf), "%s: device_only count", label);
    check(buf, n_only == n_expect_only);
    if (n_only == n_expect_only) {
        for (int i = 0; i < n_expect_only; i++) {
            snprintf(buf, sizeof(buf), "%s: device_only[%d]", label, i);
            check(buf, strcmp(device[only[i]].name, expect_only[i]) == 0);
        }
    }
}

int main(void) {
    /* 1. File moi: chi co o dien thoai, may rong. */
    {
        const syncplan_entry_t ph[] = {{"moi.epub", 100, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_NEW};
        run_case("new", ph, 1, NULL, 0, ex, NULL, 0);
    }
    /* 2. Giong het: cung ten + cung hash -> SAME. */
    {
        const syncplan_entry_t ph[] = {{"sach.epub", 100, HA}};
        const syncplan_entry_t dv[] = {{"sach.epub", 100, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_SAME};
        run_case("same", ph, 1, dv, 1, ex, NULL, 0);
    }
    /* 3. Size khac nhung hash giong -> van SAME (hash la trong tai). */
    {
        const syncplan_entry_t ph[] = {{"sach.epub", 999, HA}};
        const syncplan_entry_t dv[] = {{"sach.epub", 100, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_SAME};
        run_case("same-size-khac", ph, 1, dv, 1, ex, NULL, 0);
    }
    /* 4. Cung ten, hash khac -> DIFFERENT. */
    {
        const syncplan_entry_t ph[] = {{"sach.epub", 100, HB}};
        const syncplan_entry_t dv[] = {{"sach.epub", 100, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_DIFFERENT};
        run_case("different", ph, 1, dv, 1, ex, NULL, 0);
    }
    /* 5. File chi co tren may -> device_only. */
    {
        const syncplan_entry_t ph[] = {{"a.epub", 1, HA}};
        const syncplan_entry_t dv[] = {{"a.epub", 1, HA}, {"b.txt", 2, HB}};
        const syncplan_status_t ex[] = {SYNCPLAN_SAME};
        const char *only[] = {"b.txt"};
        run_case("device-only", ph, 1, dv, 2, ex, only, 1);
    }
    /* 6. Ca hai danh sach rong. */
    {
        run_case("rong", NULL, 0, NULL, 0, NULL, NULL, 0);
    }
    /* 7. Ten tieng Viet co dau (UTF-8) khop chinh xac -> SAME;
     *    ten khac dau -> NEW + device_only. */
    {
        const syncplan_entry_t ph[] = {
            {"Truyện Kiếm Hiệp.epub", 10, HA},
            {"Sách Mới.txt", 20, HB},
        };
        const syncplan_entry_t dv[] = {
            {"Truyện Kiếm Hiệp.epub", 10, HA},
            {"Sách Cũ.txt", 30, HC},
        };
        const syncplan_status_t ex[] = {SYNCPLAN_SAME, SYNCPLAN_NEW};
        const char *only[] = {"Sách Cũ.txt"};
        run_case("tieng-viet", ph, 2, dv, 2, ex, only, 1);
    }
    /* 8. Ten chi khac hoa thuong -> van khop (FAT). */
    {
        const syncplan_entry_t ph[] = {{"SACH.EPUB", 5, HA}};
        const syncplan_entry_t dv[] = {{"sach.epub", 5, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_SAME};
        run_case("hoa-thuong", ph, 1, dv, 1, ex, NULL, 0);
    }
    /* 9. Hash hex khac hoa thuong -> SAME. */
    {
        const syncplan_entry_t ph[] = {{"s.epub", 5,
            "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"}};
        const syncplan_entry_t dv[] = {{"s.epub", 5, HA}};
        const syncplan_status_t ex[] = {SYNCPLAN_SAME};
        run_case("hash-hoa-thuong", ph, 1, dv, 1, ex, NULL, 0);
    }
    /* 10. Thieu hash phia dien thoai: lui ve so size. */
    {
        const syncplan_entry_t ph[] = {
            {"x.epub", 50, ""},
            {"y.epub", 60, NULL},
        };
        const syncplan_entry_t dv[] = {
            {"x.epub", 50, HA},
            {"y.epub", 61, HA},
        };
        const syncplan_status_t ex[] = {SYNCPLAN_SAME, SYNCPLAN_DIFFERENT};
        run_case("thieu-hash", ph, 2, dv, 2, ex, NULL, 0);
    }
    /* 11. Tron nhieu trang thai trong mot ke hoach. */
    {
        const syncplan_entry_t ph[] = {
            {"new1.epub", 1, HA},
            {"same.epub", 2, HB},
            {"diff.epub", 3, HC},
            {"new2.txt", 4, HB},
        };
        const syncplan_entry_t dv[] = {
            {"same.epub", 2, HB},
            {"diff.epub", 3, HA},
            {"only.epub", 9, HA},
        };
        const syncplan_status_t ex[] = {SYNCPLAN_NEW, SYNCPLAN_SAME,
                                        SYNCPLAN_DIFFERENT, SYNCPLAN_NEW};
        const char *only[] = {"only.epub"};
        run_case("tron", ph, 4, dv, 3, ex, only, 1);
    }
    /* 12. Tran mang device_only: *count van bao tong that. */
    {
        const syncplan_entry_t dv[] = {
            {"1.epub", 1, HA}, {"2.epub", 1, HA}, {"3.epub", 1, HA}};
        int only[2];
        int n_only = 0;
        int rc = syncplan_compare(NULL, 0, dv, 3, NULL, only, 2, &n_only);
        check("tran-mang: rc=0", rc == 0);
        check("tran-mang: count bao tong 3", n_only == 3);
        check("tran-mang: 2 chi so dau dung",
              only[0] == 0 && only[1] == 1);
    }
    /* 13. Tham so sai -> -1. */
    {
        int n_only = 0;
        check("param: phone NULL nhung n>0",
              syncplan_compare(NULL, 1, NULL, 0, NULL, NULL, 0,
                               &n_only) == -1);
        check("param: count NULL",
              syncplan_compare(NULL, 0, NULL, 0, NULL, NULL, 0,
                               NULL) == -1);
    }

    printf("host_test_syncplan: %d/%d dat\n", s_total - s_fail, s_total);
    return s_fail ? 1 : 0;
}
