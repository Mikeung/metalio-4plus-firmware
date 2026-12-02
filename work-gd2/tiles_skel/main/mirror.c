// mirror.c — xem mirror.h.
#include "mirror.h"

#include <dirent.h>
#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "library.h" /* LIB_MOUNT_POINT */
#include "mirrorplan.h"
#include "onedrive.h"
#include "trash.h" /* thung rac dung chung /.synctrash */
#include "periph.h" /* periph_rtc_epoch_utc */
#include "text.h"
#include "ui.h"
#include "wifi_manager.h"

static const char *TAG = "mirror";

#define SYNCED_DIR LIB_MOUNT_POINT "/Books/Synced"
#define STATE_PATH SYNCED_DIR "/.mirror-state"
#define STATE_TMP_PATH SYNCED_DIR "/.mirror-state.tmp"
#define PART_PATH SYNCED_DIR "/.mirror.part"
#define MIRROR_MAX_ENTRIES 512

typedef struct {
    char path[OD_PATH_MAX];
    char id[OD_ID_MAX];
    uint32_t size;
} ment_t;

/* ---------------- Trang thai ---------------- */

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static struct {
    mirror_phase_t phase;
    mirror_result_t result;
    char status[192];
} s_mi = {.phase = MIRROR_PHASE_IDLE,
          .status = "Chưa đồng bộ lần nào trong phiên này"};
static TaskHandle_t s_task;

static ment_t *s_entries; /* PSRAM */
static int s_n_entries;
static ment_t *s_held; /* PSRAM */
static int s_n_held;
static char *s_cursor; /* PSRAM, cap trong alloc_state() (lan RAM) */
static bool s_baseline;
static bool s_anchor_seen;
static bool s_state_loaded;
static int s_trash_count;

static void set_status(const char *fmt, ...) {
    char buf[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_mi.status, sizeof(s_mi.status), "%s", buf);
    portEXIT_CRITICAL(&s_mux);
}

static void finish(mirror_phase_t phase, const char *msg, int dl,
                   int trashed, int held, int failed) {
    portENTER_CRITICAL(&s_mux);
    s_mi.result.phase = phase;
    snprintf(s_mi.result.message, sizeof(s_mi.result.message), "%s",
             msg);
    s_mi.result.downloaded = dl;
    s_mi.result.trashed = trashed;
    s_mi.result.held = held;
    s_mi.result.failed = failed;
    snprintf(s_mi.status, sizeof(s_mi.status), "%s", msg);
    s_mi.phase = phase;
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "KET QUA [%s]: %s (tai=%d thung-rac=%d cho=%d "
                  "loi=%d)",
             phase == MIRROR_PHASE_DONE ? "DONE" : "ERROR", msg, dl,
             trashed, held, failed);
}

bool mirror_busy(void) {
    portENTER_CRITICAL(&s_mux);
    bool b = s_mi.phase == MIRROR_PHASE_RUNNING;
    portEXIT_CRITICAL(&s_mux);
    return b;
}

mirror_phase_t mirror_phase(void) {
    portENTER_CRITICAL(&s_mux);
    mirror_phase_t p = s_mi.phase;
    portEXIT_CRITICAL(&s_mux);
    return p;
}

const char *mirror_status_text(void) {
    return s_mi.status;
}

mirror_phase_t mirror_poll(mirror_result_t *out) {
    portENTER_CRITICAL(&s_mux);
    mirror_phase_t ph = s_mi.phase;
    if (ph == MIRROR_PHASE_DONE || ph == MIRROR_PHASE_ERROR) {
        if (out) {
            *out = s_mi.result;
        }
        s_mi.phase = MIRROR_PHASE_IDLE;
    }
    portEXIT_CRITICAL(&s_mux);
    return ph;
}

int mirror_held_count(void) {
    return s_n_held;
}

/* ---------------- Thu muc + thung rac ---------------- */

static void ensure_dir(const char *path) {
    if (mkdir(path, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "mkdir %s loi errno=%d", path, errno);
    }
}

static void ensure_scope_dirs(void) {
    ensure_dir(LIB_MOUNT_POINT "/Books");
    ensure_dir(SYNCED_DIR);
    ensure_dir(TRASH_DIR);
}

/* Tao cac thu muc cha cho duong dan tuong doi (toi da 2 cap). */
static void ensure_parent_dirs(const char *rel) {
    char buf[OD_PATH_MAX + 32];
    const char *slash = strchr(rel, '/');
    while (slash) {
        size_t n = (size_t)(slash - rel);
        snprintf(buf, sizeof(buf), "%s/%.*s", SYNCED_DIR, (int)n, rel);
        ensure_dir(buf);
        slash = strchr(slash + 1, '/');
    }
}

