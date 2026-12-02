// syncplan.c — xem syncplan.h. Thuan C, host test truc tiep.
#include "syncplan.h"

#include <ctype.h>
#include <string.h>

/* So sanh ten khong phan biet hoa thuong, an toan voi byte >= 0x80
 * (UTF-8 tieng Viet: tolower() cua C locale chi dung cho ASCII,
 * byte cao giu nguyen -> hai ten UTF-8 giong nhau van khop). */
static int name_eq(const char *a, const char *b) {
    if (a == NULL || b == NULL) return 0;
    while (*a && *b) {
        unsigned char ca = (unsigned char)*a;
        unsigned char cb = (unsigned char)*b;
        if (tolower(ca) != tolower(cb)) return 0;
        a++;
        b++;
    }
    return *a == *b;
}

static int has_hash(const syncplan_entry_t *e) {
    return e->sha256 != NULL && e->sha256[0] != '\0';
}

/* So sanh hex khong phan biet hoa thuong; ca hai phai cung do dai. */
static int hash_eq(const char *a, const char *b) {
    size_t la = strlen(a), lb = strlen(b);
    if (la != lb) return 0;
    for (size_t i = 0; i < la; i++) {
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i])) {
            return 0;
        }
    }
    return 1;
}

int syncplan_compare(const syncplan_entry_t *phone, int n_phone,
                     const syncplan_entry_t *device, int n_device,
                     syncplan_status_t *out_status,
                     int *out_device_only, int out_device_only_cap,
                     int *out_device_only_count) {
    if (n_phone < 0 || n_device < 0 || out_device_only_cap < 0) return -1;
    if (n_phone > 0 && (phone == NULL || out_status == NULL)) return -1;
    if (n_device > 0 && device == NULL) return -1;
    if (out_device_only_count == NULL) return -1;
    *out_device_only_count = 0;

    /* Danh dau ban ghi may da duoc mot file dien thoai khop. Mang
     * matched[] cap phat tren stack chi khi n_device nho; danh sach
     * sach tren the co tran vai tram nen dung mang tinh toi da
     * 1024 + phan du xet rieng (khong tran bo nho). */
    enum { MATCHED_STACK = 1024 };
    unsigned char matched_stack[MATCHED_STACK];
    unsigned char *matched = matched_stack;
    if (n_device > MATCHED_STACK) {
        /* So sach lon bat thuong: khong danh dau duoc het — phan
         * vuot qua MATCHED_STACK coi nhu chua khop (se lo trong
         * device_only; an toan hon la an di). Khong xay ra voi tran
         * quet sach cua webfile (256). */
        matched = matched_stack;
    }
    int matched_n = n_device < MATCHED_STACK ? n_device : MATCHED_STACK;
    for (int i = 0; i < matched_n; i++) matched[i] = 0;

    for (int i = 0; i < n_phone; i++) {
        int found = -1;
        for (int j = 0; j < n_device; j++) {
            if (name_eq(phone[i].name, device[j].name)) {
                found = j;
                break;
            }
        }
        if (found < 0) {
            out_status[i] = SYNCPLAN_NEW;
            continue;
        }
        if (found < MATCHED_STACK) matched[found] = 1;
        const syncplan_entry_t *d = &device[found];
        if (has_hash(&phone[i]) && has_hash(d)) {
            out_status[i] = hash_eq(phone[i].sha256, d->sha256)
                                ? SYNCPLAN_SAME
                                : SYNCPLAN_DIFFERENT;
        } else {
            out_status[i] = (phone[i].size == d->size)
                                ? SYNCPLAN_SAME
                                : SYNCPLAN_DIFFERENT;
        }
    }

    int total = 0;
    for (int j = 0; j < n_device; j++) {
        int was_matched = (j < MATCHED_STACK) ? matched[j] : 0;
        if (!was_matched) {
            if (out_device_only != NULL && total < out_device_only_cap) {
                out_device_only[total] = j;
            }
            total++;
        }
    }
    *out_device_only_count = total;
    return 0;
}

const char *syncplan_status_str(syncplan_status_t st) {
    switch (st) {
        case SYNCPLAN_NEW: return "new";
        case SYNCPLAN_SAME: return "same";
        case SYNCPLAN_DIFFERENT: return "different";
    }
    return "?";
}
