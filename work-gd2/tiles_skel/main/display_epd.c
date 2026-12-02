// display_epd.c — xem display_epd.h.
//
// PHÉP XOAY UI -> NATIVE (điểm chưa có phán quyết bằng mắt):
//   Mặc định theo đúng quy ước EPD_ROT_PORTRAIT của chính epdiy
//   (xem _inverse_rotated_area trong highlevel.c):
//       nx = (FB_H - 1) - uy;   ny = ux
//   Hướng portrait còn lại là nghịch đảo 180° của phép này:
//       nx = uy;                ny = (FB_W - 1) - ux
//   Chọn bằng DISPLAY_UI_ROT_INVERTED (0/1). Nếu lần flash đầu cho
//   thấy màn hình chính lên ngược đầu, chỉ cần lật macro này — hit-map
//   chạm không đổi vì FT6336U trả tọa độ thẳng trong hệ UI (đã kiểm
//   bằng tay ở làn B), phép xoay chỉ nằm ở đường vẽ.
#include "display_epd.h"

#include <stdio.h>
#include <string.h>

#include "driver/usb_serial_jtag.h"
#include "epd_highlevel.h"
#include "freertos/FreeRTOS.h"
#include "epdiy.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "metalio_waveform.h"
#include "panel_power.h"

static const char *TAG = "display_epd";

#define TEMP_C 25 /* nhu display_test: board get_temperature tra 25.0 */

#define DISPLAY_UI_ROT_INVERTED 1

#define NATIVE_W 1216 /* epd_width() sau epd_init — BOARD_PANEL_WIDTH */
#define NATIVE_H 684

static fb_t s_fb;
static uint8_t *s_fb_buf;
static EpdiyHighlevelState s_hl;
static uint8_t *s_hl_fb; /* framebuffer native cua epd_hl (PSRAM) */
static bool s_ready;
static display_busy_cb_t s_busy_cb;
/* P4 (lan panel-fix): present ke tiep phai clear GC16 toan man
 * truoc khi ve (present dau tien sau khi thuc). */
static bool s_wake_clear_pending;

void display_epd_set_busy_cb(display_busy_cb_t cb) {
    s_busy_cb = cb;
}

/* ------------------------------------------------------------------ */
/* Xoay + chep framebuffer                                             */
/* ------------------------------------------------------------------ */