/* Thung rac: logic da tach sang trash.c (dung chung voi
 * portal_client cho lenh xoa tu xa) — day chi la wrapper theo
 * duong dan tuong doi trong pham vi Synced. */
static esp_err_t move_to_trash(const char *rel) {
    char src[OD_PATH_MAX + 32];
    snprintf(src, sizeof(src), "%s/%s", SYNCED_DIR, rel);
    return trash_move_abs(src, rel);
}

int mirror_trash_count(void) {
    s_trash_count = trash_count();
    return s_trash_count;
}

/* ---------------- State DB ---------------- */

static bool alloc_state(void) {
    if (s_entries && s_held && s_cursor) {
        return true;
    }
    if (!s_entries) {
        s_entries = (ment_t *)heap_caps_calloc(
            MIRROR_MAX_ENTRIES, sizeof(ment_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_held) {
        s_held = (ment_t *)heap_caps_calloc(
            MIRROR_MAX_ENTRIES, sizeof(ment_t),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if (!s_cursor) {
        /* Chuoi cursor delta OneDrive (1536 B): truoc day la .bss
         * tinh; chuyen PSRAM cung nhom state cua mirror (lan RAM
         * 30/11). heap_caps_calloc nen khoi tao rong nhu static cu. */
        s_cursor = (char *)heap_caps_calloc(
            1, OD_CURSOR_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return s_entries && s_held && s_cursor;
}

static void copy_str(char *dst, size_t dst_sz, const char *src) {
    size_t n = strlen(src);
    if (n >= dst_sz) {
        n = dst_sz - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

static int find_entry(const char *path, const char *id) {
    if (id && id[0]) {
        for (int i = 0; i < s_n_entries; i++) {
            if (strcmp(s_entries[i].id, id) == 0) {
                return i;
            }
        }
    }
    if (path && path[0]) {
        for (int i = 0; i < s_n_entries; i++) {
            if (strcasecmp(s_entries[i].path, path) == 0) {
                return i;
            }
        }
    }
    return -1;
}

static void remove_entry(int idx) {
    if (idx < 0 || idx >= s_n_entries) {
        return;
    }
    memmove(&s_entries[idx], &s_entries[idx + 1],
            (size_t)(s_n_entries - idx - 1) * sizeof(ment_t));
    s_n_entries--;
}

static void upsert_entry(const char *path, const char *id,
                         uint32_t size) {
    int idx = find_entry(path, id);
    if (idx < 0) {
        if (s_n_entries >= MIRROR_MAX_ENTRIES) {
            ESP_LOGW(TAG, "state: tran %d muc — bo qua %s",
                     MIRROR_MAX_ENTRIES, path);
            return;
        }
        idx = s_n_entries++;
    }
    snprintf(s_entries[idx].path, sizeof(s_entries[idx].path), "%s",
             path);
    snprintf(s_entries[idx].id, sizeof(s_entries[idx].id), "%s",
             id ? id : "");
    s_entries[idx].size = size;
}

/* Dinh dang file state (tab-phan cach, path o cuoi vi co the
 * chua khoang trang):
 *   MIRRORSTATE\t1
 *   baseline\t0|1
 *   anchor\t0|1
 *   cursor\t<deltaLink>
 *   entry\t<size>\t<remote_id>\t<relpath>
 *   held\t<remote_id>\t<relpath>
 */
static void state_load(void) {
    s_n_entries = 0;
    s_n_held = 0;
    s_cursor[0] = '\0';
    s_baseline = false;
    s_anchor_seen = false;
    FILE *f = fopen(STATE_PATH, "r");
    if (!f) {
        ESP_LOGI(TAG, "state: chua co file %s — bat dau moi",
                 STATE_PATH);
        s_state_loaded = true;
        return;
    }
    char line[OD_CURSOR_MAX + OD_PATH_MAX + 64];
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n")] = '\0';
        if (strncmp(line, "baseline\t", 9) == 0) {
            s_baseline = line[9] == '1';
        } else if (strncmp(line, "anchor\t", 7) == 0) {
            s_anchor_seen = line[7] == '1';
        } else if (strncmp(line, "cursor\t", 7) == 0) {
            copy_str(s_cursor, OD_CURSOR_MAX, line + 7);
        } else if (strncmp(line, "entry\t", 6) == 0) {
            char *p1 = strchr(line + 6, '\t');
            if (!p1) continue;
            char *p2 = strchr(p1 + 1, '\t');
            if (!p2) continue;
            *p1 = '\0';
            *p2 = '\0';
            if (s_n_entries < MIRROR_MAX_ENTRIES) {
                ment_t *e = &s_entries[s_n_entries++];
                e->size = (uint32_t)strtoul(line + 6, NULL, 10);
                copy_str(e->id, sizeof(e->id), p1 + 1);
                copy_str(e->path, sizeof(e->path), p2 + 1);
            }
        } else if (strncmp(line, "held\t", 5) == 0) {
            char *p1 = strchr(line + 5, '\t');
            if (!p1) continue;
            *p1 = '\0';
            if (s_n_held < MIRROR_MAX_ENTRIES) {
                ment_t *e = &s_held[s_n_held++];
                e->size = 0;
                copy_str(e->id, sizeof(e->id), line + 5);
                copy_str(e->path, sizeof(e->path), p1 + 1);
            }
        }
    }
    fclose(f);
    s_state_loaded = true;
    ESP_LOGI(TAG, "state: %d sach, baseline=%d, anchor=%d, held=%d, "
                  "cursor=%s",
             s_n_entries, (int)s_baseline, (int)s_anchor_seen,
             s_n_held, s_cursor[0] ? "co" : "chua co");
}

static esp_err_t state_save(void) {
    FILE *f = fopen(STATE_TMP_PATH, "w");
    if (!f) {
        return ESP_FAIL;
    }
    fprintf(f, "MIRRORSTATE\t1\n");
    fprintf(f, "baseline\t%d\n", s_baseline ? 1 : 0);
    fprintf(f, "anchor\t%d\n", s_anchor_seen ? 1 : 0);
    if (s_cursor[0]) {
        fprintf(f, "cursor\t%s\n", s_cursor);
    }
    for (int i = 0; i < s_n_entries; i++) {
        fprintf(f, "entry\t%lu\t%s\t%s\n",
                (unsigned long)s_entries[i].size, s_entries[i].id,
                s_entries[i].path);
    }
    for (int i = 0; i < s_n_held; i++) {
        fprintf(f, "held\t%s\t%s\n", s_held[i].id, s_held[i].path);
    }
    fclose(f);
    if (rename(STATE_TMP_PATH, STATE_PATH) != 0) {
        ESP_LOGW(TAG, "state: rename file tam loi errno=%d", errno);
        return ESP_FAIL;
    }
    return ESP_OK;
}

/* ---------------- Phien dong bo (task nen) ---------------- */

typedef enum {
    JOB_SYNC = 0,
    JOB_CONFIRM_HELD,
    JOB_CANCEL_HELD,
    JOB_PURGE_TRASH,
} job_t;

static bool prep_fs(void) {
    if (library_ensure_mounted() != ESP_OK) {
        finish(MIRROR_PHASE_ERROR,
               "Thẻ nhớ chưa sẵn sàng — không đồng bộ được", 0, 0,
               s_n_held, 0);
        return false;
    }
    if (!alloc_state()) {
        finish(MIRROR_PHASE_ERROR, "Không đủ bộ nhớ cho mirror", 0, 0,
               s_n_held, 0);
        return false;
    }
    ensure_scope_dirs();
    if (!s_state_loaded) {
        state_load();
    }
    return true;
}

static void job_sync(void) {
    if (!prep_fs()) {
        return;
    }
    trash_purge_old();
    if (!onedrive_is_linked()) {
        finish(MIRROR_PHASE_ERROR, "Chưa liên kết OneDrive", 0, 0,
               s_n_held, 0);
        return;
    }
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        finish(MIRROR_PHASE_ERROR,
               "Cần WiFi đang kết nối để đồng bộ", 0, 0, s_n_held, 0);
        return;
    }
    set_status("Đang đọc thay đổi từ OneDrive...");

    od_change_t *changes = (od_change_t *)heap_caps_calloc(
        OD_MAX_CHANGES, sizeof(od_change_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!changes) {
        finish(MIRROR_PHASE_ERROR, "Không đủ bộ nhớ (delta)", 0, 0,
               s_n_held, 0);
        return;
    }
    int n_changes = 0;
    bool resync = false, anchor_deleted = false, anchor_seen = false;
    char new_cursor[OD_CURSOR_MAX] = "";
    esp_err_t err = onedrive_delta(s_cursor, changes, OD_MAX_CHANGES,
                                   &n_changes, new_cursor,
                                   sizeof(new_cursor), &resync,
                                   &anchor_deleted, &anchor_seen);
    if (err == ESP_ERR_NOT_FOUND) {
        free(changes);
        finish(MIRROR_PHASE_ERROR,
               "Chưa có thư mục 'Metalio Books' trên OneDrive — hãy "
               "tạo thư mục này rồi đồng bộ lại",
               0, 0, s_n_held, 0);
        return;
    }
    if (err != ESP_OK) {
        free(changes);
        finish(MIRROR_PHASE_ERROR, "Đọc thay đổi từ OneDrive lỗi", 0,
               0, s_n_held, 0);
        return;
    }
    if (resync) {
        /* Cursor hong (410): xoa state, dung baseline moi chi-tai. */
        ESP_LOGW(TAG, "resync: xoa state cu (%d muc), chay lai tu dau",
                 s_n_entries);
        s_n_entries = 0;
        s_n_held = 0;
        s_cursor[0] = '\0';
        s_baseline = false;
        s_anchor_seen = false;
        err = onedrive_delta("", changes, OD_MAX_CHANGES, &n_changes,
                             new_cursor, sizeof(new_cursor), &resync,
                             &anchor_deleted, &anchor_seen);
        if (err != ESP_OK) {
            free(changes);
            finish(MIRROR_PHASE_ERROR,
                   "Resync: đọc lại thay đổi lỗi", 0, 0, 0, 0);
            return;
        }
    }
    if (anchor_seen) {
        s_anchor_seen = true;
    }
    bool anchor_ok = !(s_anchor_seen && anchor_deleted);
    if (!anchor_ok) {
        ESP_LOGW(TAG, "file anchor da bien mat phia OneDrive — phan "
                      "xoa se bi giu cho xac nhan");
    }

    /* Dung mang cho planner (con tro vao du lieu cua engine). */
    mirror_change_t *pch = (mirror_change_t *)heap_caps_calloc(
        OD_MAX_CHANGES, sizeof(mirror_change_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mirror_known_t *pkn = (mirror_known_t *)heap_caps_calloc(
        MIRROR_MAX_ENTRIES, sizeof(mirror_known_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    mirror_action_t *acts = (mirror_action_t *)heap_caps_calloc(
        OD_MAX_CHANGES + MIRROR_MAX_ENTRIES, sizeof(mirror_action_t),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!pch || !pkn || !acts) {
        free(changes);
        free(pch);
        free(pkn);
        free(acts);
        finish(MIRROR_PHASE_ERROR, "Không đủ bộ nhớ (planner)", 0, 0,
               s_n_held, 0);
        return;
    }
    for (int i = 0; i < n_changes; i++) {
        pch[i].path = changes[i].path;
        pch[i].remote_id = changes[i].id;
        pch[i].size = changes[i].size;
        pch[i].deleted = changes[i].deleted;
    }
    for (int i = 0; i < s_n_entries; i++) {
        pkn[i].path = s_entries[i].path;
        pkn[i].remote_id = s_entries[i].id;
        pkn[i].size = s_entries[i].size;
    }
    mirror_plan_opts_t opts = {.has_baseline = s_baseline,
                               .anchor_ok = anchor_ok};
    int n_acts = 0, n_dl = 0, n_del = 0, n_held_plan = 0;
    int rc = mirror_plan(pch, n_changes, pkn, s_n_entries, &opts, acts,
                         OD_MAX_CHANGES + MIRROR_MAX_ENTRIES, &n_acts,
                         &n_dl, &n_del, &n_held_plan);
    if (rc != 0) {
        free(changes);
        free(pch);
        free(pkn);
        free(acts);
        finish(MIRROR_PHASE_ERROR, "Dựng kế hoạch đồng bộ lỗi", 0, 0,
               s_n_held, 0);
        return;
    }
    ESP_LOGI(TAG, "ke hoach: %d tai, %d xoa ngay, %d xoa cho xac nhan "
                  "(delta %d thay doi, state %d sach)",
             n_dl, n_del, n_held_plan, n_changes, s_n_entries);

    int dl_ok = 0, trash_ok = 0, failed = 0;
    /* Thu tu bat bien cua planner: tai truoc, xoa sau. */
    for (int a = 0; a < n_acts; a++) {
        const mirror_action_t *act = &acts[a];
        if (act->kind == MIRROR_ACT_DOWNLOAD_NEW ||
            act->kind == MIRROR_ACT_DOWNLOAD_OVERWRITE) {
            const od_change_t *c = &changes[act->change_idx];
            set_status("Đang tải: %s", c->path);
            ensure_parent_dirs(c->path);
            uint32_t got = 0;
            esp_err_t derr = onedrive_download(c->id, PART_PATH, &got);
            bool ok = derr == ESP_OK &&
                      (c->size == 0 || got == c->size);
            if (!ok) {
                ESP_LOGW(TAG, "tai %s loi (%s, got=%lu size=%lu) — "
                              "xoa .part",
                         c->path, esp_err_to_name(derr),
                         (unsigned long)got, (unsigned long)c->size);
                unlink(PART_PATH);
                failed++;
                continue;
            }
            char dst[OD_PATH_MAX + 32];
            snprintf(dst, sizeof(dst), "%s/%s", SYNCED_DIR, c->path);
            if (rename(PART_PATH, dst) != 0) {
                ESP_LOGW(TAG, "rename %s loi errno=%d", c->path, errno);
                unlink(PART_PATH);
                failed++;
                continue;
            }
            upsert_entry(c->path, c->id, got);
            dl_ok++;
            library_mark_dirty();
            ESP_LOGI(TAG, "tai xong: %s (%lu byte)", c->path,
                     (unsigned long)got);
        } else if (act->kind == MIRROR_ACT_TRASH) {
            /* known_idx chi vao state TRUOC phien — phai doc path
             * tu pkn (ban sao) vi s_entries da thay doi do upsert. */
            const char *path = pkn[act->known_idx].path;
            char saved_path[OD_PATH_MAX];
            char saved_id[OD_ID_MAX];
            snprintf(saved_path, sizeof(saved_path), "%s", path);
            snprintf(saved_id, sizeof(saved_id), "%s",
                     pkn[act->known_idx].remote_id);
            if (move_to_trash(saved_path) == ESP_OK) {
                int idx = find_entry(saved_path, saved_id);
                if (idx >= 0) {
                    remove_entry(idx);
                }
                trash_ok++;
                library_mark_dirty();
            } else {
                failed++;
            }
        } else if (act->kind == MIRROR_ACT_TRASH_HELD) {
            const char *path = pkn[act->known_idx].path;
            bool already = false;
            for (int i = 0; i < s_n_held; i++) {
                if (strcasecmp(s_held[i].path, path) == 0) {
                    already = true;
                    break;
                }
            }
            if (!already && s_n_held < MIRROR_MAX_ENTRIES) {
                ment_t *h = &s_held[s_n_held++];
                snprintf(h->path, sizeof(h->path), "%s", path);
                snprintf(h->id, sizeof(h->id), "%s",
                         pkn[act->known_idx].remote_id);
                h->size = pkn[act->known_idx].size;
            }
            ESP_LOGW(TAG, "xoa bi GIU cho xac nhan: %s", path);
        }
    }
    free(changes);
    free(pch);
    free(pkn);
    free(acts);

    mirror_session_outcome_t outcome = {.delta_complete = true,
                                        .any_action_failed =
                                            failed > 0};
    if (mirror_may_save_state(&outcome)) {
        if (mirror_may_save_cursor(&outcome)) {
            snprintf(s_cursor, OD_CURSOR_MAX, "%s", new_cursor);
            if (mirror_may_set_baseline(&outcome)) {
                s_baseline = true;
            }
        }
        if (state_save() != ESP_OK) {
            ESP_LOGW(TAG, "luu state loi — phien sau se lam lai");
        }
    }
    s_trash_count = trash_count();
    char msg[192];
    if (failed > 0) {
        snprintf(msg, sizeof(msg),
                 "Đồng bộ chưa trọn: tải %d, vào thùng rác %d, lỗi %d "
                 "— lần sau sẽ thử lại phần lỗi",
                 dl_ok, trash_ok, failed);
        finish(MIRROR_PHASE_ERROR, msg, dl_ok, trash_ok, s_n_held,
               failed);
    } else if (n_held_plan > 0) {
        snprintf(msg, sizeof(msg),
                 "Đã tải %d sách. Có %d mục xoá đang CHỜ XÁC NHẬN ở "
                 "khối dưới đây",
                 dl_ok, s_n_held);
        finish(MIRROR_PHASE_DONE, msg, dl_ok, trash_ok, s_n_held, 0);
    } else {
        snprintf(msg, sizeof(msg),
                 "Đã đồng bộ xong: tải %d, vào thùng rác %d", dl_ok,
                 trash_ok);
        finish(MIRROR_PHASE_DONE, msg, dl_ok, trash_ok, s_n_held, 0);
    }
}

static void job_confirm_held(void) {
    if (!prep_fs()) {
        return;
    }
    int done = 0, failed = 0;
    for (int i = 0; i < s_n_held; i++) {
        if (move_to_trash(s_held[i].path) == ESP_OK) {
            int idx = find_entry(s_held[i].path, s_held[i].id);
            if (idx >= 0) {
                remove_entry(idx);
            }
            done++;
            library_mark_dirty();
        } else {
            failed++;
        }
    }
    s_n_held = 0;
    (void)state_save();
    s_trash_count = trash_count();
    char msg[192];
    snprintf(msg, sizeof(msg),
             "Đã xác nhận: %d mục vào thùng rác%s", done,
             failed ? " (có lỗi — xem log)" : "");
    finish(failed ? MIRROR_PHASE_ERROR : MIRROR_PHASE_DONE, msg, 0,
           done, 0, failed);
}

static void job_cancel_held(void) {
    if (!prep_fs()) {
        return;
    }
    int n = s_n_held;
    for (int i = 0; i < s_n_held; i++) {
        /* Huy xoa = file thanh sach local ngoai mirror: go khoi
         * state, file giu nguyen tren the. */
        int idx = find_entry(s_held[i].path, s_held[i].id);
        if (idx >= 0) {
            remove_entry(idx);
        }
        ESP_LOGI(TAG, "huy xoa: %s tu nay la sach local (ngoai "
                      "mirror)",
                 s_held[i].path);
    }
    s_n_held = 0;
    (void)state_save();
    char msg[192];
    snprintf(msg, sizeof(msg),
             "Đã hủy phần xoá: %d sách giữ lại trên máy (ngoài "
             "phạm vi đồng bộ)",
             n);
    finish(MIRROR_PHASE_DONE, msg, 0, 0, 0, 0);
}

static void job_purge_trash(void) {
    if (!prep_fs()) {
        return;
    }
    trash_purge_all();
    s_trash_count = trash_count();
    finish(MIRROR_PHASE_DONE, "Đã dọn sạch thùng rác", 0, 0, s_n_held,
           0);
}

static void mirror_task(void *arg) {
    job_t job = (job_t)(intptr_t)arg;
    switch (job) {
        case JOB_SYNC:
            job_sync();
            break;
        case JOB_CONFIRM_HELD:
            job_confirm_held();
            break;
        case JOB_CANCEL_HELD:
            job_cancel_held();
            break;
        case JOB_PURGE_TRASH:
            job_purge_trash();
            break;
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t start_job(job_t job, const char *busy_msg) {
    portENTER_CRITICAL(&s_mux);
    if (s_mi.phase == MIRROR_PHASE_RUNNING) {
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_INVALID_STATE;
    }
    s_mi.phase = MIRROR_PHASE_RUNNING;
    portEXIT_CRITICAL(&s_mux);
    set_status("%s", busy_msg);
    BaseType_t ok = xTaskCreate(mirror_task, "mirror", 12288,
                                (void *)(intptr_t)job, 5, &s_task);
    if (ok != pdPASS) {
        portENTER_CRITICAL(&s_mux);
        s_mi.phase = MIRROR_PHASE_IDLE;
        portEXIT_CRITICAL(&s_mux);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t mirror_start_sync(void) {
    return start_job(JOB_SYNC, "Đang đồng bộ với OneDrive...");
}

esp_err_t mirror_confirm_held(void) {
    if (s_n_held == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return start_job(JOB_CONFIRM_HELD, "Đang chuyển vào thùng rác...");
}

esp_err_t mirror_cancel_held(void) {
    if (s_n_held == 0) {
        return ESP_ERR_INVALID_STATE;
    }
    return start_job(JOB_CANCEL_HELD, "Đang hủy phần xoá...");
}

esp_err_t mirror_purge_trash_now(void) {
    return start_job(JOB_PURGE_TRASH, "Đang dọn thùng rác...");
}

void mirror_on_wifi_connected(void) {
    if (!onedrive_is_linked() || mirror_busy()) {
        return;
    }
    ESP_LOGI(TAG, "WiFi vua noi — tu dong dong bo OneDrive");
    esp_err_t err = mirror_start_sync();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "tu dong dong bo: khong bat dau duoc (%s)",
                 esp_err_to_name(err));
    }
}

void mirror_init(void) {
    onedrive_init();
    if (alloc_state() && library_is_mounted()) {
        ensure_scope_dirs();
        state_load();
        s_trash_count = trash_count();
    }
    ESP_LOGI(TAG, "khoi tao mirror: %s",
             onedrive_is_linked() ? "OneDrive da lien ket"
                                  : "OneDrive chua lien ket");
}

/* ---------------- Trang PAGE_CLOUD ---------------- */

#define C_MARGIN UI_MARGIN
#define C_BTN_H 88
#define C_BTN_Y0 620
#define C_BTN_STEP 102
#define C_BACK_Y 1096

static bool s_unlink_armed;

static ui_rect_t btn_rect(int slot) {
    ui_rect_t r = {C_MARGIN, C_BTN_Y0 + slot * C_BTN_STEP,
                   FB_W - 2 * C_MARGIN, C_BTN_H};
    return r;
}

static int c_draw_line(fb_t *fb, int x, int w, int y, const char *text,
                       bool bold) {
    char out[224];
    text_truncate(bold ? &vi_bold_17 : &vi_regular_14, text, out,
                  sizeof(out), w);
    text_draw_top(fb, bold ? &vi_bold_17 : &vi_regular_14, x, y,
                  out, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    return y + (bold ? 48 : 36);
}

/* Danh sach nut dang hien thi (render + tap dung chung 1 nguon). */
typedef enum {
    CB_NONE = 0,
    CB_LINK,
    CB_CANCEL_LINK,
    CB_SYNC,
    CB_CONFIRM_HELD,
    CB_CANCEL_HELD,
    CB_PURGE_TRASH,
    CB_UNLINK,
} cbtn_t;

static cbtn_t s_btns[4];
static int s_n_btns;
static bool s_btn_dim[4];

static const char *btn_label(cbtn_t b) {
    static char buf[96];
    switch (b) {
        case CB_LINK:
            return "Liên kết OneDrive";
        case CB_CANCEL_LINK:
            return "Hủy chờ liên kết";
        case CB_SYNC:
            return mirror_busy() ? "Đang đồng bộ..." : "Đồng bộ ngay";
        case CB_CONFIRM_HELD:
            snprintf(buf, sizeof(buf),
                     "Đồng ý xoá %d mục (vào thùng rác)",
                     mirror_held_count());
            return buf;
        case CB_CANCEL_HELD:
            return "Hủy bỏ phần xoá";
        case CB_PURGE_TRASH:
            return "Dọn thùng rác ngay";
        case CB_UNLINK:
            return s_unlink_armed ? "Chạm lần nữa để HỦY liên kết"
                                  : "Hủy liên kết OneDrive";
        default:
            return "";
    }
}

static void compute_btns(void) {
    s_n_btns = 0;
    for (int i = 0; i < 4; i++) {
        s_btns[i] = CB_NONE;
        s_btn_dim[i] = false;
    }
    od_auth_state_t ast = onedrive_auth_state();
    if (!onedrive_is_linked() && ast != OD_AUTH_WAITING &&
        ast != OD_AUTH_STARTING) {
        if (onedrive_configured()) {
            s_btns[s_n_btns] = CB_LINK;
            s_btn_dim[s_n_btns] = mirror_busy() ||
                                  wifi_manager_get_state() !=
                                      WIFI_MGR_STATE_CONNECTED;
            s_n_btns++;
        }
        return;
    }
    if (ast == OD_AUTH_WAITING || ast == OD_AUTH_STARTING) {
        s_btns[s_n_btns++] = CB_CANCEL_LINK;
        return;
    }
    /* Da lien ket. */
    s_btns[s_n_btns] = CB_SYNC;
    s_btn_dim[s_n_btns] =
        mirror_busy() ||
        wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED;
    s_n_btns++;
    if (s_n_held > 0) {
        s_btns[s_n_btns] = CB_CONFIRM_HELD;
        s_btn_dim[s_n_btns] = mirror_busy();
        s_n_btns++;
        s_btns[s_n_btns] = CB_CANCEL_HELD;
        s_btn_dim[s_n_btns] = mirror_busy();
        s_n_btns++;
    } else {
        s_btns[s_n_btns] = CB_PURGE_TRASH;
        s_btn_dim[s_n_btns] = mirror_busy();
        s_n_btns++;
    }
    if (s_n_btns < 4) {
        s_btns[s_n_btns] = CB_UNLINK;
        s_btn_dim[s_n_btns] = mirror_busy();
        s_n_btns++;
    }
}

void mirror_enter(void) {
    s_unlink_armed = false;
    (void)mirror_trash_count();
    if (alloc_state() && library_is_mounted() && !s_state_loaded) {
        state_load();
    }
}

void mirror_render(fb_t *fb) {
    ui_draw_header(fb, "Đồng bộ Cloud",
                   onedrive_is_linked() ? "Đã liên kết" : "OneDrive");
    ui_draw_section(fb, C_MARGIN, 128, UI_CONTENT_W, "TÀI KHOẢN & TRẠNG THÁI",
                    NULL);
    ui_rect_t card = {C_MARGIN, 162, UI_CONTENT_W, 430};
    ui_draw_card_box(fb, card, false, false);
    const int cx = card.x + 20;
    const int cw = card.w - 40;
    int y = card.y + 18;
    char line[224];
    y = c_draw_line(fb, cx, cw, y,
                    "OneDrive — thư mục 'Metalio Books' -> Books/Synced", 0);
    y += 6;

    od_auth_state_t ast = onedrive_auth_state();
    if (ast == OD_AUTH_WAITING) {
        y = c_draw_line(fb, cx, cw, y,
                        "Đang chờ bạn đăng nhập Microsoft:", 1);
        snprintf(line, sizeof(line), "Mở trang: %s",
                 onedrive_auth_verify_url());
        y = c_draw_line(fb, cx, cw, y, line, 1);
        y = c_draw_line(fb, cx, cw, y, "và nhập mã:", 0);
        char code[32];
        snprintf(code, sizeof(code), "%s", onedrive_auth_user_code());
        text_draw_centered(fb, &vi_bold_21, FB_W / 2, y, code,
                           FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        y += 58;
        int left = onedrive_auth_seconds_left();
        snprintf(line, sizeof(line),
                 "Mã hết hạn sau ~%d phút. %s", (left + 59) / 60,
                 onedrive_auth_message());
        y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                              vi_regular_14.advance_y, 2, line, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
    } else if (ast == OD_AUTH_STARTING) {
        y = c_draw_line(fb, cx, cw, y, "Đang xin mã đăng nhập...", 1);
    } else if (onedrive_is_linked()) {
        snprintf(line, sizeof(line), "Đã liên kết: %s",
                 onedrive_account());
        y = c_draw_line(fb, cx, cw, y, line, 1);
    } else if (onedrive_configured()) {
        y = c_draw_line(fb, cx, cw, y, "Chưa liên kết OneDrive.", 1);
        y = text_draw_wrapped(
            fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 3,
            "Chạm 'Liên kết OneDrive' rồi nhập mã hiện trên máy vào trang "
            "Microsoft.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
    } else {
        y = c_draw_line(fb, cx, cw, y, "Chưa cấu hình OneDrive.", 1);
        y = text_draw_wrapped(
            fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 3,
            "Cần client_id: tạo file onedrive.txt ở gốc thẻ, dòng 1 là "
            "client_id của ứng dụng Azure.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
    }
    y += 6;
    y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                          vi_regular_14.advance_y, 2, mirror_status_text(),
                          FB_GRAY_BLACK, FB_GRAY_WHITE);
    if (s_n_held > 0) {
        snprintf(line, sizeof(line),
                 "CẢNH BÁO: %d mục xoá đang chờ xác nhận.", s_n_held);
        y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                              vi_bold_17.advance_y, 2, line, FB_GRAY_BLACK,
                              FB_GRAY_WHITE);
    }
    snprintf(line, sizeof(line),
             "Thùng rác: %d mục (giữ 30 ngày)", s_trash_count);
    y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                          vi_regular_14.advance_y, 1, line, FB_GRAY_BLACK,
                          FB_GRAY_WHITE);
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        (void)c_draw_line(fb, cx, cw, y, "WiFi chưa kết nối.", 0);
    }

    compute_btns();
    for (int i = 0; i < s_n_btns; i++) {
        bool dark = (s_btns[i] == CB_LINK || s_btns[i] == CB_SYNC ||
                     s_btns[i] == CB_CONFIRM_HELD);
        ui_draw_pill(fb, btn_rect(i), btn_label(s_btns[i]), dark,
                     s_btn_dim[i]);
    }
    ui_rect_t back = {C_MARGIN, C_BACK_Y, UI_CONTENT_W, 88};
    ui_draw_pill(fb, back, "Quay lại", false, false);
}

cloud_action_t mirror_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return CLOUD_ACT_BACK;
    }
    ui_rect_t back = {C_MARGIN, C_BACK_Y, UI_CONTENT_W, 88};
    if (ui_rect_contains(back, x, y)) {
        return CLOUD_ACT_BACK;
    }
    compute_btns();
    for (int i = 0; i < s_n_btns; i++) {
        if (s_btn_dim[i] || !ui_rect_contains(btn_rect(i), x, y)) {
            continue;
        }
        switch (s_btns[i]) {
            case CB_LINK:
                s_unlink_armed = false;
                if (onedrive_start_link() == ESP_OK) {
                    set_status("Đang xin mã đăng nhập Microsoft...");
                    return CLOUD_ACT_CHANGED;
                }
                set_status("Không bắt đầu được liên kết (cần WiFi "
                           "đang kết nối)");
                return CLOUD_ACT_CHANGED;
            case CB_CANCEL_LINK:
                onedrive_cancel_link();
                set_status("Đã hủy chờ liên kết");
                return CLOUD_ACT_CHANGED;
            case CB_SYNC:
                s_unlink_armed = false;
                if (mirror_start_sync() != ESP_OK) {
                    set_status("Đang bận — chờ phiên hiện tại xong");
                }
                return CLOUD_ACT_CHANGED;
            case CB_CONFIRM_HELD:
                (void)mirror_confirm_held();
                return CLOUD_ACT_CHANGED;
            case CB_CANCEL_HELD:
                (void)mirror_cancel_held();
                return CLOUD_ACT_CHANGED;
            case CB_PURGE_TRASH:
                (void)mirror_purge_trash_now();
                return CLOUD_ACT_CHANGED;
            case CB_UNLINK:
                if (!s_unlink_armed) {
                    s_unlink_armed = true;
                    return CLOUD_ACT_CHANGED;
                }
                s_unlink_armed = false;
                onedrive_unlink();
                set_status("Đã hủy liên kết OneDrive (đã xoá token)");
                return CLOUD_ACT_CHANGED;
            default:
                break;
        }
    }
    return CLOUD_ACT_NONE;
}
