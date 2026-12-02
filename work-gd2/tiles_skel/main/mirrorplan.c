// mirrorplan.c — xem mirrorplan.h. Thuần C (chỉ stdlib), host
// test: test/host_test_mirrorplan.c.
#include "mirrorplan.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Path hợp lệ trong phạm vi mirror: tương đối, không rỗng, không
 * chứa '\', không có thành phần ".." (chặn thoát phạm vi — dữ
 * liệu remote là dữ liệu lạ, không tin cậy). */
static bool path_valid(const char *p) {
    if (!p || !p[0] || p[0] == '/') {
        return false;
    }
    const char *s = p;
    while (1) {
        const char *slash = strchr(s, '/');
        size_t len = slash ? (size_t)(slash - s) : strlen(s);
        if (len == 0) {
            return false; /* "//" hoặc "/" ở cuối */
        }
        if (len == 2 && s[0] == '.' && s[1] == '.') {
            return false;
        }
        for (size_t i = 0; i < len; i++) {
            if (s[i] == '\\') {
                return false;
            }
        }
        if (!slash) {
            return true;
        }
        s = slash + 1;
    }
}

static bool id_eq(const char *a, const char *b) {
    if (!a || !b || !a[0] || !b[0]) {
        return false;
    }
    return strcmp(a, b) == 0;
}

static int find_by_path(const mirror_known_t *known, int n,
                        const char *path) {
    for (int i = 0; i < n; i++) {
        if (known[i].path && strcasecmp(known[i].path, path) == 0) {
            return i;
        }
    }
    return -1;
}

static int find_by_id(const mirror_known_t *known, int n,
                      const char *remote_id) {
    if (!remote_id || !remote_id[0]) {
        return -1;
    }
    for (int i = 0; i < n; i++) {
        if (id_eq(known[i].remote_id, remote_id)) {
            return i;
        }
    }
    return -1;
}