static inline uint8_t ui_px(const fb_t *fb, int x, int y) {
    uint8_t b = fb->data[y * (FB_W / 2) + x / 2];
    return (x & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
}

static inline void hl_set_px(int nx, int ny, uint8_t gray4) {
    uint8_t *p = &s_hl_fb[ny * (NATIVE_W / 2) + nx / 2];
    if (nx & 1) {
        *p = (uint8_t)((*p & 0x0F) | (gray4 << 4));
    } else {
        *p = (uint8_t)((*p & 0xF0) | (gray4 & 0x0F));
    }
}

static inline void ui_to_native(int ux, int uy, int *nx, int *ny) {
#if DISPLAY_UI_ROT_INVERTED
    *nx = uy;
    *ny = (FB_W - 1) - ux;
#else
    *nx = (FB_H - 1) - uy;
    *ny = ux;
#endif
}

/* Vung native (EpdRect) tuong ung mot vung UI — dung cho update_area. */
static EpdRect ui_rect_to_native(ui_rect_t r) {
#if DISPLAY_UI_ROT_INVERTED
    EpdRect n = {.x = r.y, .y = FB_W - r.x - r.w, .width = r.h, .height = r.w};
#else
    EpdRect n = {.x = FB_H - r.y - r.h, .y = r.x, .width = r.h, .height = r.w};
#endif
    return n;
}

static ui_rect_t clamp_to_fb(ui_rect_t r) {
    if (r.x < 0) {
        r.w += r.x;
        r.x = 0;
    }
    if (r.y < 0) {
        r.h += r.y;
        r.y = 0;
    }
    if (r.x + r.w > FB_W) {
        r.w = FB_W - r.x;
    }
    if (r.y + r.h > FB_H) {
        r.h = FB_H - r.y;
    }
    if (r.w < 0) {
        r.w = 0;
    }
    if (r.h < 0) {
        r.h = 0;
    }
    return r;
}

/* Chep mot vung UI (da clamp) sang framebuffer native. Tra so ms.
 * Nae 30/11: ban cu goi ui_to_native + hl_set_px cho TUNG diem —
 * 112 ms moi lan ve toan man (log may that), nam trong 1,67 s cua
 * moi lan cham. Phan loi chan (x, y deu chan) nay chep theo cap:
 * mot byte nguon chua 2 cot UI (ux chan/le), hai dong UI lien tiep
 * gop thanh mot byte native (nx = uy chan/le). Ria le van di duong
 * tung diem. */
static int64_t blit_rect(const fb_t *fb, ui_rect_t r) {
    int64_t t0 = esp_timer_get_time();
    int ax0 = (r.x + 1) & ~1, ax1 = (r.x + r.w) & ~1;
    int ay0 = (r.y + 1) & ~1, ay1 = (r.y + r.h) & ~1;
#if DISPLAY_UI_ROT_INVERTED
    if (ax1 > ax0 && ay1 > ay0) {
        const int sstride = FB_W / 2, dstride = NATIVE_W / 2;
        /* Theo khoi 64 dong UI: doc theo cot tren PSRAM moi byte la
         * mot lan truot cache (ban dau tien chua chia khoi van 114 ms);
         * 64 dong nguon = ~22 KB nam gon trong cache, moi dong native
         * nhan tron 32 byte lien nhau. */
        for (int by = ay0; by < ay1; by += 64) {
            int ey = by + 64 < ay1 ? by + 64 : ay1;
            for (int ux = ax0; ux < ax1; ux += 2) {
                const uint8_t *src = fb->data + ux / 2;
                uint8_t *d0 = s_hl_fb + ((FB_W - 1) - ux) * dstride; /* cot ux */
                uint8_t *d1 = s_hl_fb + ((FB_W - 2) - ux) * dstride; /* cot ux+1 */
                for (int uy = by; uy < ey; uy += 2) {
                    uint8_t b0 = src[uy * sstride], b1 = src[(uy + 1) * sstride];
                    d0[uy / 2] = (uint8_t)((b0 & 0x0F) | (b1 << 4));
                    d1[uy / 2] = (uint8_t)((b0 >> 4) | (b1 & 0xF0));
                }
            }
        }
    } else {
        ax0 = ax1 = ay0 = ay1 = 0;
    }
#else
    ax0 = ax1 = ay0 = ay1 = 0; /* xoay kia: chi duong tung diem */
#endif
    for (int uy = r.y; uy < r.y + r.h; uy++) {
        bool row_in = uy >= ay0 && uy < ay1;
        for (int ux = r.x; ux < r.x + r.w; ux++) {
            if (row_in && ux >= ax0 && ux < ax1) {
                ux = ax1 - 1;
                continue;
            }
            int nx, ny;
            ui_to_native(ux, uy, &nx, &ny);
            hl_set_px(nx, ny, ui_px(fb, ux, uy));
        }
    }
    return (esp_timer_get_time() - t0) / 1000;
}

/* ------------------------------------------------------------------ */
/* Chu trinh trinh dien                                                */
/* ------------------------------------------------------------------ */

static esp_err_t run_update(const fb_t *fb, const ui_rect_t *ui_area,
                            bool boot_clear, bool full_wf,
                            bool short_du, enum EpdDrawMode mode,
                            const char *what) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    int64_t t_start = esp_timer_get_time();

    esp_err_t err = panel_power_on();
    int64_t poweron_ms = (esp_timer_get_time() - t_start) / 1000;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "present[%s]: power-on loi %s — bo qua lan ve nay",
                 what, esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "present[%s]: power-on OK (%lld ms), VCOM doc lai = %d mV",
             what, (long long)poweron_ms, panel_power_vcom_read_mv());

    /* P4: present dau tien sau khi thuc khoi screen-off/khoa chay
     * cung chu trinh clear nhu boot present. Co chi tieu thu khi
     * power-on da thanh cong (present that su dua dien len panel);
     * power-on loi thi co o lai cho present ke tiep. */
    bool do_clear = boot_clear || s_wake_clear_pending;
    if (s_wake_clear_pending) {
        s_wake_clear_pending = false;
        ESP_LOGI(TAG, "present[%s]: P4 — clear GC16 toan man truoc "
                      "khi ve (present dau sau thuc)", what);
    }

    if (s_busy_cb) {
        s_busy_cb(true);
    }
    if (do_clear) {
        int64_t t_clear = esp_timer_get_time();
        epd_clear();
        ESP_LOGI(TAG, "present[%s]: epd_clear xong sau %lld ms", what,
                 (long long)((esp_timer_get_time() - t_clear) / 1000));
        epd_hl_set_all_white(&s_hl);
    }

    /* Nae 30/11: cham UI thuong dung waveform rut gon (GC16 36 khung,
     * ~0,3 s nhanh hon); clear/lam moi toan phan van 48 khung day du
     * de don bong ma. Xem metalio_waveform_fast(). */
    bool use_full = do_clear || full_wf;
    const EpdWaveform *wf;
    if (use_full) {
        wf = &metalio_stock_waveform;
        mode = MODE_GC16;
    } else if (short_du && mode == MODE_DU) {
        wf = metalio_waveform_short_du();
    } else {
        wf = metalio_waveform_fast();
    }
    epd_hl_waveform(&s_hl, wf);

    enum EpdDrawError derr;
    int64_t blit_ms;
    int64_t t_upd = esp_timer_get_time();
    if (ui_area == NULL) {
        ui_rect_t full = {0, 0, FB_W, FB_H};
        blit_ms = blit_rect(fb, full);
        derr = epd_hl_update_screen(&s_hl, mode, TEMP_C);
    } else {
        ui_rect_t r = clamp_to_fb(*ui_area);
        blit_ms = blit_rect(fb, r);
        EpdRect n = ui_rect_to_native(r);
        ESP_LOGI(TAG, "present[%s]: vung UI (%d,%d %dx%d) -> native "
                      "(%d,%d %dx%d)",
                 what, r.x, r.y, r.w, r.h, n.x, n.y, n.width, n.height);
        derr = epd_hl_update_area(&s_hl, mode, TEMP_C, n);
    }
    if (s_busy_cb) {
        s_busy_cb(false);
    }
    int64_t upd_ms = (esp_timer_get_time() - t_upd) / 1000;

    if (derr == EPD_DRAW_SUCCESS) {
        bool is_stock = (wf == &metalio_stock_waveform);
        const char *wf_name = use_full
                                  ? "GC16-48"
                                  : (mode == MODE_DU
                                         ? (short_du ? "DU-8" : "DU-20")
                                         : (mode == MODE_GL16
                                                ? (is_stock ? "GL16-48" : "GL16-37")
                                                : (is_stock ? "GC16-48" : "GC16-36")));
        ESP_LOGI(TAG, "present[%s]: update err=0x%x OK — wf %s (mode 0x%x), "
                      "poweron %lld ms, blit %lld ms, update %lld ms, "
                      "tong chu trinh %lld ms",
                 what, (unsigned)derr, wf_name, (unsigned)mode,
                 (long long)poweron_ms, (long long)blit_ms, (long long)upd_ms,
                 (long long)((esp_timer_get_time() - t_start) / 1000));
    } else {
        ESP_LOGW(TAG, "present[%s]: update tra err=0x%x — poweron %lld ms, "
                      "blit %lld ms, update %lld ms",
                 what, (unsigned)derr, (long long)poweron_ms,
                 (long long)blit_ms, (long long)upd_ms);
        if (derr & EPD_DRAW_TIMEOUT) {
            ESP_LOGE(TAG, "present[%s]: EPD_DRAW_TIMEOUT — duong LCD/DMA "
                          "khong hoan thanh; trang thai panel se dong bo "
                          "lai o lan full refresh ke tiep",
                     what);
        }
    }

    err = panel_power_off();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "present[%s]: power-off loi %s", what,
                 esp_err_to_name(err));
    }
    return derr == EPD_DRAW_SUCCESS ? ESP_OK : ESP_FAIL;
}

