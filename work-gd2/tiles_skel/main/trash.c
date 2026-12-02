// trash.c — xem trash.h. Code gốc tách nguyên vẹn từ mirror.c
// (GĐ5-E): tên thùng rác, đếm, dọn quá hạn và chuyển file.
#include "trash.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "esp_log.h"
#include "periph.h" /* periph_rtc_epoch_utc */

static const char *TAG = "trash";

static bool rtc_now(time_t *out) {
    if (periph_rtc_epoch_utc(out) != ESP_OK) {
        return false;
    }
    return *out > (time_t)1700000000; /* RTC chua set thi bo qua */
}

static void ensure_trash_dir(void) {
    if (mkdir(TRASH_DIR, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir %s loi errno=%d", TRASH_DIR, errno);
    }
}

/* Ten file trong thung rac: "<epoch>__<label phang hoa '/','__'>". */
static void trash_name_for(const char *label, time_t epoch, char *out,
                           size_t out_sz) {
    char flat[256];
    snprintf(flat, sizeof(flat), "%s", label);
    for (char *p = flat; *p; p++) {
        if (*p == '/') *p = '_';
    }
    snprintf(out, out_sz, "%lld__%s", (long long)epoch, flat);
}

int trash_count(void) {
    int n = 0;
    DIR *d = opendir(TRASH_DIR);
    if (!d) {
        return 0;
    }
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] != '.') {
            n++;
        }
    }
    closedir(d);
    return n;
}

/* Don cac muc trong thung rac qua 30 ngay (goi dau phien). */
void trash_purge_old(void) {
    time_t now;
    if (!rtc_now(&now)) {
        ESP_LOGI(TAG, "thung rac: RTC chua hop le — bo qua don cu");
        return;
    }
    DIR *d = opendir(TRASH_DIR);
    if (!d) {
        return;
    }
    int purged = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') {
            continue;
        }
        char *sep = strstr(de->d_name, "__");
        if (!sep) {
            continue;
        }
        long long epoch = strtoll(de->d_name, NULL, 10);
        if (epoch > 0 && now - (time_t)epoch > TRASH_KEEP_SECONDS) {
            char full[320];
            snprintf(full, sizeof(full), "%s/%s", TRASH_DIR,
                     de->d_name);
            if (unlink(full) == 0) {
                purged++;
                ESP_LOGI(TAG, "thung rac: don vinh vien muc qua 30 "
                              "ngay: %s",
                         de->d_name);
            }
        }
    }
    closedir(d);
    if (purged) {
        ESP_LOGI(TAG, "thung rac: da don %d muc qua han", purged);
    }
}

void trash_purge_all(void) {
    DIR *d = opendir(TRASH_DIR);
    if (!d) {
        return;
    }
    struct dirent *de;
    int n = 0;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') {
            continue;
        }
        char full[320];
        snprintf(full, sizeof(full), "%s/%s", TRASH_DIR, de->d_name);
        if (unlink(full) == 0) {
            n++;
        }
    }
    closedir(d);
    ESP_LOGI(TAG, "thung rac: nguoi dung don sach %d muc", n);
}

esp_err_t trash_move_abs(const char *src_abs, const char *label) {
    ensure_trash_dir();
    time_t now = 0;
    (void)rtc_now(&now);
    char name[288];
    trash_name_for(label, now, name, sizeof(name));
    char dst[320];
    snprintf(dst, sizeof(dst), "%s/%s", TRASH_DIR, name);
    if (rename(src_abs, dst) != 0) {
        /* Trung ten (hai file cung ten phang) — them hau to. */
        char dst2[336];
        snprintf(dst2, sizeof(dst2), "%s.x", dst);
        if (rename(src_abs, dst2) != 0) {
            struct stat st;
            if (stat(src_abs, &st) != 0) {
                ESP_LOGW(TAG, "thung rac: file da khong con: %s",
                         label);
                return ESP_OK; /* muc tieu da dat: file khong con
                                * o vi tri cu */
            }
            ESP_LOGW(TAG, "thung rac: rename %s loi errno=%d", label,
                     errno);
            return ESP_FAIL;
        }
    }
    ESP_LOGI(TAG, "thung rac: %s -> %s (giu 30 ngay)", label, name);
    return ESP_OK;
}
