/* xem_ui.c — Nae 30/11: ve trang chinh tung tab ra PGM + do nhan tile
 * tran khung. preview.c cu da lech API ui.h (khong build duoc), file nay
 * thay cho viec xem bang may. Chay: sh tools/xem_ui.sh */
#include <stdio.h>
#include <stdlib.h>
#include "fb.h"
#include "ui.h"
#include "text.h"
#include "fonts.h"
static void pgm(const fb_t *fb, const char *p) {
    FILE *f = fopen(p, "wb");
    fprintf(f, "P5\n%d %d\n255\n", fb->w, fb->h);
    for (int y = 0; y < fb->h; y++)
        for (int x = 0; x < fb->w; x++) fputc(fb_get_pixel(fb, x, y) * 17, f);
    fclose(f);
}
int main(int argc, char **argv) {
    fb_t fb;
    fb_init(&fb, malloc(FB_W * FB_H / 2));
    ui_state_t st;
    ui_state_init(&st);
    int tran = 0;
    for (int tab = 0; tab < TAB_COUNT; tab++) {
        st.active_tab = tab; st.page = PAGE_HOME;
        ui_render_home(&fb, &st);
        char p[256];
        snprintf(p, sizeof p, "%s/home-tab%d.pgm", argc > 1 ? argv[1] : "out", tab);
        pgm(&fb, p);
        for (int i = 0; i < ui_home_tile_count(tab); i++) {
            ui_rect_t r = ui_home_tile_rect(tab, i);
            const char *l = ui_home_tile_label(tab, i);
            int w = text_width(&vi_bold_17, l);
            if (w > r.w - 16) { printf("TRAN tab%d tile%d '%s' %d > %d\n", tab, i, l, w, r.w - 16); tran++; }
        }
    }
    printf("tile tran: %d\n", tran);
    return 0;
}