fb_t *display_epd_init(void) {
    size_t size = (size_t)FB_W * FB_H / 2;
    s_fb_buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_fb_buf) {
        ESP_LOGE(TAG, "khong cap phat duoc framebuffer logic %u byte (PSRAM)",
                 (unsigned)size);
        return NULL;
    }
    fb_init(&s_fb, s_fb_buf);

    s_hl = epd_hl_init(&metalio_stock_waveform);
    s_hl_fb = epd_hl_get_framebuffer(&s_hl);
    if (!s_hl_fb) {
        ESP_LOGE(TAG, "epd_hl_init tra framebuffer NULL");
        return NULL;
    }
    s_ready = true;
    ESP_LOGI(TAG, "san sang: fb logic %dx%d (%u byte PSRAM), fb native "
                  "%dx%d @ %p, xoay UI->native: %s",
             FB_W, FB_H, (unsigned)size, NATIVE_W, NATIVE_H, (void *)s_hl_fb,
             DISPLAY_UI_ROT_INVERTED ? "INVERTED (nx=uy, ny=W-1-ux)"
                                     : "epdiy PORTRAIT (nx=H-1-uy, ny=ux)");
    return &s_fb;
}

void display_epd_request_wake_clear(void) {
    s_wake_clear_pending = true;
}

