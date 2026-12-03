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
/* Bìa giả: dải xám chéo + khung, để xem bố cục có bìa (03/12 kiểu giao diện). */
static bool fake_cover(fb_t *fb, ui_rect_t r) {
    for (int y = 0; y < r.h; y++)
        for (int x = 0; x < r.w; x++)
            fb_set_pixel(fb, r.x + x, r.y + y, (uint8_t)(((x + y) * 15 / (r.w + r.h)) & 15));
    return true;
}
static bool fake_recent(fb_t *fb, int slot, ui_rect_t r) { (void)slot; return fake_cover(fb, r); }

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
    /* Mỗi kiểu: tab Đọc có sách đang đọc + 3 sách gần đây. */
    ui_set_cover_painter(fake_cover);
    ui_set_recent_cover_painter(fake_recent);
    snprintf(st.continue_title, sizeof st.continue_title, "Lê Minh Chi Kiếm: quyển thượng");
    snprintf(st.continue_author, sizeof st.continue_author, "Cổ Long");
    snprintf(st.continue_sub, sizeof st.continue_sub, "Chương 12/80");
    st.continue_pct = 37; st.book_open = true; st.book_count = 42; st.battery_pct = 81;
    st.wifi_on = true; snprintf(st.wifi_ssid, sizeof st.wifi_ssid, "Nha Mike");
    snprintf(st.clock_str, sizeof st.clock_str, "09:41");
    snprintf(st.date_str, sizeof st.date_str, "T5 03/12");
    const char *tt[3] = {"Tiếu Ngạo Giang Hồ", "Thần Điêu Hiệp Lữ", "Lộc Đỉnh Ký"};
    for (int i = 0; i < 3; i++) {
        snprintf(st.recent[i].title, sizeof st.recent[i].title, "%s", tt[i]);
        st.recent[i].pct = 20 * i + 5; st.recent[i].valid = true;
    }
    for (int th = 0; th < UI_THEME_COUNT; th++) {
        ui_set_theme(th);
        for (int tab = 0; tab < TAB_COUNT; tab += 3) {
            st.active_tab = tab; st.highlight = tab == 0 ? 1 : -1;
            ui_render_home(&fb, &st);
            char p[256];
            snprintf(p, sizeof p, "%s/theme%d-tab%d.pgm", argc > 1 ? argv[1] : "out", th, tab);
            pgm(&fb, p);
        }
    }
    return 0;
}
