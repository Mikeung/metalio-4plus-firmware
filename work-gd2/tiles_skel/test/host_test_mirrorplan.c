// host_test_mirrorplan.c — Kiểm chứng planner mirror (main/
// mirrorplan.c, thuần C) trên host: cổng an toàn xoá (baseline,
// cầu dao hàng loạt, anchor), thứ tự tải-trước-xoá-sau, rename,
// path ngoài phạm vi, và quy tắc ghi cursor/state sau phiên.
//
// Build: xem run_host_test_mirrorplan.sh (gcc host, -Werror).
#include <stdio.h>
#include <string.h>

#include "mirrorplan.h"

static int s_fail = 0;
static int s_total = 0;

static void check(const char *what, int cond) {
    s_total++;
    if (!cond) {
        s_fail++;
        printf("FAIL: %s\n", what);
    }
}

#define MAXA 64

typedef struct {
    mirror_action_t acts[MAXA];
    int count, dl, del, held, rc;
} plan_out_t;

static plan_out_t run(const mirror_change_t *ch, int nch,
                      const mirror_known_t *kn, int nkn, bool baseline,
                      bool anchor_ok) {
    plan_out_t o;
    mirror_plan_opts_t opts = {.has_baseline = baseline,
                               .anchor_ok = anchor_ok};
    o.rc = mirror_plan(ch, nch, kn, nkn, &opts, o.acts, MAXA, &o.count,
                       &o.dl, &o.del, &o.held);
    return o;
}

static int count_kind(const plan_out_t *o, mirror_act_kind_t k) {
    int n = 0;
    for (int i = 0; i < o->count && i < MAXA; i++) {
        if (o->acts[i].kind == k) n++;
    }
    return n;
}

/* Mọi hành động tải phải đứng trước mọi hành động xoá. */
static int order_ok(const plan_out_t *o) {
    int seen_delete = 0;
    for (int i = 0; i < o->count && i < MAXA; i++) {
        int is_dl = o->acts[i].kind == MIRROR_ACT_DOWNLOAD_NEW ||
                    o->acts[i].kind == MIRROR_ACT_DOWNLOAD_OVERWRITE;
        if (!is_dl) seen_delete = 1;
        if (is_dl && seen_delete) return 0;
    }
    return 1;
}