esp_err_t display_epd_boot_present(const fb_t *fb, const char *what) {
    return run_update(fb, NULL, true, true, false, MODE_GC16, what);
}

esp_err_t display_epd_present(const fb_t *fb, const ui_rect_t *ui_area,
                              const char *what) {
    return run_update(fb, ui_area, false, false, false, MODE_DU, what);
}

esp_err_t display_epd_present_fast(const fb_t *fb, const ui_rect_t *ui_area,
                                   const char *what) {
    return run_update(fb, ui_area, false, false, true, MODE_DU, what);
}

esp_err_t display_epd_present_text(const fb_t *fb, const ui_rect_t *ui_area,
                                   const char *what) {
    return run_update(fb, ui_area, false, false, false, MODE_GL16, what);
}

esp_err_t display_epd_present_full(const fb_t *fb, const char *what) {
    return run_update(fb, NULL, false, true, false, MODE_GC16, what);
}

/* ------------------------------------------------------------------ */
/* Chụp màn hình qua console (dump framebuffer logic dạng base64)      */
/* ------------------------------------------------------------------ */

static const char k_b64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void display_epd_dump_shot(void) {
    if (!s_ready || !s_fb_buf) {
        ESP_LOGW(TAG, "shot: chua san sang");
        return;
    }
    /* Dump 1bpp nguong 8/15 + PackBits: ban 4bpp tho 415.872 byte
     * (base64 554 KB) khong qua noi kenh console ~1-2 KB/s — da thu
     * 27/11, 420 s chua xong. Ban 1bpp (stride 86 byte/dong, tong
     * 104.576 byte) nen PackBits con vai chuc KB, du doc chu de tu
     * lai giao dien. Dinh dang PackBits chuan: byte dieu khien
     * 0..127 = n+1 byte nguyen van; 129..255 = lap byte ke tiep
     * (257-n) lan; 128 = nop. Bit 1 = trang, MSB truoc. */
    const size_t bw_stride = (FB_W + 7) / 8;
    const size_t bw_total = bw_stride * FB_H;
    uint8_t *bw = heap_caps_malloc(bw_total + bw_total / 128 + 64 +
                                   bw_total,
                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!bw) {
        ESP_LOGE(TAG, "shot: khong cap phat duoc PSRAM cho ban 1bpp");
        return;
    }
    uint8_t *packed = bw;              /* ban 1bpp o dau buffer */
    uint8_t *rle = bw + bw_total;      /* RLE ghi tiep sau */
    for (int y = 0; y < FB_H; y++) {
        uint8_t cur = 0;
        int nb = 0;
        for (int x = 0; x < FB_W; x++) {
            uint8_t byte = s_fb_buf[(y * FB_W + x) / 2];
            int px = (x % 2 == 0) ? (byte >> 4) : (byte & 0x0F);
            cur = (uint8_t)((cur << 1) | (px >= 8 ? 1 : 0));
            if (++nb == 8) {
                packed[y * bw_stride + x / 8] = cur;
                cur = 0;
                nb = 0;
            }
        }
        if (nb > 0) {
            cur = (uint8_t)(cur << (8 - nb)) | (uint8_t)((1 << (8 - nb)) - 1);
            packed[y * bw_stride + (FB_W - 1) / 8] = cur;
        }
    }
    const size_t total = bw_total;
    size_t rp = 0;
    size_t i = 0;
    while (i < total) {
        size_t run = 1;
        while (i + run < total && packed[i + run] == packed[i] &&
               run < 128) {
            run++;
        }
        if (run >= 3) {
            rle[rp++] = (uint8_t)(257 - run);
            rle[rp++] = packed[i];
            i += run;
        } else {
            size_t start = i;
            while (i < total && i - start < 128) {
                size_t r2 = 1;
                while (i + r2 < total &&
                       packed[i + r2] == packed[i] && r2 < 128) {
                    r2++;
                }
                if (r2 >= 3) {
                    break;
                }
                i++;
            }
            rle[rp++] = (uint8_t)(i - start - 1);
            memcpy(rle + rp, packed + start, i - start);
            rp += i - start;
        }
    }
    const uint8_t *src = rle;
    const size_t src_len = rp;
    /* Ma hoa toan bo vao PSRAM truoc (printf tung dong qua console bi
     * nghe~n ~43 ms/dong — do duong console, khong phai do ma hoa). */
    const size_t enc_cap = ((src_len + 2) / 3) * 4 + src_len / 57 + 256;
    char *enc = heap_caps_malloc(enc_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!enc) {
        ESP_LOGE(TAG, "shot: khong cap phat duoc %u byte PSRAM cho base64",
                 (unsigned)enc_cap);
        heap_caps_free(bw);
        return;
    }
    size_t ep = 0;
    int col = 0;
    uint32_t acc = 0;
    int nbits = 0;
    for (size_t i2 = 0; i2 < src_len; i2++) {
        acc = (acc << 8) | src[i2];
        nbits += 8;
        while (nbits >= 6) {
            nbits -= 6;
            enc[ep++] = k_b64[(acc >> nbits) & 0x3F];
            if (++col == 76) {
                enc[ep++] = '\n';
                col = 0;
            }
        }
    }
    if (nbits > 0) {
        enc[ep++] = k_b64[(acc << (6 - nbits)) & 0x3F];
    }
    size_t data_chars = 0;
    for (size_t i = 0; i < ep; i++) {
        if (enc[i] != '\n') {
            data_chars++;
        }
    }
    while (data_chars % 4) {
        enc[ep++] = '=';
        data_chars++;
    }
    if (col || ep == 0 || enc[ep - 1] != '\n') {
        enc[ep++] = '\n';
    }

    /* Tat log tam thoi de khong dong log nao chen giua dump, roi ghi
     * qua stdio theo khoi 8 KB (printf tung dong 76 ky tu bi nghe~n
     * ~43 ms/dong; ghi truc tiep bang driver USJ thi du lieu bi roi
     * vi driver dang do console VFS quan ly — da thu ca hai, 27/11). */
    esp_log_level_set("*", ESP_LOG_NONE);
    printf("\n==SHOT BEGIN w=%d h=%d bytes=%u rle=%u bpp=1==\n", FB_W,
           FB_H, (unsigned)total, (unsigned)src_len);
    size_t off = 0;
    while (off < ep) {
        size_t chunk = ep - off > 8192 ? 8192 : ep - off;
        size_t w = fwrite(enc + off, 1, chunk, stdout);
        if (w == 0) {
            break;
        }
        off += w;
    }
    printf("==SHOT END==\n");
    fflush(stdout);
    esp_log_level_set("*", ESP_LOG_INFO);
    heap_caps_free(enc);
    heap_caps_free(bw);
    ESP_LOGI(TAG, "shot: da dump ban 1bpp %u byte (RLE %u -> base64 %u)",
             (unsigned)total, (unsigned)src_len, (unsigned)ep);
}