int mirror_plan(const mirror_change_t *changes, int n_changes,
                const mirror_known_t *known, int n_known,
                const mirror_plan_opts_t *opts, mirror_action_t *out,
                int out_cap, int *out_count, int *out_downloads,
                int *out_deletes, int *out_held) {
    if (n_changes < 0 || n_known < 0 || !opts || !out_count ||
        (n_changes > 0 && !changes) || (n_known > 0 && !known) ||
        out_cap < 0 || (out_cap > 0 && !out)) {
        return -1;
    }
    *out_count = 0;
    if (out_downloads) *out_downloads = 0;
    if (out_deletes) *out_deletes = 0;
    if (out_held) *out_held = 0;
    if (n_changes == 0) {
        return 0;
    }

    /* Bảng đánh dấu theo known (calloc khi cần): */
    char *dl_cover = NULL;   /* known là đích của 1 hành động tải */
    char *rename_src = NULL; /* known là phía cũ của 1 rename */
    char *del_cand = NULL;   /* known là ứng viên xoá */
    char *dl_done = NULL;    /* change đã sinh hành động tải */
    if (n_known > 0) {
        dl_cover = (char *)calloc((size_t)n_known, 1);
        rename_src = (char *)calloc((size_t)n_known, 1);
        del_cand = (char *)calloc((size_t)n_known, 1);
        if (!dl_cover || !rename_src || !del_cand) {
            free(dl_cover);
            free(rename_src);
            free(del_cand);
            return -1;
        }
    }
    dl_done = (char *)calloc((size_t)n_changes, 1);
    if (!dl_done) {
        free(dl_cover);
        free(rename_src);
        free(del_cand);
        return -1;
    }

    int total = 0, n_dl = 0;
    /* --- Lượt 1: các change KHÔNG xoá -> hành động tải ---------- */
    for (int i = 0; i < n_changes; i++) {
        const mirror_change_t *c = &changes[i];
        if (c->deleted || !path_valid(c->path)) {
            continue;
        }
        /* Change trùng path với một change đã sinh tải trước đó
         * trong cùng batch: bản đầu thắng. */
        bool dup = false;
        for (int j = 0; j < i; j++) {
            if (dl_done[j] && changes[j].path &&
                strcasecmp(changes[j].path, c->path) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) {
            continue;
        }
        int k = find_by_path(known, n_known, c->path);
        mirror_action_t act;
        if (k >= 0) {
            if (dl_cover[k]) {
                continue; /* đã có hành động tải cho bản ghi này */
            }
            bool same_id = id_eq(c->remote_id, known[k].remote_id);
            bool any_id = (c->remote_id && c->remote_id[0]) ||
                          (known[k].remote_id && known[k].remote_id[0]);
            if ((!any_id || same_id) && c->size == known[k].size) {
                dl_cover[k] = 1; /* đã khớp — bao phủ, không tải */
                continue;
            }
            act.kind = MIRROR_ACT_DOWNLOAD_OVERWRITE;
            act.change_idx = i;
            act.known_idx = k;
            dl_cover[k] = 1;
        } else {
            int k2 = find_by_id(known, n_known, c->remote_id);
            if (k2 >= 0 && !dl_cover[k2]) {
                /* Rename: id cũ xuất hiện ở path mới. */
                rename_src[k2] = 1;
                dl_cover[k2] = 1;
                del_cand[k2] = 1;
            }
            act.kind = MIRROR_ACT_DOWNLOAD_NEW;
            act.change_idx = i;
            act.known_idx = -1;
        }
        dl_done[i] = 1;
        if (out && total < out_cap) {
            out[total] = act;
        }
        total++;
        n_dl++;
    }

    /* --- Lượt 2: tombstone -> ứng viên xoá ---------------------- */
    for (int i = 0; i < n_changes; i++) {
        const mirror_change_t *c = &changes[i];
        if (!c->deleted) {
            continue;
        }
        int k = find_by_id(known, n_known, c->remote_id);
        if (k < 0 && path_valid(c->path)) {
            k = find_by_path(known, n_known, c->path);
        }
        if (k < 0 || del_cand[k]) {
            continue; /* máy chưa từng có, hoặc đã là ứng viên */
        }
        if (dl_cover[k] && !rename_src[k]) {
            continue; /* vừa được tải đè trong cùng batch: bản mới
                       * thắng, bỏ qua tombstone trùng */
        }
        del_cand[k] = 1;
    }

    /* --- Cổng an toàn cho phần xoá ------------------------------- */
    int n_cand = 0;
    for (int k = 0; k < n_known; k++) {
        if (del_cand[k]) {
            n_cand++;
        }
    }
    int n_trash = 0, n_held = 0;
    if (n_cand > 0 && opts->has_baseline) {
        bool held = !opts->anchor_ok ||
                    n_cand > MIRROR_BULK_DELETE_MAX ||
                    n_cand * MIRROR_BULK_DELETE_PCT_DEN > n_known;
        for (int k = 0; k < n_known; k++) {
            if (!del_cand[k]) {
                continue;
            }
            mirror_action_t act;
            act.kind = held ? MIRROR_ACT_TRASH_HELD
                            : MIRROR_ACT_TRASH;
            act.change_idx = -1;
            act.known_idx = k;
            if (out && total < out_cap) {
                out[total] = act;
            }
            total++;
            if (held) {
                n_held++;
            } else {
                n_trash++;
            }
        }
    }
    /* Chưa baseline: ứng viên xoá bị loại hẳn (không giữ, không
     * thực thi) — lần đồng bộ trọn vẹn đầu tiên sẽ dựng baseline
     * mới từ state sau khi tải. */

    free(dl_cover);
    free(rename_src);
    free(del_cand);
    free(dl_done);
    *out_count = total;
    if (out_downloads) *out_downloads = n_dl;
    if (out_deletes) *out_deletes = n_trash;
    if (out_held) *out_held = n_held;
    return 0;
}

bool mirror_may_save_state(const mirror_session_outcome_t *o) {
    return o && o->delta_complete;
}

bool mirror_may_save_cursor(const mirror_session_outcome_t *o) {
    return o && o->delta_complete && !o->any_action_failed;
}

bool mirror_may_set_baseline(const mirror_session_outcome_t *o) {
    return mirror_may_save_cursor(o);
}

const char *mirror_act_str(mirror_act_kind_t kind) {
    switch (kind) {
        case MIRROR_ACT_DOWNLOAD_NEW:
            return "download-new";
        case MIRROR_ACT_DOWNLOAD_OVERWRITE:
            return "download-overwrite";
        case MIRROR_ACT_TRASH:
            return "trash";
        case MIRROR_ACT_TRASH_HELD:
            return "trash-held";
    }
    return "?";
}
