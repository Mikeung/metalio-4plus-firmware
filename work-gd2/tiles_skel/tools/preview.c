// preview.c — Bản xem trước trên host của khung tiles (GĐ2).
//
// Dùng CHUNG mã fb/text/ui/fonts với firmware (chỉ khác backend: ở đây cấp
// phát bằng malloc và xuất PGM thay vì PSRAM + log checksum). Việc làm:
//   1. Vẽ trang chính -> <outdir>/home.pgm
//   2. Chạy kịch bản chạm như app trên máy (vào trang Đèn, + sáng 2 lần,
//      kéo thang vàng tới 75%) -> <outdir>/light.pgm
//   3. Tự kiểm hit-map: tâm từng tile/vùng phải trúng đúng id; điểm ở khe
//      giữa các tile và ngoài vùng phải ra NONE. In PASS/FAIL từng mục,
//      exit code != 0 nếu có FAIL.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fb.h"
#include "ui.h"

static int failures = 0;

static void check(int cond, const char *name) {
    printf("[%s] %s\n", cond ? "PASS" : "FAIL", name);
    if (!cond) {
        failures++;
    }
}

static int write_pgm(const fb_t *fb, const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        return -1;
    }
    fprintf(f, "P5\n%d %d\n255\n", fb->w, fb->h);
    for (int y = 0; y < fb->h; y++) {
        for (int x = 0; x < fb->w; x++) {
            uint8_t v = (uint8_t)(fb_get_pixel(fb, x, y) * 17);  // 0..15 -> 0..255
            fputc(v, f);
        }
    }
    fclose(f);
    printf("da ghi %s\n", path);
    return 0;
}

static void tap_center(ui_state_t *st, ui_rect_t r) {
    ui_handle_tap(st, r.x + r.w / 2, r.y + r.h / 2);
}

int main(int argc, char **argv) {
    const char *outdir = argc > 1 ? argv[1] : "out";
    char path[512];

    uint8_t *buf = malloc((size_t)FB_W * FB_H / 2);
    if (!buf) {
        return 2;
    }
    fb_t fb;
    fb_init(&fb, buf);

    ui_state_t st;
    ui_state_init(&st);

    // 1) Trang chính.
    ui_render_home(&fb, &st);
    snprintf(path, sizeof(path), "%s/home.pgm", outdir);
    if (write_pgm(&fb, path) != 0) {
        return 2;
    }

    // 2) Kịch bản chạm -> trang đèn (giống hệt tiles_skel_main.c).
    tap_center(&st, ui_tile_rect(TILE_LIGHT));
    tap_center(&st, ui_light_region(LIGHT_HIT_BRIGHT_PLUS));
    tap_center(&st, ui_light_region(LIGHT_HIT_BRIGHT_PLUS));
    ui_rect_t track = ui_light_region(LIGHT_HIT_WARM_TRACK);
    ui_handle_tap(&st, track.x + track.w * 3 / 4, track.y + track.h / 2);
    ui_render_light(&fb, &st);
    snprintf(path, sizeof(path), "%s/light.pgm", outdir);
    if (write_pgm(&fb, path) != 0) {
        return 2;
    }

    // 3) Tự kiểm hit-map trang chính: tâm từng tile.
    static const char *names[TILE_COUNT] = {
        "Doc tiep", "Thu vien", "Truyen file", "Den", "WiFi", "Bluetooth", "Cai dat",
    };
    for (int id = 0; id < TILE_COUNT; id++) {
        ui_rect_t r = ui_tile_rect((tile_id_t)id);
        char name[64];
        snprintf(name, sizeof(name), "hit tam tile %s", names[id]);
        check(ui_home_hit(r.x + r.w / 2, r.y + r.h / 2) == id, name);
    }
    // Khe giữa hai cột (x = 342) và khe giữa hai hàng (y = 618) phải NONE.
    check(ui_home_hit(342, 400) == TILE_NONE, "hit khe doc giua 2 cot -> NONE");
    check(ui_home_hit(100, 618) == TILE_NONE, "hit khe ngang giua 2 hang -> NONE");
    check(ui_home_hit(342, 1000) == TILE_NONE, "hit goc chet duoi -> NONE");

    // Tự kiểm hit-map trang đèn.
    check(ui_light_hit(60, 50) == LIGHT_HIT_BACK, "hit nut quay lai");
    ui_rect_t bm = ui_light_region(LIGHT_HIT_BRIGHT_MINUS);
    check(ui_light_hit(bm.x + bm.w / 2, bm.y + bm.h / 2) == LIGHT_HIT_BRIGHT_MINUS, "hit nut - sang");
    ui_rect_t wp = ui_light_region(LIGHT_HIT_WARM_PLUS);
    check(ui_light_hit(wp.x + wp.w / 2, wp.y + wp.h / 2) == LIGHT_HIT_WARM_PLUS, "hit nut + vang");
    check(ui_light_track_level(0, ui_light_region(LIGHT_HIT_BRIGHT_TRACK).x) >= 0 &&
              ui_light_track_level(0, 100000) == UI_LEVEL_MAX,
          "muc thang kep trong 0..24");

    // Tự kiểm điều hướng trọn vòng.
    ui_state_t s2;
    ui_state_init(&s2);
    tap_center(&s2, ui_tile_rect(TILE_LIGHT));
    check(s2.page == PAGE_LIGHT, "dieu huong: chinh -> den");
    tap_center(&s2, ui_light_region(LIGHT_HIT_BRIGHT_PLUS));
    tap_center(&s2, ui_light_region(LIGHT_HIT_BRIGHT_PLUS));
    check(s2.brightness == 16, "dieu huong: sang 14 + 2 = 16");
    tap_center(&s2, ui_light_region(LIGHT_HIT_BACK));
    check(s2.page == PAGE_HOME, "dieu huong: den -> chinh");

    free(buf);
    printf(failures ? "KET QUA: %d FAIL\n" : "KET QUA: tat ca PASS\n", failures);
    return failures ? 1 : 0;
}