int main(void) {
    /* 1. File mới + file đổi, chưa có gì lạ: 1 NEW + 1 OVERWRITE. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100}};
        const mirror_change_t ch[] = {
            {"a.epub", "id-a", 150, false}, /* đổi size -> đè */
            {"b.epub", "id-b", 200, false}, /* mới */
        };
        plan_out_t o = run(ch, 2, kn, 1, true, true);
        check("basic: rc", o.rc == 0);
        check("basic: 2 tai", o.count == 2 && o.dl == 2);
        check("basic: overwrite truoc/new sau theo thu tu change",
              o.acts[0].kind == MIRROR_ACT_DOWNLOAD_OVERWRITE &&
                  o.acts[1].kind == MIRROR_ACT_DOWNLOAD_NEW);
        check("basic: khong xoa", o.del == 0 && o.held == 0);
    }

    /* 2. Đã khớp (id + size bằng) -> không hành động. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100}};
        const mirror_change_t ch[] = {{"a.epub", "id-a", 100, false}};
        plan_out_t o = run(ch, 1, kn, 1, true, true);
        check("same: 0 hanh dong", o.rc == 0 && o.count == 0);
    }

    /* 3. CHƯA BASELINE: tombstone bị loại hẳn, chỉ tải. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100},
                                     {"b.epub", "id-b", 100}};
        const mirror_change_t ch[] = {
            {"a.epub", "id-a", 0, true},
            {"c.epub", "id-c", 50, false},
        };
        plan_out_t o = run(ch, 2, kn, 2, false, true);
        check("nobase: chi 1 tai", o.count == 1 && o.dl == 1);
        check("nobase: khong xoa, khong giu", o.del == 0 && o.held == 0);
    }

    /* 4. Xoá ít (dưới cả hai ngưỡng: 1/6 = 17%) -> TRASH, sau tải. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100},
                                     {"b.epub", "id-b", 100},
                                     {"c.epub", "id-c", 100},
                                     {"e.epub", "id-e", 100},
                                     {"f.epub", "id-f", 100},
                                     {"g.epub", "id-g", 100}};
        const mirror_change_t ch[] = {
            {"b.epub", "id-b", 0, true},
            {"z.epub", "id-z", 10, false},
        };
        plan_out_t o = run(ch, 2, kn, 6, true, true);
        check("fewdel: tong 2", o.count == 2);
        check("fewdel: 1 trash", o.del == 1 && o.held == 0);
        check("fewdel: thu tu tai truoc xoa sau", order_ok(&o));
        check("fewdel: trash dung known b",
              o.acts[1].kind == MIRROR_ACT_TRASH &&
                  o.acts[1].known_idx == 1);
    }

    /* 5. Xoá vượt SỐ LƯỢNG (>10) -> toàn bộ HELD. */
    {
        mirror_known_t kn[30];
        mirror_change_t ch[11];
        for (int i = 0; i < 30; i++) {
            static char paths[30][16];
            static char ids[30][16];
            snprintf(paths[i], 16, "s%02d.epub", i);
            snprintf(ids[i], 16, "id-%02d", i);
            kn[i].path = paths[i];
            kn[i].remote_id = ids[i];
            kn[i].size = 100;
        }
        for (int i = 0; i < 11; i++) {
            ch[i].path = kn[i].path;
            ch[i].remote_id = kn[i].remote_id;
            ch[i].size = 0;
            ch[i].deleted = true;
        }
        plan_out_t o = run(ch, 11, kn, 30, true, true);
        check("bulk-count: 11 held", o.held == 11 && o.del == 0);
        check("bulk-count: tat ca TRASH_HELD",
              count_kind(&o, MIRROR_ACT_TRASH_HELD) == 11);
    }

    /* 6. Xoá vượt TỈ LỆ (>20% dù <= 10 cuốn): 3/10 = 30% -> HELD. */
    {
        mirror_known_t kn[10];
        mirror_change_t ch[3];
        for (int i = 0; i < 10; i++) {
            static char paths[10][16];
            static char ids[10][16];
            snprintf(paths[i], 16, "t%d.epub", i);
            snprintf(ids[i], 16, "id-t%d", i);
            kn[i].path = paths[i];
            kn[i].remote_id = ids[i];
            kn[i].size = 100;
        }
        for (int i = 0; i < 3; i++) {
            ch[i].path = kn[i].path;
            ch[i].remote_id = kn[i].remote_id;
            ch[i].size = 0;
            ch[i].deleted = true;
        }
        plan_out_t o = run(ch, 3, kn, 10, true, true);
        check("bulk-pct: 3 held", o.held == 3 && o.del == 0);
    }

    /* 7. Đúng ngưỡng an toàn: 2/10 = 20% (không > 20%) -> TRASH. */
    {
        mirror_known_t kn[10];
        mirror_change_t ch[2];
        for (int i = 0; i < 10; i++) {
            static char paths[10][16];
            static char ids[10][16];
            snprintf(paths[i], 16, "u%d.epub", i);
            snprintf(ids[i], 16, "id-u%d", i);
            kn[i].path = paths[i];
            kn[i].remote_id = ids[i];
            kn[i].size = 100;
        }
        for (int i = 0; i < 2; i++) {
            ch[i].path = kn[i].path;
            ch[i].remote_id = kn[i].remote_id;
            ch[i].size = 0;
            ch[i].deleted = true;
        }
        plan_out_t o = run(ch, 2, kn, 10, true, true);
        check("edge-pct: 2 trash ngay", o.del == 2 && o.held == 0);
    }

    /* 8. Anchor mất -> xoá ít vẫn bị GIỮ. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100},
                                     {"b.epub", "id-b", 100},
                                     {"c.epub", "id-c", 100},
                                     {"d.epub", "id-d", 100},
                                     {"e.epub", "id-e", 100}};
        const mirror_change_t ch[] = {{"a.epub", "id-a", 0, true}};
        plan_out_t o = run(ch, 1, kn, 5, true, false);
        check("anchor: 1 held", o.held == 1 && o.del == 0);
    }

    /* 9. Path ngoài phạm vi / nguy hiểm -> bỏ qua hoàn toàn. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100},
                                     {"b.epub", "id-b", 100},
                                     {"c.epub", "id-c", 100},
                                     {"e.epub", "id-e", 100},
                                     {"f.epub", "id-f", 100},
                                     {"g.epub", "id-g", 100}};
        const mirror_change_t ch[] = {
            {"../evil.epub", "id-x", 10, false},
            {"/abs.epub", "id-y", 10, false},
            {"sub/../../evil2.epub", "id-z", 10, false},
            {"a.epub", "id-a", 0, true}, /* xoá hợp lệ duy nhất */
        };
        plan_out_t o = run(ch, 4, kn, 6, true, true);
        check("scope: chi 1 hanh dong", o.count == 1);
        check("scope: la trash cua a", o.del == 1 &&
              o.acts[0].kind == MIRROR_ACT_TRASH &&
              o.acts[0].known_idx == 0);
    }

    /* 10. Tombstone lạ (máy chưa từng có) -> bỏ qua. */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100}};
        const mirror_change_t ch[] = {{"zzz.epub", "id-zzz", 0, true}};
        plan_out_t o = run(ch, 1, kn, 1, true, true);
        check("unknown-tombstone: 0 hanh dong", o.count == 0);
    }

    /* 11. Tombstone khớp theo ID dù path rỗng (delta xoá thường
     * thiếu parentReference). */
    {
        const mirror_known_t kn[] = {{"a.epub", "id-a", 100},
                                     {"b.epub", "id-b", 100},
                                     {"c.epub", "id-c", 100},
                                     {"e.epub", "id-e", 100},
                                     {"f.epub", "id-f", 100},
                                     {"g.epub", "id-g", 100}};
        const mirror_change_t ch[] = {{"", "id-b", 0, true}};
        plan_out_t o = run(ch, 1, kn, 6, true, true);
        check("tombstone-by-id: 1 trash known 1",
              o.del == 1 && o.acts[0].known_idx == 1);
    }

    /* 12. Rename theo id: tải bản mới + xoá bản cũ. */
    {
        const mirror_known_t kn[] = {{"old.epub", "id-a", 100},
                                     {"keep.epub", "id-k", 100},
                                     {"k2.epub", "id-k2", 100},
                                     {"k3.epub", "id-k3", 100},
                                     {"k4.epub", "id-k4", 100},
                                     {"k5.epub", "id-k5", 100}};
        const mirror_change_t ch[] = {{"new.epub", "id-a", 100, false}};
        plan_out_t o = run(ch, 1, kn, 6, true, true);
        check("rename: 2 hanh dong", o.count == 2);
        check("rename: tai new truoc",
              o.acts[0].kind == MIRROR_ACT_DOWNLOAD_NEW);
        check("rename: trash old sau",
              o.acts[1].kind == MIRROR_ACT_TRASH &&
                  o.acts[1].known_idx == 0);
    }

    /* 13. Ghi cursor/state: quy tắc phiên. */
    {
        mirror_session_outcome_t ok = {true, false};
        mirror_session_outcome_t fail = {true, true};
        mirror_session_outcome_t incomplete = {false, false};
        check("cursor: phien tron ven -> ghi",
              mirror_may_save_cursor(&ok) &&
                  mirror_may_set_baseline(&ok));
        check("cursor: co loi hanh dong -> KHONG ghi cursor",
              !mirror_may_save_cursor(&fail) &&
                  !mirror_may_set_baseline(&fail));
        check("state: co loi hanh dong nhung delta tron -> ghi state",
              mirror_may_save_state(&fail));
        check("cursor: delta chua tron -> khong ghi gi",
              !mirror_may_save_cursor(&incomplete) &&
                  !mirror_may_save_state(&incomplete));
    }

    /* 14. Tràn out_cap: *out_count vẫn báo tổng thật. */
    {
        const mirror_change_t ch[] = {
            {"a.epub", "id-a", 1, false},
            {"b.epub", "id-b", 1, false},
            {"c.epub", "id-c", 1, false},
        };
        mirror_action_t small[2];
        int count = -1, dl = -1;
        mirror_plan_opts_t opts = {true, true};
        int rc = mirror_plan(ch, 3, NULL, 0, &opts, small, 2, &count,
                             &dl, NULL, NULL);
        check("cap: rc + tong 3", rc == 0 && count == 3 && dl == 3);
    }

    /* 15. Tham số sai -> -1. */
    {
        int count;
        check("args: NULL opts -> -1",
              mirror_plan(NULL, 0, NULL, 0, NULL, NULL, 0, &count,
                          NULL, NULL, NULL) == -1);
    }

    printf("mirrorplan host test: %d/%d dat\n", s_total - s_fail,
           s_total);
    return s_fail ? 1 : 0;
}
