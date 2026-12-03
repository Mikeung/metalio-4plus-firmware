// tiles_skel_main.c — Firmware TÍCH HỢP GĐ2 cho Metalio E-Ink 4 Plus.
//
// Nối khung tiles (ui/fb/text/fonts) với toàn bộ driver đã chứng minh
// trên máy thật ở GĐ1:
//   - panel: panel_power (TCA9555 + TPS65185) + epdiy đã vá #1–#34,
//     epd_init với EPD_LUT_64K (điều kiện đường LUT nhanh, patch #33);
//   - touch FT6336U (tọa độ trả thẳng hệ UI portrait 684x1216);
//   - nút VOL+/VOL−/POWER qua TCA9555 + phím AI GPIO61 + 3 phím cảm
//     ứng mặt trước ở dải kính dưới màn hình (qua FT6336U), tất cả
//     qua bộ phân loại nhấn ngắn/giữ 600 ms/đúp 350 ms;
//   - đèn trước LEDC (cool GPIO6 / warm GPIO7, 20 kHz, 10 bit).
//
// Luồng: boot -> chẩn đoán expander/TPS -> epd_init -> clear -> vẽ màn
// hình chính GC16 toàn màn -> vòng lặp sự kiện (chạm + nút) -> thang
// idle GĐ4 (powerman): tắt màn hình (màn hình ngủ bìa sách) -> khoá
// -> ngủ sâu ext1, mốc mặc định 3/5/10 phút chỉnh được trong Cài
// đặt. Điện panel chỉ bật trong từng chu trình vẽ (display_epd) nên
// rail watchdog 45 s (kiến trúc an toàn GĐ1, giữ nguyên) không bao
// giờ chạm trong vận hành thường — nó chỉ còn là lớp cắt điện độc
// lập khi luồng chính treo.
//
// Điều hướng:
//   - chạm tile Đèn -> trang Đèn: slider/nút −/+ chỉnh THẬT đèn trước;
//   - chạm tile Thư viện -> trang danh sách sách trên thẻ SD (GĐ3-A);
//   - chạm tile Đọc tiếp -> mở đúng sách/trang đã lưu trong NVS
//     (chưa có vị trí đã lưu -> tự hạ xuống trang Thư viện);
//   - chạm các tile còn lại -> trang placeholder (tiêu đề + nút Back);
//   - trong trang đọc: chạm theo bản đồ vùng tự gán (6.11); nút
//     VOL theo PROFILE nút (6.13, btnmap — mặc định Combo 1: ngắn =
//     lật trang, giữ = nhảy chương, đúp = panel/trang chính; profile
//     CHỈ áp dụng trong màn hình đọc, các trang khác giữ hành vi
//     cũ); vị trí đọc lưu NVS sau MỖI lần lật trang; mỗi 10 lần lật
//     có 1 lần full refresh chống bóng ma;
//   - tile Truyền file -> USB Mass Storage THẬT (GĐ4-B, esp_tinyusb
//     MSC trên thẻ SD): bắt đầu/kết thúc phiên do main điều phối
//     (start/end_usb_session), host eject hoặc nút bất kỳ trên máy
//     đều kết thúc phiên an toàn rồi mount lại thẻ + quét lại;
//   - VOL+/VOL− nhấn ngắn: trang chính = di chuyển khung chọn tile,
//     trang Đèn = tăng/giảm độ sáng, thư viện = di chuyển highlight
//     (giữ = lật trang danh sách); nút nguồn KHÔNG gán lại (chỉ log).
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "btnmap.h"
#include "btnui.h"
#include "btui.h"
#include "bt_hid.h"
#include "button_classifier.h"
#include "devcode.h"
#include "display_epd.h"
#include "driver/gpio.h"
#include "soc/hp_system_struct.h"
#include "driver/i2c_master.h"
#include "driver/usb_serial_jtag.h"
#include "epdiy.h"
#include "epub.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_ota_ops.h"
#include "esp_psram.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "frontlight.h"
#include "ft6336u.h"
#include "fw_version.h"
#include "keyboard.h"
#include "library.h"
#include "metalio_4plus.h"
#include "metalio_board.h"
#include "otaupd.h"
#include "panel_power.h"
#include "periph.h"
#include "mirror.h"
#include "onedrive.h"
#include "portal_client.h"
#include "powerman.h"
#include "readcfg.h"
#include "reader.h"
#include "settings_ui.h"
#include "sleepui.h"
#include "store.h"
#include "tca9555_keys.h"
#include "text.h"
#include "timesync.h"
#include "transfer.h"
#include "ttf_font.h"
#include "tts_dl.h"
#include "tts_runner.h"
#include "tts_ui.h"
#include "tts_voices.h"
#include "audio_out.h"
#include "ui.h"
#include "usb_msc.h"
#include "phonelink.h"
#include "webfile.h"
#include "wifi_manager.h"
#include "wifiui.h"

static const char *TAG = "tiles_fw";

#define FONTS_DIR LIB_MOUNT_POINT "/Fonts"
_Static_assert(RZ_COUNT == STORE_ZONE_COUNT,
               "thu tu/so vung cham phai khop blob prefs cua store");
_Static_assert(BTNMAP_SLOT_COUNT == STORE_BTN_SLOT_COUNT,
               "so o nut phai khop blob cau hinh nut cua store");

#define TOUCH_WAIT_MS 30 /* nhip cho IRQ/poll touch trong vong lap */

/* ------------------------------------------------------------------ */
/* Rail watchdog — giu nguyen ban display_test (GĐ1)                   */
/* ------------------------------------------------------------------ */
#define RAIL_WATCHDOG_LIMIT_MS 45000
#define RAIL_WATCHDOG_POLL_MS 1000

static void rail_watchdog_task(void *arg) {
    (void)arg;
    ESP_LOGI(TAG, "rail watchdog: dang chay (poll %d ms, cat rail neu "
                  "bat qua %d ms)",
             RAIL_WATCHDOG_POLL_MS, RAIL_WATCHDOG_LIMIT_MS);
    bool was_on = false;
    uint32_t last_bucket = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(RAIL_WATCHDOG_POLL_MS));
        if (panel_power_is_on()) {
            uint32_t on_ms = panel_power_rail_on_ms();
            uint32_t bucket = on_ms / 10000;
            if (!was_on || bucket != last_bucket) {
                ESP_LOGI(TAG, "rail watchdog: rail dang ON %lu ms "
                              "(nguong cat %d ms)",
                         (unsigned long)on_ms, RAIL_WATCHDOG_LIMIT_MS);
                last_bucket = bucket;
            }
            was_on = true;
            if (on_ms > RAIL_WATCHDOG_LIMIT_MS) {
                ESP_LOGE(TAG, "rail watchdog: rail bat %lu ms > %d ms — "
                              "CAT RAIL ngay (power-off doc lap)",
                         (unsigned long)on_ms, RAIL_WATCHDOG_LIMIT_MS);
                esp_err_t err = panel_power_off();
                ESP_LOGE(TAG, "rail watchdog: power-off tra %s",
                         esp_err_to_name(err));
            }
        } else {
            if (was_on) {
                ESP_LOGI(TAG, "rail watchdog: rail da OFF");
            }
            was_on = false;
        }
    }
}

static void rail_watchdog_start(void) {
    BaseType_t r = xTaskCreate(rail_watchdog_task, "rail_wd", 3072, NULL,
                               configMAX_PRIORITIES - 1, NULL);
    if (r != pdPASS) {
        ESP_LOGE(TAG, "rail watchdog: TAO TASK THAT BAI — van tiep tuc "
                      "nhung mat lop an toan doc lap");
    }
}

/* ------------------------------------------------------------------ */
/* Chụp màn hình từ xa qua USB-Serial-JTAG (phục vụ ảnh quảng bá)      */
/* Nhận byte 'S' -> dump framebuffer logic dạng base64 ra console.     */
/* ------------------------------------------------------------------ */
/* Lenh cham gia lap tu serial: shot task chi day vao hang doi, vong
 * lap chinh thuc thi qua DUNG duong xu ly cua cham that (powerman +
 * handle_tap) de hanh vi khong lech nhau. */
typedef struct {
    int x, y;
    uint32_t time_ms;
} tap_cmd_t;
static QueueHandle_t s_tap_queue;

/* Lenh 'P' qua serial: chan doan panel (dump thanh ghi + xa dien +
 * present DEN/TRANG) — shot task chi bat co, vong lap chinh thuc thi
 * vi can dung panel_power/display (khong an toan tu task serial). */
static volatile bool s_diag_pending;
static volatile bool s_force_sleep_pending;
/* Moc (ms esp_timer) vong su kien bat dau sau present boot. */
static uint32_t s_loop_start_ms;

/* Lenh 'Q' qua serial: hoi sinh TPS (dump day dai thanh ghi + xoa
 * INT latch + vong WAKEUP dung datasheet) — cung co che co voi 'P'. */
static volatile bool s_recovery_pending;

/* Lenh 'W' qua serial: ma tran tu kiem tra ghi the sau HTTP
 * (webfile_sd_selftest) — chay trong task rieng vi lau (tu bat
 * SoftAP + tu request + upload ~300 KB), vong chinh chi spawn. */
static volatile bool s_sdtest_pending;
static bool s_sdtest_running;

static void sdtest_task(void *arg) {
    (void)arg;
    webfile_sd_selftest();
    s_sdtest_running = false;
    vTaskDelete(NULL);
}

/* 03/12 lenh 'G': do hoat dong CHAN panel trong luc ve (chay kem diag
 * P). Bat input (khong doi duong ra), lay mau 14 s, dem so lan doi muc
 * tung chan; chan dung im luc ve = cho dut. Chinh lenh nay bat duoc
 * "panel dong bang sau ngu sau": CKV (GPIO40) dung im vi RAM RMT mat
 * nguon (rmt_compat.c, PATCHES.md #35) — thanh ghi TPS/TCA va err=0
 * khong bao gio thay. Kem: co prdyn + thu ghi/doc RAM RMT. */
static void pin_activity_task(void *arg) {
    (void)arg;
    static const int pins[] = {4, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17,
                               18, 19, 35, 37, 40};
    enum { N = sizeof(pins) / sizeof(pins[0]) };
    uint32_t tog[N] = {0}, ones[N] = {0}, samples = 0;
    int last[N];
    for (int i = 0; i < N; i++) {
        gpio_input_enable(pins[i]);
        last[i] = gpio_get_level(pins[i]);
    }
    int64_t end = esp_timer_get_time() + 14000000;
    while (esp_timer_get_time() < end) {
        for (int i = 0; i < N; i++) {
            int v = gpio_get_level(pins[i]);
            if (v != last[i]) { tog[i]++; last[i] = v; }
            ones[i] += v;
        }
        if ((++samples & 1023) == 0) vTaskDelay(1);
    }
    ESP_LOGI(TAG, "PINACT HPSYS memclk=0x%08lx prdyn=0x%08lx rmt_mem_lp=0x%08lx",
             (unsigned long)HP_SYSTEM.peri_mem_clk_force_on.val,
             (unsigned long)HP_SYSTEM.sys_prdyn_st.val,
             (unsigned long)HP_SYSTEM.sys_rmt_mem_lp_ctrl.val);
    {
        volatile uint32_t *m = (volatile uint32_t *)0x20355800 + 48;
        ESP_LOGI(TAG, "PINACT RMTMEM ch1: %08lx %08lx %08lx %08lx",
                 (unsigned long)m[0], (unsigned long)m[1],
                 (unsigned long)m[2], (unsigned long)m[3]);
        uint32_t old = m[2];
        m[2] = 0x12345678;
        ESP_LOGI(TAG, "PINACT RMTMEM ghi 0x12345678 doc lai %08lx",
                 (unsigned long)m[2]);
        m[2] = old;
    }
    for (int i = 0; i < N; i++) {
        ESP_LOGI(TAG, "PINACT GPIO%d: doi muc %lu lan, muc 1 %lu/%lu mau",
                 pins[i], (unsigned long)tog[i], (unsigned long)ones[i],
                 (unsigned long)samples);
    }
    vTaskDelete(NULL);
}

static void shot_task(void *arg) {
    (void)arg;
    usb_serial_jtag_driver_config_t cfg = {
        .tx_buffer_size = 2048,
        .rx_buffer_size = 2048,
    };
    esp_err_t e = usb_serial_jtag_driver_install(&cfg);
    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "shot: cai USJ loi %s — van thu doc tiep",
                 esp_err_to_name(e));
    }
    ESP_LOGI(TAG, "shot: san sang — 'S' chup man hinh, 'D' dump "
                  "vet MSC, 'T <x> <y>' cham gia lap (ket thuc "
                  "bang \\n)");
    char line[40];
    int lp = 0;
    uint8_t b;
    while (true) {
        int n = usb_serial_jtag_read_bytes(&b, 1, pdMS_TO_TICKS(500));
        if (n <= 0) {
            continue;
        }
        if (b == 'S' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'S' — dump framebuffer");
            display_epd_dump_shot();
            continue;
        }
        if (b == 'P' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'P' — chan doan panel, "
                          "vong chinh se chay");
            s_diag_pending = true;
            continue;
        }
        if (b == 'Q' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'Q' — hoi sinh TPS, "
                          "vong chinh se chay");
            s_recovery_pending = true;
            continue;
        }
        if (b == 'G' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'G' — do chan panel + chan "
                          "doan P");
            xTaskCreatePinnedToCore(pin_activity_task, "pinact", 4096,
                                    NULL, 2, NULL, 1);
            s_diag_pending = true;
            continue;
        }
        if (b == 'Z' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'Z' — ep ngu sau ngay "
                          "(ke ca dang cam USB), vong chinh se chay");
            s_force_sleep_pending = true;
            continue;
        }
        if (b == 'W' && lp == 0) {
            ESP_LOGI(TAG, "shot: nhan lenh 'W' — tu kiem tra ghi "
                          "the sau HTTP, vong chinh se spawn task");
            s_sdtest_pending = true;
            continue;
        }
        if (b == 'D' && lp == 0) {
            /* Dump vet chan doan MSC (RTC RAM) ngay tren ket noi
             * dang mo — chi doc RAM + ghi log nen chay thang trong
             * shot task nhu 'S'. Day la duong cuu khi dump luc ket
             * thuc phien bi mat (khong nguoi nghe, hoac chinh viec
             * noi lai cong lam chip reset cat dump giua chung). */
            ESP_LOGI(TAG, "shot: nhan lenh 'D' — dump vet chan "
                          "doan MSC");
            usb_msc_diag_dump();
            continue;
        }
        if (b == '\n' || b == '\r') {
            if (lp > 0) {
                line[lp] = '\0';
                int x, y;
                if (sscanf(line, "T %d %d", &x, &y) == 2 &&
                    s_tap_queue != NULL) {
                    tap_cmd_t tc = {
                        .x = x,
                        .y = y,
                        .time_ms = (uint32_t)(esp_timer_get_time() / 1000),
                    };
                    if (xQueueSend(s_tap_queue, &tc, 0) != pdTRUE) {
                        ESP_LOGW(TAG, "shot: hang doi cham day");
                    }
                } else if (strcmp(line, "S") != 0) {
                    ESP_LOGW(TAG, "shot: lenh khong hieu: '%s'", line);
                }
                lp = 0;
            }
            continue;
        }
        if (lp < (int)sizeof(line) - 1) {
            line[lp++] = (char)b;
        }
    }
}

static void shot_task_start(void) {
    s_tap_queue = xQueueCreate(8, sizeof(tap_cmd_t));
    BaseType_t r = xTaskCreate(shot_task, "shot", 8192, NULL, 5, NULL);
    if (r != pdPASS) {
        ESP_LOGW(TAG, "shot: tao task that bai");
    }
}

/* ------------------------------------------------------------------ */
/* Heartbeat cho cac duong loi khong khoi phuc duoc                    */
/* ------------------------------------------------------------------ */
static void fatal_heartbeat(void) {
    uint32_t elapsed_s = 0;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        elapsed_s += 5;
        if (panel_power_is_on()) {
            ESP_LOGW(TAG, "heartbeat: rail van ON bat thuong — tat ngay");
            panel_power_off();
        }
        ESP_LOGI(TAG, "tiles_fw alive (fatal) %lu", (unsigned long)elapsed_s);
    }
}

/* ------------------------------------------------------------------ */
/* Trang thai app + den truoc                                          */
/* ------------------------------------------------------------------ */
static fb_t *s_fb;
static ui_state_t s_st;
static bool s_touch_ok;
/* GĐ3-A: sách EPUB đang hiển thị ở trang thông báo + thống kê lật trang. */
static book_entry_t s_note_book;
static bool s_note_valid;
static uint32_t s_turn_count;
static int64_t s_turn_total_ms;
/* GĐ3-B2: prefs đọc sách (chủ sở hữu bền hoá là main; readcfg/reader
 * chỉ giữ trạng thái chạy) + cờ "trang Đèn mở từ trang đọc" để Back
 * của trang Đèn quay về đúng trang đọc thay vì trang chính. */
static store_reader_prefs_t s_prefs;
static bool s_light_from_reader;
/* GĐ4: settings hệ thống (main sở hữu; settings_ui sửa qua con trỏ,
 * powerman/reader/wifi_manager nhận qua apply_settings) + trang con
 * Font/Vùng chạm quay về đâu (panel đọc hoặc Cài đặt) + cờ màn hình
 * ngủ đang là hình trên panel. */
static store_settings_t s_settings;
static tts_prefs_t s_tts_prefs = {
    .voice_id = TTS_DEFAULT_VOICE_ID,
    .speed_x100 = TTS_SPEED_DEFAULT,
    .volume = TTS_VOLUME_DEFAULT,
    .highlight = true,
};
static page_t s_sub_return = PAGE_PANEL;
static bool s_sleep_shown;
/* Vo tab: OTA/About mo thang tu tile home (khong qua About/Cai dat)
 * thi Back phai ve PAGE_HOME dung tab goc, khong ve trang trung
 * gian nhu luong cu. on_page_entered dat 2 co nay. */
static bool s_ota_from_home;
static bool s_about_from_home;
/* Dinh nghia o cum dieu huong home (canh move_highlight); handle_tap
 * dung som nen khai bao truoc tai day. */
static void home_apply_tab_switch(const char *what);
static void home_switch_tab(int dir, const char *what);
/* GĐ4-B: cau hinh nut theo profile (main so huu ban sao store;
 * btnmap giu trang thai chay) + muc sang nho de bat/tat den bang
 * nut + trang thai host USB lan ve truoc (de ve lai trang USB khi
 * host vua ket noi). */
static store_button_cfg_t s_btncfg;
static int s_light_restore = 14;
static bool s_usb_prev_attached;
/* Cua so cham dup cho tile WiFi / Bluetooth / Den o trang chinh:
 * 400 ms tinh tu luc cham 1 (DOWN1 -> DOWN2). Cham 1 ve trang thai moi
 * ngay (khong cho het 400 ms moi ve e-ink); Den ap PWM ngay va hoan lai
 * neu cham 2 toi trong 400 ms; WiFi/BT hien trang thai moi ngay va chi
 * bat/tat radio sau khi het cua so dup neu khong co cham 2 (tranh ngat
 * WiFi/webfile/BLE hoac dong sach do giai phong RAM khi nguoi dung chi
 * muon mo trang cai dat). */
#define HOME_TILE_DOUBLE_TAP_MS 400

typedef enum {
    TILE_TAP_NONE = 0,
    TILE_TAP_WIFI,
    TILE_TAP_BT,
    TILE_TAP_LIGHT,
} pending_tile_kind_t;

typedef struct {
    pending_tile_kind_t kind;
    uint32_t first_tap_ms;
    bool prev_on;
    int prev_brightness;
    int prev_restore;
    bool ui_optimistic;
} pending_tile_t;

static pending_tile_t s_pending_tile;
static bool s_home_wifi_drawn_on;
static bool s_home_wifi_drawn_conn;
static bool s_home_bt_drawn_on;
static char s_continue_path[LIB_PATH_MAX];
static char s_home_recent_paths[UI_HOME_RECENT_MAX][LIB_PATH_MAX];

static bool path_is_epub(const char *path);

static bool home_draw_continue_cover(fb_t *fb, ui_rect_t box) {
    if (reader_is_open() && epub_is_open() &&
        strcmp(reader_path(), s_continue_path) == 0 &&
        epub_draw_cover_thumb(fb, box)) {
        return true;
    }
    if (s_continue_path[0]) {
        return library_draw_cover_for_path(fb, s_continue_path, box, NULL, 0);
    }
    return false;
}

static bool home_draw_recent_cover(fb_t *fb, int slot_idx, ui_rect_t box) {
    if (slot_idx < 0 || slot_idx >= UI_HOME_RECENT_MAX ||
        !s_home_recent_paths[slot_idx][0]) {
        return false;
    }
    return library_draw_cover_for_path(fb, s_home_recent_paths[slot_idx], box,
                                       NULL, 0);
}

static uint32_t main_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}
/* GĐ5-A: callback WiFi chay o task event loop — chi danh dau de
 * vong lap chinh tu ve lai trang WiFi. */
static volatile bool s_wifi_dirty;
/* GĐ5-C: trang thai WiFi gan nhat (tu callback) de chuyen cho
 * wifiui_on_wifi_event o vong lap chinh. */
static wifi_mgr_state_t s_wifi_last_state = WIFI_MGR_STATE_OFF;
static wifi_mgr_off_reason_t s_wifi_last_reason = WIFI_MGR_OFF_MANUAL;

/* Ap muc den trong ui_state len phan cung that + log doi chieu. */
static void apply_frontlight(const char *why) {
    int pct_b = s_st.brightness * 100 / UI_LEVEL_MAX;
    int pct_w = s_st.warmth * 100 / UI_LEVEL_MAX;
    esp_err_t err = frontlight_set((uint8_t)pct_b, (uint8_t)pct_w);
    uint8_t b = 0, w = 0;
    uint32_t cool = 0, warm = 0;
    frontlight_get_state(&b, &w, &cool, &warm);
    ESP_LOGI(TAG, "frontlight[%s]: sang %d/%d (%d%%) vang %d/%d (%d%%) "
                  "-> duty cool=%lu warm=%lu (set tra %s)",
             why, s_st.brightness, UI_LEVEL_MAX, pct_b, s_st.warmth,
             UI_LEVEL_MAX, pct_w, (unsigned long)cool, (unsigned long)warm,
             esp_err_to_name(err));
    /* Nho muc bat lai + do vang qua khoi dong (khi den dang bat thi muc
     * hien tai chinh la muc can nho). */
    (void)store_save_light(s_st.brightness > 0 ? s_st.brightness
                                               : s_light_restore,
                           s_st.warmth);
}

/* ------------------------------------------------------------------ */
/* GĐ3-A: ve theo trang hien tai + luu vi tri doc                      */
/* ------------------------------------------------------------------ */
/* Danh gia nguon ngoai cho guard ngu sau cua powerman (fix7.3,
 * lan VBUS 28/11 — thay tieu chi fix7.2; bang bang chung day du o
 * LANE-REPORT cua lane-vbus-guard).
 *
 * fix7.2 lay truong LOAI VBUS (reg 0x1E bit 2..0 cua CX25601N) lam
 * tieu chi chinh — sai: may that cam USB doc ra 0 (phan loai nguon
 * di cung duong DPDM dang tat tren bo nay; chinh dpReader ghi
 * trong BOARDS.md "khong suy hien dien nguon tu loai VBUS").
 * fix7.3 dung TIEU CHI TO HOP theo mo hinh dpReader da kiem chung
 * tren cung phan cung nay (OR cac chan, chan nao kich thi ghi vao
 * legs de log phan xu):
 *   - USJ: host dang noi logic (nhu cu, chi la mot chan);
 *   - CHG_STAGE: IC sac bao giai doan sac != 0 (0x1E bit 4..3) VA
 *     sac khong o trang thai disabled (0x16 bit 5 phai set, 0x18
 *     bit 6 phai clear — cap doc nay la bo canh cua dpReader);
 *   - VBUS_TYPE: loai VBUS 1..6 — CHI tin khi duong tinh, khong
 *     bao gio ket luan mat nguon tu gia tri 0;
 *   - BATT_QUIET: pin khong xa — dong gauge >= -5 mA (deadband
 *     +-5 mA theo tai lieu hang BQ27220 ma dpReader trich) va co
 *     DSG (BatteryStatus bit 0) tat; DSG chua doc duoc thi doi
 *     dong >= 0 mA moi tin. Chan nay bat dung ca sac da ngat o
 *     100% (may that luc batch boot: gauge dung 0 mA).
 * Gia tri tung truong doc duoc thi giu lai (last-good) nhu thoi
 * fix7.2 de log on dinh. Rieng loi DOC IC SAC thi ap dung posture
 * fail-safe cua dpReader (metalio_usb_blocks_sleep + ghi chu o
 * metalio_hw.h): trang thai sac KHONG RO thi coi nhu CO nguon
 * ngoai, chan ngu — mot loi I2C thoang qua khong duoc ha guard,
 * va neu bus sac hong han thi may thuc luon thay vi ngu sau khi
 * dang cam dien (chieu hong re hon, bai hoc 18:18). Ham duoc goi
 * moi lan ve trang thai VA dinh ky ~5 s trong vong chinh. */
static void update_external_power(void) {
    static pm_guard_inputs_t s_in = {
        .vbus_raw = -1, .vbus_src = -1, .chg_stage = -1,
        .chg_enabled = -1, .hiz_otg = -1, .batt_status = -1,
        .dsg = -1,
    };

    s_in.usj = usb_serial_jtag_is_connected();

    periph_charger_status_t cs;
    bool chg_read_ok = periph_charger_status(&cs) == ESP_OK;
    if (chg_read_ok) {
        s_in.chg_ok = true;
        s_in.vbus_raw = cs.raw_status;
        s_in.vbus_src = cs.vbus_src;
        s_in.chg_stage = cs.chg_stage;
        if (cs.ctrl_ok) {
            s_in.chg_enabled = cs.chg_enabled ? 1 : 0;
        }
        if (cs.otg_ok) {
            s_in.hiz_otg = cs.hiz_otg ? 1 : 0;
        }
    }

    int ma = 0;
    s_in.gauge_ok = periph_current_ma(&ma) == ESP_OK;
    if (s_in.gauge_ok) {
        s_in.gauge_ma = ma;
    }
    uint16_t bs = 0;
    if (periph_gauge_battery_status(&bs) == ESP_OK) {
        s_in.batt_status = (int)bs;
        s_in.dsg = (bs & 0x0001u) ? 1 : 0;
    }

    uint32_t legs = 0;
    if (!chg_read_ok) {
        legs |= PM_GUARD_LEG_FAILSAFE;
    }
    if (s_in.usj) {
        legs |= PM_GUARD_LEG_USJ;
    }
    bool chg_disabled = s_in.chg_enabled == 0 || s_in.hiz_otg == 1;
    if (s_in.chg_ok && s_in.chg_stage > 0 && !chg_disabled) {
        legs |= PM_GUARD_LEG_CHG_STAGE;
    }
    if (s_in.vbus_src >= 1 && s_in.vbus_src <= 6) {
        legs |= PM_GUARD_LEG_VBUS_TYPE;
    }
    if (s_in.gauge_ok && s_in.gauge_ma >= -5 &&
        (s_in.dsg == 0 || (s_in.dsg < 0 && s_in.gauge_ma >= 0))) {
        legs |= PM_GUARD_LEG_BATT_QUIET;
    }
    s_in.legs = legs;
    powerman_set_external_power(legs != 0, &s_in);
}

/* GĐ4: lam moi gio + % pin that vao ui_state truoc khi ve trang
 * chinh (thanh trang thai). Doc qua periph (gauge co cache 10 s). */
static void refresh_status_fields(void) {
    if (!periph_format_clock(s_settings.tz_offset_h, s_st.clock_str,
                             sizeof(s_st.clock_str))) {
        /* periph_format_clock da dien "--:--" khi loi */
    }
    /* Ngay cho thanh trang thai: "T6 27/11" (CN = Chu nhat). RTC loi
     * hoac VL thi de rong — ui.c se khong ve. */
    {
        static const char *const k_wday[] = {"CN", "T2", "T3", "T4",
                                             "T5", "T6", "T7"};
        struct tm lt;
        bool vl = false;
        if (periph_local_time(s_settings.tz_offset_h, &lt, &vl) == ESP_OK &&
            !vl) {
            snprintf(s_st.date_str, sizeof(s_st.date_str), "%s %d/%d",
                     k_wday[lt.tm_wday % 7], lt.tm_mday, lt.tm_mon + 1);
        } else {
            s_st.date_str[0] = '\0';
        }
    }
    /* Giu % pin hop le gan nhat khi doc I2C loi thoang qua (y tu FreeInk
     * BatteryMonitor::readPercentageChecked); ui_state_init da dat -1
     * ban dau nen neu chua doc duoc lan nao van hien "Pin --". */
    int pct = -1;
    if (periph_battery(&pct, NULL) == ESP_OK) {
        s_st.battery_pct = pct;
    }
    update_external_power();
    /* GĐ5-C: trang thai BT that tu btui (NimBLE) — powerman chi
     * dung co nay de log moc tu tat; viec tat that do btui_poll. */
    bool real_bt_on = btui_is_on();
    powerman_set_bt_on(real_bt_on);
    if (s_pending_tile.ui_optimistic &&
        s_pending_tile.kind == TILE_TAP_BT) {
        s_st.bt_on = !s_pending_tile.prev_on;
    } else {
        s_st.bt_on = real_bt_on;
    }
    /* Vỏ tab: nạp dữ liệu trạng thái cho các tile home (ui.c thuần C
     * nên main gom sẵn ở đây — cùng mẫu clock/pin ở trên). */
    library_ensure_scanned();
    s_st.book_open = reader_is_open();
    s_st.book_count = library_count();
    s_st.webfile_on = webfile_active();

    if (s_continue_path[0] && path_is_epub(s_continue_path) &&
        !(reader_is_open() && strcmp(reader_path(), s_continue_path) == 0)) {
        char real_ct[LIB_TITLE_MAX];
        if (library_get_book_title(s_continue_path, real_ct, sizeof(real_ct))) {
            snprintf(s_st.continue_title, sizeof(s_st.continue_title), "%.*s",
                     (int)sizeof(s_st.continue_title) - 1, real_ct);
        }
    }

    /* Nap danh sach sach gan day cho tab Doc kieu LeafHome:
     * uu tien lich su mo gan day (loai tru cuon dang o hero),
     * thieu thi dien tiep tu thu vien tren the. */
    memset(s_st.recent, 0, sizeof(s_st.recent));
    memset(s_home_recent_paths, 0, sizeof(s_home_recent_paths));
    int rcnt = 0;
    int hist_n = store_recent_count();
    for (int i = 0; i < hist_n && rcnt < UI_HOME_RECENT_MAX; i++) {
        store_recent_item_t rec;
        if (!store_recent_get(i, &rec) || !rec.path[0]) continue;
        if (s_continue_path[0] && strcmp(rec.path, s_continue_path) == 0) {
            continue;
        }
        const book_entry_t *be = library_find_by_path(rec.path);
        if (!be && s_st.book_count > 0) {
            continue; /* file da bi xoa khoi the */
        }
        snprintf(s_home_recent_paths[rcnt], LIB_PATH_MAX, "%s", rec.path);
        char real_title[LIB_TITLE_MAX];
        if (path_is_epub(rec.path) &&
            library_get_book_title(rec.path, real_title, sizeof(real_title))) {
            snprintf(s_st.recent[rcnt].title,
                     sizeof(s_st.recent[rcnt].title), "%.*s",
                     (int)sizeof(s_st.recent[rcnt].title) - 1, real_title);
        } else if (rec.title[0]) {
            snprintf(s_st.recent[rcnt].title,
                     sizeof(s_st.recent[rcnt].title), "%s", rec.title);
        } else if (be) {
            snprintf(s_st.recent[rcnt].title,
                     sizeof(s_st.recent[rcnt].title), "%.*s",
                     (int)sizeof(s_st.recent[rcnt].title) - 1, be->title);
        } else {
            library_title_from_path(rec.path, s_st.recent[rcnt].title,
                                    sizeof(s_st.recent[rcnt].title));
        }
        s_st.recent[rcnt].pct = rec.pct;
        s_st.recent[rcnt].is_epub = path_is_epub(rec.path);
        s_st.recent[rcnt].valid = true;
        rcnt++;
    }
    for (int j = 0; j < s_st.book_count && rcnt < UI_HOME_RECENT_MAX; j++) {
        const book_entry_t *be = library_book(j);
        if (!be) continue;
        if (s_continue_path[0] && strcmp(be->path, s_continue_path) == 0) {
            continue;
        }
        bool dup = false;
        for (int k = 0; k < rcnt; k++) {
            if (strcmp(s_home_recent_paths[k], be->path) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        snprintf(s_home_recent_paths[rcnt], LIB_PATH_MAX, "%s", be->path);
        char real_title[LIB_TITLE_MAX];
        if (be->is_epub &&
            library_get_book_title(be->path, real_title, sizeof(real_title))) {
            snprintf(s_st.recent[rcnt].title, sizeof(s_st.recent[rcnt].title),
                     "%.*s", (int)sizeof(s_st.recent[rcnt].title) - 1,
                     real_title);
        } else {
            snprintf(s_st.recent[rcnt].title, sizeof(s_st.recent[rcnt].title),
                     "%.*s", (int)sizeof(s_st.recent[rcnt].title) - 1,
                     be->title);
        }
        store_recent_item_t rec;
        s_st.recent[rcnt].pct =
            store_recent_find(be->path, &rec) ? rec.pct : -1;
        s_st.recent[rcnt].is_epub = be->is_epub;
        s_st.recent[rcnt].valid = true;
        rcnt++;
    }
    wifi_mgr_state_t wst = wifi_manager_get_state();
    if (s_pending_tile.ui_optimistic &&
        s_pending_tile.kind == TILE_TAP_WIFI) {
        s_st.wifi_on = !s_pending_tile.prev_on;
        s_st.wifi_ssid[0] = '\0';
        snprintf(s_st.wifi_line, sizeof(s_st.wifi_line), "%s",
                 s_st.wifi_on ? "Đang bật..." : "Đang tắt");
        snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                 "%s", webfile_active() ? "Đang chạy trên SoftAP"
                                        : "Web chép sách");
    } else {
        s_st.wifi_on = (wst != WIFI_MGR_STATE_OFF);
        if (wst == WIFI_MGR_STATE_CONNECTED) {
            const char *ssid = wifi_manager_connected_ssid();
            snprintf(s_st.wifi_ssid, sizeof(s_st.wifi_ssid), "%s", ssid);
            char ip[16] = "?";
            wifi_manager_get_ip(ip, sizeof(ip));
            snprintf(s_st.wifi_line, sizeof(s_st.wifi_line),
                     "%s · %s · %d dBm", ssid[0] ? ssid : "?", ip,
                     wifi_manager_get_rssi());
            if (webfile_active()) {
                snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                         "Đang chạy: http://%s:%d", ip, WEBFILE_PORT);
            } else {
                snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                         "Web chép sách");
            }
        } else if (wst == WIFI_MGR_STATE_CONNECTING) {
            s_st.wifi_ssid[0] = '\0';
            snprintf(s_st.wifi_line, sizeof(s_st.wifi_line),
                     "Đang kết nối...");
            snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                     "Web chép sách");
        } else if (wst == WIFI_MGR_STATE_ON) {
            s_st.wifi_ssid[0] = '\0';
            snprintf(s_st.wifi_line, sizeof(s_st.wifi_line),
                     "Bật · chưa nối");
            snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                     "Web chép sách");
        } else {
            s_st.wifi_ssid[0] = '\0';
            snprintf(s_st.wifi_line, sizeof(s_st.wifi_line), "Đang tắt");
            snprintf(s_st.webfile_line, sizeof(s_st.webfile_line),
                     "%s", webfile_active() ? "Đang chạy trên SoftAP"
                                            : "Web chép sách");
        }
    }
    text_truncate(&vi_regular_14, portal_status_text(), s_st.portal_line,
                  sizeof(s_st.portal_line), 580);
    if (phonelink_is_active()) {
        snprintf(s_st.phone_line, sizeof(s_st.phone_line),
                 "Đang bật: %s", phonelink_ssid());
    } else {
        snprintf(s_st.phone_line, sizeof(s_st.phone_line),
                 "Phát WiFi cho ĐT");
    }
    snprintf(s_st.cloud_line, sizeof(s_st.cloud_line), "%s",
             mirror_status_text());
    /* Tach 1 dong ngan cho hang Tu tat & khoa tren tab Thiet bi. */
    snprintf(s_st.idle_line, sizeof(s_st.idle_line),
             "Màn %u' · Khoá %u' · Ngủ %u' · WiFi %u'",
             s_settings.screen_off_min, s_settings.lock_min,
             s_settings.deep_sleep_min, s_settings.wifi_off_min);
    snprintf(s_st.about_line, sizeof(s_st.about_line), "FW %s · %s",
             FW_VERSION_STR, device_code());
    snprintf(s_st.sleepscr_line, sizeof(s_st.sleepscr_line), "%s",
             sleep_mode_name(s_settings.screensaver_mode));
    if (s_pending_tile.ui_optimistic &&
        s_pending_tile.kind == TILE_TAP_BT) {
        snprintf(s_st.bt_line, sizeof(s_st.bt_line), "%s",
                 s_st.bt_on ? "Đang bật..." : "Đang tắt");
    } else {
        btui_status_line(s_st.bt_line, sizeof(s_st.bt_line));
    }
    snprintf(s_st.kblang_line, sizeof(s_st.kblang_line), "%s",
             keyboard_saved_lang_label());
    snprintf(s_st.tz_line, sizeof(s_st.tz_line), "UTC%+d",
             s_settings.tz_offset_h);
    if (s_settings.ui_theme == UI_THEME_RANDOM) {
        snprintf(s_st.theme_line, sizeof(s_st.theme_line), "Ngẫu nhiên · %s",
                 ui_theme_name(ui_get_theme()));
    } else {
        snprintf(s_st.theme_line, sizeof(s_st.theme_line), "%s",
                 ui_theme_name(s_settings.ui_theme));
    }
}

/* Mike 03/12: "random theme mỗi khi mở máy sau deep sleep". Thức dậy
 * từ deep sleep là khởi động lại, nên bốc ở đây; RTC giữ kiểu lần
 * trước để không bốc trùng hai lần liền. */
static RTC_DATA_ATTR int8_t s_last_theme = -1;

static void apply_ui_theme(void) {
    int th = s_settings.ui_theme;
    if (th == UI_THEME_RANDOM) {
        th = (int)(esp_random() % UI_THEME_COUNT);
        if (th == s_last_theme) th = (th + 1) % UI_THEME_COUNT;
    }
    s_last_theme = (int8_t)th;
    ui_set_theme(th);
    ESP_LOGI(TAG, "giao dien: %s (cai dat %u)", ui_theme_name(th),
             (unsigned)s_settings.ui_theme);
}

/* Diem ve duy nhat theo page: cac trang khung GĐ2 qua ui_render, cac
 * trang GĐ3 do module library/reader ve. */
static void render_current_page(void) {
    switch (s_st.page) {
        case PAGE_LIBRARY:
            library_render(s_fb);
            break;
        case PAGE_READER:
        case PAGE_PANEL: {
            int bm_chap = -1;
            uint32_t bm = 0;
            bool has_bm = reader_is_open() &&
                          store_load_bookmark(reader_path(), &bm_chap, &bm);
            reader_set_bookmark_hint(has_bm, bm_chap, bm);
            if (s_st.page == PAGE_READER) {
                reader_render(s_fb);
            } else {
                reader_render_panel(s_fb, has_bm);
            }
            break;
        }
        case PAGE_EPUB_NOTE:
            library_render_epub_note(s_fb, s_note_valid ? &s_note_book
                                                        : NULL);
            break;
        case PAGE_TOC:
            epub_render_toc(s_fb);
            break;
        case PAGE_COVER:
            epub_render_cover(s_fb);
            break;
        case PAGE_FONT:
            readcfg_render_font(s_fb);
            break;
        case PAGE_TOUCHMAP:
            readcfg_render_touchmap(s_fb);
            break;
        case PAGE_LAYOUT:
            readcfg_render_layout(s_fb);
            break;
        case PAGE_SETTINGS:
            settings_render(s_fb);
            break;
        case PAGE_ABOUT:
            settings_render_about(s_fb);
            break;
        case PAGE_BUTTONS:
            btnui_render(s_fb);
            break;
        case PAGE_TRANSFER:
            transfer_render(s_fb);
            break;
        case PAGE_TRANSFER_USB:
            transfer_render_usb(s_fb);
            break;
        case PAGE_PORTAL:
            portal_render(s_fb);
            break;
        case PAGE_CLOUD:
            mirror_render(s_fb);
            break;
        case PAGE_TTS:
            tts_ui_render(s_fb);
            break;
        case PAGE_DATETIME:
            settings_render_datetime(s_fb);
            break;
        case PAGE_TRANSFER_WIFI:
            transfer_render_wifi(s_fb);
            break;
        case PAGE_TRANSFER_PHONE:
            transfer_render_phone(s_fb);
            break;
        case PAGE_OTA:
            otaupd_render(s_fb);
            break;
        case PAGE_WIFI:
            wifiui_render(s_fb);
            break;
        case PAGE_BLUETOOTH:
            btui_render(s_fb);
            break;
        case PAGE_KEYBOARD:
            keyboard_render(s_fb);
            break;
        default:
            if (s_st.page == PAGE_HOME) {
                refresh_status_fields();
                s_home_wifi_drawn_on = s_st.wifi_on;
                s_home_wifi_drawn_conn =
                    (wifi_manager_get_state() == WIFI_MGR_STATE_CONNECTED) &&
                    !(s_pending_tile.ui_optimistic &&
                      s_pending_tile.kind == TILE_TAP_WIFI);
                s_home_bt_drawn_on = s_st.bt_on;
            }
            ui_render(s_fb, &s_st);
            break;
    }
}

/* Luu vi tri doc hien tai vao NVS + cap nhat tile Doc tiep. Goi sau
 * MOI lan lat trang / nhay trang / doi co chu (dung yeu cau GD3). */
/* The Doc tiep o trang chinh: ten THAT cua sach (reader_title — EPUB lay
 * tu metadata; truoc 01/12 dung ten file nen hien "nha-kim-chi") +
 * dong chuong + %. */
static void sync_continue_from_reader(void) {
    if (!reader_is_open()) {
        return;
    }
    snprintf(s_continue_path, sizeof(s_continue_path), "%s", reader_path());
    snprintf(s_st.continue_title, sizeof(s_st.continue_title), "%s",
             reader_title());
    s_st.continue_pct = reader_percent();
    s_st.continue_author[0] = '\0';
    s_st.continue_sub[0] = '\0';
    if (epub_is_open()) {
        if (epub_author()[0]) {
            snprintf(s_st.continue_author, sizeof(s_st.continue_author), "%s",
                     epub_author());
        }
        if (epub_chapter_count() > 0) {
            snprintf(s_st.continue_sub, sizeof(s_st.continue_sub),
                     "Chương %d / %d", epub_current_chapter() + 1,
                     epub_chapter_count());
        }
    }
}

static void save_position_now(const char *why) {
    if (!reader_is_open()) {
        return;
    }
    store_position_t pos = {
        .valid = true,
        .chap = epub_is_open() ? epub_current_chapter() : -1,
        .offset = reader_page_offset(),
        .font_idx = reader_font_index(),
        .page = reader_page_index() + 1,
        .total = reader_total_pages(),
        .pct = reader_percent(),
    };
    snprintf(pos.path, sizeof(pos.path), "%s", reader_path());
    esp_err_t err = store_save_position(&pos);
    store_recent_update(&pos, reader_title(),
                        epub_is_open() ? epub_author() : "", false);
    ESP_LOGI(TAG, "luu vi tri[%s]: %s", why, esp_err_to_name(err));
    sync_continue_from_reader();
}

/* ------------------------------------------------------------------ */
/* GĐ3-B2: prefs doc sach + font tu do                                 */
/* ------------------------------------------------------------------ */
/* Dong bo prefs tu trang thai chay (vung cham + gach chan) roi ghi
 * NVS. Truong font do cac diem doi font tu cap nhat truoc khi goi. */
static void save_prefs_now(const char *why) {
    for (int i = 0; i < RZ_COUNT; i++) {
        s_prefs.zones[i] = (uint8_t)reader_zone_get((reader_zone_id_t)i);
    }
    s_prefs.zones_valid = true;
    s_prefs.underline = reader_underline();
    s_prefs.weight = (uint8_t)ttf_font_weight();
    /* READER-TYPO: dong bo thong so trinh bay tu reader (chu so huu
     * trang thai chay) vao ban sao prefs truoc khi ghi NVS. */
    {
        reader_layout_t lay;
        reader_layout_get(&lay);
        s_prefs.lay_margin_x = lay.margin_x_idx;
        s_prefs.lay_margin_top = lay.margin_top_idx;
        s_prefs.lay_margin_bot = lay.margin_bot_idx;
        s_prefs.lay_spacing = lay.line_spacing;
        s_prefs.lay_tracking = lay.tracking;
        s_prefs.layout_valid = true;
    }
    esp_err_t err = store_save_reader_prefs(&s_prefs);
    ESP_LOGI(TAG, "luu prefs[%s]: %s", why, esp_err_to_name(err));
}

/* Chon font doc theo prefs: chon thu cong (ten cu the / mac dinh may)
 * hoac tu dong = TTF hop le dau tien trong Fonts. */
static void resolve_reading_font(void) {
    if (!s_prefs.font_auto) {
        if (s_prefs.font_name[0] == '\0') {
            if (ttf_font_active()) {
                ttf_font_select(FONTS_DIR, NULL);
            }
            ESP_LOGI(TAG, "font doc: lua chon thu cong — Mac dinh may");
            return;
        }
        if (ttf_font_active() &&
            strcmp(ttf_font_active_name(), s_prefs.font_name) == 0) {
            return; /* dang dung dung font da chon */
        }
        esp_err_t err = ttf_font_select(FONTS_DIR, s_prefs.font_name);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "font doc: khong dung duoc \"%s\" (%s) — dang "
                          "dung %s",
                     s_prefs.font_name, esp_err_to_name(err),
                     reader_active_font_label());
        }
        return;
    }
    const char *first = ttf_font_first_valid();
    if (first) {
        if (!ttf_font_active() ||
            strcmp(ttf_font_active_name(), first) != 0) {
            ttf_font_select(FONTS_DIR, first);
        }
    } else if (ttf_font_active()) {
        ttf_font_select(FONTS_DIR, NULL);
    }
}

/* Mount SD (neu can) + quet lai Fonts + ap lua chon font. Neu nguon
 * font thuc te doi trong luc sach dang mo -> phan trang lai giu vi
 * tri. Goi o boot va moi lan vao panel doc (cai dat doc). */
static void refresh_fonts_if_possible(void) {
    if (library_ensure_mounted() != ESP_OK) {
        ESP_LOGI(TAG, "font: chua mount duoc SD — bo qua quet Fonts");
        return;
    }
    const char *before = ttf_font_active_name();
    char before_buf[TTF_NAME_MAX];
    snprintf(before_buf, sizeof(before_buf), "%s", before ? before : "");
    ttf_font_scan(FONTS_DIR);
    resolve_reading_font();
    const char *after = ttf_font_active_name();
    bool changed = strcmp(before_buf, after ? after : "") != 0;
    if (changed) {
        ESP_LOGI(TAG, "font doc doi: \"%s\" -> \"%s\"",
                 before_buf[0] ? before_buf : "(mac dinh may)",
                 after ? after : "(mac dinh may)");
        if (reader_is_open()) {
            reader_on_font_changed();
            save_position_now("font tu dong doi");
        }
    }
}

/* ------------------------------------------------------------------ */
/* GĐ4-B: cau hinh nut theo profile — ben hoa tu btnmap                */
/* ------------------------------------------------------------------ */
static void save_buttons_now(const char *why) {
    s_btncfg.profile = btnmap_profile();
    btnmap_custom_export(s_btncfg.map);
    s_btncfg.valid = true;
    /* KEYS2: kem hai ban do phim truoc (blob rieng, khong dung
     * dinh dang bt_map). */
    btnmap_front_export(s_btncfg.front);
    s_btncfg.front_valid = true;
    btnmap_front_out_export(s_btncfg.front_out);
    s_btncfg.front_out_valid = true;
    esp_err_t err = store_save_button_cfg(&s_btncfg);
    ESP_LOGI(TAG, "luu cau hinh nut[%s]: %s", why,
             esp_err_to_name(err));
    btnmap_log_effective(why);
}

/* ------------------------------------------------------------------ */
/* GĐ4: settings he thong + thang idle + man hinh ngu                  */
/* ------------------------------------------------------------------ */
static void on_wifi_event(wifi_mgr_state_t state,
                          wifi_mgr_off_reason_t reason) {
    /* Callback chay trong task cua default event loop: chi ghi co +
     * kich task nen; viec ve lai do vong lap chinh lam (s_wifi_dirty). */
    s_st.wifi_on = state != WIFI_MGR_STATE_OFF;
    s_wifi_last_state = state;
    s_wifi_last_reason = reason;
    s_wifi_dirty = true;
    if (state == WIFI_MGR_STATE_CONNECTED) {
        char ip[16] = "";
        wifi_manager_get_ip(ip, sizeof(ip));
        ESP_LOGI(TAG, "wifi: DA NOI mang \"%s\" IP=%s RSSI=%d dBm — "
                      "kich dong bo gio SNTP",
                 wifi_manager_connected_ssid(), ip,
                 wifi_manager_get_rssi());
        timesync_on_connected();
    } else if (state == WIFI_MGR_STATE_OFF) {
        timesync_on_disconnected();
        /* GĐ5-B: mat WiFi -> may chu chep sach qua web dung theo.
         * 6.18: neu SoftAP dang phat thi su kien STA OFF nay la
         * HIEU UNG PHU cua viec chuyen che do (phonelink ha STA
         * truoc khi len AP) — webfile tren AP phai song tiep. */
        if (webfile_active() && !wifi_manager_ap_is_on()) {
            webfile_stop();
            ESP_LOGI(TAG, "webfile: dung may chu do WiFi tat "
                          "(reason %d)",
                     (int)reason);
        }
        ESP_LOGI(TAG, "wifi: da tat (reason %d)", (int)reason);
    } else {
        ESP_LOGI(TAG, "wifi: dang ket noi...");
    }
}

/* Ap s_settings len cac he con (khong ghi NVS). */
static void apply_settings_to_subsystems(void) {
    powerman_set_settings(&s_settings);
    btui_set_auto_off_min(s_settings.bt_off_min);
    reader_set_full_refresh_every(s_settings.full_refresh);
    if (s_settings.wifi_off_min > 0) {
        wifi_manager_set_idle_timeout_ms(
            (uint32_t)s_settings.wifi_off_min * 60000u);
    } else {
        /* wifi_manager khong co che do "tat han": dung moc toi da
         * 60 phut cua khung lam moc hieu dung; powerman cung khong
         * ep tat khi nguoi dung chon Tat. */
        wifi_manager_set_idle_timeout_ms(WIFI_MANAGER_IDLE_MAX_MS);
    }
}

/* Callback cua settings_ui sau moi thay doi: ben hoa + ap ngay. */
static void on_settings_changed(const char *what) {
    esp_err_t err = store_save_settings(&s_settings);
    ESP_LOGI(TAG, "cai dat doi [%s]: luu NVS %s", what,
             esp_err_to_name(err));
    apply_settings_to_subsystems();
}

static void on_tts_prefs_changed(void) {
    store_save_tts(s_tts_prefs.voice_id, s_tts_prefs.speed_x100,
                   s_tts_prefs.volume, s_tts_prefs.highlight);
    reader_panel_set_tts_speed(s_tts_prefs.speed_x100);
    reader_set_tts_highlight(s_tts_prefs.highlight);
    tts_set_volume(s_tts_prefs.volume);
}

static void present_full(const char *what);
static void stop_tts_reading(bool redraw) {
    if (tts_is_active()) {
        tts_stop();
    }
    reader_set_tts_playing(false);
    if (redraw && s_st.page == PAGE_READER) {
        present_full("TTS: dung doc");
    }
}

static void start_tts_reading(void) {
    if (!reader_is_open()) {
        return;
    }
    const tts_voice_info_t *v = tts_find_voice(s_tts_prefs.voice_id);
    if (!tts_voice_is_installed(v, NULL, 0)) {
        tts_ui_enter(true, "Chưa có file giọng — tải WiFi hoặc chép vào /sdcard/tts/");
        s_st.page = PAGE_TTS;
        present_full("panel -> TTS (chua co giong)");
        return;
    }
    size_t tlen = 0;
    int total_pages = 0;
    const char *text = reader_text_ptr(&tlen);
    const uint32_t *offs = reader_page_offsets_ptr(&total_pages);
    char err_msg[96] = {0};
    esp_err_t err = tts_start_reader(text, tlen, offs, total_pages,
                                     reader_page_index(),
                                     s_tts_prefs.voice_id,
                                     s_tts_prefs.speed_x100,
                                     s_tts_prefs.volume,
                                     err_msg, sizeof(err_msg));
    if (err != ESP_OK) {
        tts_ui_enter(true, err_msg[0] ? err_msg : "Lỗi khởi động TTS");
        s_st.page = PAGE_TTS;
        present_full("panel -> TTS (loi khoi dong)");
        return;
    }
    reader_set_tts_playing(true);
    s_st.page = PAGE_READER;
    present_full("TTS: bat dau doc");
}

/* Hien man hinh ngu theo che do da chon (bia sach / dong ho / anh
 * /Screensavers) va present GC16 toan man — backend tu tat dien
 * panel sau khi refresh hoan tat, hinh ngu o lai tren e-ink. */
static void show_sleep_screen(void) {
    stop_tts_reading(false);
    sleep_render_info_t info = {0};
    sleep_screen_render(s_fb, s_settings.tz_offset_h,
                        s_settings.screensaver_mode, &info);
    esp_err_t err = display_epd_present_full(
        s_fb, info.is_gray_image ? "man hinh ngu (GC16 anh)"
                                 : "man hinh ngu (GC16 dong ho)");
    s_sleep_shown = true;
    ESP_LOGI(TAG, "man hinh ngu: che do=%s thuc_te=%s (present %s) — "
                  "dien panel tat, cho danh thuc",
             sleep_mode_name(s_settings.screensaver_mode),
             sleep_mode_name((uint8_t)info.actual_mode),
             esp_err_to_name(err));
    /* KHONG cat SCR_EN/VOUT o day (Nae 30/11, go P1 cua lan panel-fix).
     * Luc tat man may van thuc: cam ung, phim, pin van doc I2C (SDA =
     * GPIO0 = chan strap boot) va chan LCD van dang day muc. dpReader chi
     * cat hai rail nay sat truoc light sleep, sau khi da deinit LCD, keo
     * chan LCD/SD ve 0 va dung moi handle; khoi phuc ngay khi thuc. Ban
     * P1 cat ngay luc tat man -> nghi la nguyen nhan vu ket bus/download
     * mode 30/11 (BAN-GIAO muc 7.3). */
}

/* Chuan bi + vao ngu sau (powerman_enter_deep_sleep khong quay lai
 * khi thanh cong). */
static void enter_deep_sleep_flow(void) {
    stop_tts_reading(false);
    audio_out_deinit();
    save_position_now("truoc khi ngu sau");
    store_recent_flush();
    if (!s_sleep_shown) {
        show_sleep_screen();
    }
    powerman_enter_deep_sleep();
    /* Chi toi day khi ext1 loi va powerman da huy ngu sau. */
    s_sleep_shown = false;
    ESP_LOGW(TAG, "ngu sau bi huy — ve lai trang hien tai");
    present_full("ngu sau huy: ve trang hien tai");
}

/* Lat 1 trang trong reader (cham hoac nut VOL), do thoi gian chu
 * trinh, luu vi tri, log so lieu toc do lat trang. */
static void reader_turn(int dir, const char *what) {
    int64_t t0 = esp_timer_get_time();
    bool ok = dir > 0 ? reader_next_page() : reader_prev_page();
    bool crossed_chap = false;
    if (!ok && epub_is_open()) {
        crossed_chap = epub_turn_page_across(dir);
        ok = crossed_chap;
    }
    if (!ok) {
        ESP_LOGI(TAG, "LAT TRANG[%s]: da o trang %s cua sach — khong lat",
                 what, dir > 0 ? "cuoi" : "dau");
        return;
    }
    bool full = reader_last_turn_full();
    reader_render(s_fb);
    ui_rect_t area = reader_content_rect();
    esp_err_t perr = full ? display_epd_present_full(s_fb, what)
                          : display_epd_present_text(s_fb, &area, what);
    save_position_now(what);
    int64_t ms = (esp_timer_get_time() - t0) / 1000;
    s_turn_count++;
    s_turn_total_ms += ms;
    ESP_LOGI(TAG, "LAT TRANG%s[%s]: trang %d/%d (%d%%) — chu trinh %lld "
                  "ms, trung binh %lld ms qua %lu lan, che do %s, "
                  "present tra %s",
             crossed_chap ? " (CHUONG MOI)" : "", what,
             reader_page_index() + 1, reader_total_pages(),
             reader_percent(), (long long)ms,
             (long long)(s_turn_total_ms / (int64_t)s_turn_count),
             (unsigned long)s_turn_count,
             full ? "FULL REFRESH" : "update vung",
             esp_err_to_name(perr));
}

/* Mo sach theo duong dan, tu phan loai theo phan mo rong: .epub ->
 * engine EPUB (nap tung chuong), con lai -> reader TXT. Mo TXT thi don
 * trang thai epub cua sach truoc. */
static bool path_is_epub(const char *path) {
    const char *dot = strrchr(path, '.');
    return dot && strcasecmp(dot, ".epub") == 0;
}

static esp_err_t open_book_any(const char *path, const char *title,
                               int start_chap, uint32_t start_offset,
                               int font_idx) {
    stop_tts_reading(false);
    if (path_is_epub(path)) {
        return epub_open(path, start_chap, start_offset, font_idx);
    }
    epub_close();
    return reader_open(path, title, start_offset, font_idx);
}

/* Mo sach tu vi tri da luu (tile Doc tiep). That bai o bat ky buoc
 * nao -> ha xuong trang Thu vien de nguoi dung chon sach khac. */
static void open_continue_or_library(void) {
    store_position_t pos;
    if (!store_load_position(&pos)) {
        ESP_LOGI(TAG, "DOC TIEP: chua co vi tri da luu — mo Thu vien");
        s_st.page = PAGE_LIBRARY;
        library_enter();
        return;
    }
    ESP_LOGI(TAG, "DOC TIEP: khoi phuc %s @ ch=%d off=%lu trang %d/%d font=%s",
             pos.path, pos.chap, (unsigned long)pos.offset, pos.page,
             pos.total, reader_font_name(pos.font_idx));
    if (library_ensure_mounted() != ESP_OK) {
        ESP_LOGW(TAG, "DOC TIEP: khong mount duoc SD — mo Thu vien");
        s_st.page = PAGE_LIBRARY;
        return; /* library_enter khong can: render se bao trang thai the */
    }
    esp_err_t err = open_book_any(pos.path, NULL, pos.chap, pos.offset,
                                  pos.font_idx);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "DOC TIEP: mo sach loi %s — mo Thu vien",
                 esp_err_to_name(err));
        s_st.page = PAGE_LIBRARY;
        library_enter();
        return;
    }
    if (pos.chap < 0 && path_is_epub(pos.path)) {
        save_position_now("chuyen doi vi tri cu");
    }
    ESP_LOGI(TAG, "DOC TIEP: da vao dung sach/trang da luu");
}

/* Hanh dong "vao trang" khi dieu huong bang khung ui (trang chinh ->
 * trang con): chay truoc khi ve lai. */
static void on_page_entered(page_t from) {
    if (s_st.page == PAGE_LIBRARY && from != PAGE_LIBRARY) {
        library_enter(); /* quét lại mỗi lần vào — kiểu Kindle */
    } else if (s_st.page == PAGE_READER && from == PAGE_HOME) {
        open_continue_or_library();
    } else if ((s_st.page == PAGE_FONT || s_st.page == PAGE_TOUCHMAP ||
                s_st.page == PAGE_LAYOUT) &&
               from == PAGE_HOME) {
        /* Mo thang tu tile tab Cai dat: Back ve home, khong ve
         * panel doc/Cai dat nhu luong vao tu trang con. */
        s_sub_return = PAGE_HOME;
    } else if (s_st.page == PAGE_OTA && from == PAGE_HOME) {
        s_ota_from_home = true;
    } else if (s_st.page == PAGE_OTA && from == PAGE_ABOUT) {
        s_ota_from_home = false;
    } else if (s_st.page == PAGE_ABOUT && from == PAGE_HOME) {
        s_about_from_home = true;
    } else if (s_st.page == PAGE_ABOUT && from == PAGE_SETTINGS) {
        s_about_from_home = false;
    } else if (s_st.page == PAGE_SETTINGS && from != PAGE_SETTINGS) {
        settings_enter();
    } else if (s_st.page == PAGE_WIFI && from != PAGE_WIFI) {
        wifiui_enter(); /* nạp lại wifi.txt + tài khoản mỗi lần vào */
    } else if (s_st.page == PAGE_BLUETOOTH && from != PAGE_BLUETOOTH) {
        btui_enter(); /* nạp danh sách đã ghép mỗi lần vào */
    } else if (s_st.page == PAGE_PORTAL && from != PAGE_PORTAL) {
        portal_enter();
    } else if (s_st.page == PAGE_CLOUD && from != PAGE_CLOUD) {
        mirror_enter(); /* nạp state + đếm thùng rác mỗi lần vào */
    }
}

/* ------------------------------------------------------------------ */
/* Ve lai sau khi trang thai doi                                       */
/* ------------------------------------------------------------------ */
static ui_rect_t rect_union(ui_rect_t a, ui_rect_t b) {
    int x = a.x < b.x ? a.x : b.x;
    int y = a.y < b.y ? a.y : b.y;
    int x2 = a.x + a.w > b.x + b.w ? a.x + a.w : b.x + b.w;
    int y2 = a.y + a.h > b.y + b.h ? a.y + a.h : b.y + b.h;
    ui_rect_t r = {x, y, x2 - x, y2 - y};
    return r;
}

/* So sanh state truoc/sau mot tuong tac va ve lai dung muc can thiet.
 * `before` la ban sao state truoc khi xu ly su kien. */
static void present_page(const char *what);
static void present_refresh(const char *what);
static void redraw_after_change(const ui_state_t *before, const char *what) {
    if (s_st.page != before->page) {
        if (s_st.page == PAGE_LIGHT) {
            apply_frontlight("vao trang Den");
        }
        /* Vao sach (vi du tu tile Doc tiep o Home -> PAGE_READER): lam moi
         * toan phan GC16-48 de xoa bong ma UI cu. */
        if (s_st.page == PAGE_READER && before->page != PAGE_READER) {
            present_refresh(what);
            return;
        }
        render_current_page();
        present_page(what);
        return;
    }
    if (s_st.page == PAGE_LIGHT) {
        bool b_changed = s_st.brightness != before->brightness;
        bool w_changed = s_st.warmth != before->warmth;
        if (!b_changed && !w_changed) {
            return;
        }
        if (s_st.brightness > 0) {
            s_light_restore = s_st.brightness;
        }
        apply_frontlight(what);
        render_current_page();
        if (b_changed && w_changed) {
            display_epd_present(s_fb, NULL, what);
        } else {
            ui_rect_t area = ui_light_slider_rect(b_changed ? 0 : 1);
            display_epd_present(s_fb, &area, what);
        }
    }
    /* PAGE_HOME / PAGE_PLACEHOLDER khong co thay doi trong-trang qua
     * duong cham (highlight di chuyen bang nut — xu ly rieng o duoi). */
}

/* ------------------------------------------------------------------ */
/* Cham                                                                */
/* ------------------------------------------------------------------ */
static const char *light_hit_name(light_hit_t hit) {
    switch (hit) {
        case LIGHT_HIT_BACK: return "BACK";
        case LIGHT_HIT_BRIGHT_MINUS: return "SANG -";
        case LIGHT_HIT_BRIGHT_PLUS: return "SANG +";
        case LIGHT_HIT_BRIGHT_TRACK: return "thang SANG";
        case LIGHT_HIT_WARM_MINUS: return "VANG -";
        case LIGHT_HIT_WARM_PLUS: return "VANG +";
        case LIGHT_HIT_WARM_TRACK: return "thang VANG";
        default: return "NONE";
    }
}

/* --- Cham o cac trang GD3 ------------------------------------------- */
/* Ve toan man trang / chuyen tab hien tai: dung GL16-37 da loc pha dao
 * nen (khong nhay den) thay vi GC16-36 hay DU-20 (mat xam/anh bia). */
static void present_page(const char *what) {
    display_epd_present_text(s_fb, NULL, what);
}

static void present_full(const char *what) {
    render_current_page();
    present_page(what);
}

/* Lam moi chong bong ma: ve lai trang hien tai bang waveform 48 khung
 * day du (present_full o tren chi la "ve toan man", dung ban nhanh). */
static void present_refresh(const char *what) {
    render_current_page();
    display_epd_present_full(s_fb, what);
}

/* Chan doan panel 28/11 (lenh 'P'): panel dong bang sau ngu sau —
 * present bao OK (PWR_GOOD + PG + VCOM doc lai deu tot) nhung hinh
 * that khong doi. Trinh tu: power-on -> dump thanh ghi -> power-off
 * giu 5 s xa dien -> power-on -> dump lai -> present DEN, TRANG,
 * roi ve lai trang hien tai. Moi buoc log rieng de doi chieu. */
static void panel_diag_run(void) {
    ESP_LOGI(TAG, "=== DIAG P: BAT DAU ===");
    powerman_notify_activity(false);
    esp_err_t e = panel_power_on();
    ESP_LOGI(TAG, "DIAG P: power-on #1 -> %s", esp_err_to_name(e));
    panel_power_diag_dump("P-truoc");
    e = panel_power_off();
    ESP_LOGI(TAG, "DIAG P: power-off -> %s; giu OFF 5 s de xa dien",
             esp_err_to_name(e));
    vTaskDelay(pdMS_TO_TICKS(5000));
    e = panel_power_on();
    ESP_LOGI(TAG, "DIAG P: power-on #2 -> %s", esp_err_to_name(e));
    panel_power_diag_dump("P-sau");
    fb_clear(s_fb, 0);
    display_epd_present(s_fb, NULL, "DIAG P: DEN");
    vTaskDelay(pdMS_TO_TICKS(2000));
    fb_clear(s_fb, 15);
    display_epd_present(s_fb, NULL, "DIAG P: TRANG");
    vTaskDelay(pdMS_TO_TICKS(2000));
    present_full("DIAG P: ve lai trang hien tai");
    ESP_LOGI(TAG, "=== DIAG P: XONG ===");
}

/* Log muc logic cua toan bo GPIO duong EPD (16 chan stock giu hold,
 * gom ca GPIO37 chua ro chuc nang) — bang chung tinh trang chan tai
 * thoi diem chan doan, doc truc tiep bang gpio_get_level. */
static void log_epd_gpio_levels(const char *label) {
    static const struct {
        gpio_num_t num;
        const char *name;
    } pins[] = {
        {GPIO_NUM_4, "start_pulse"}, {GPIO_NUM_8, "D0"},
        {GPIO_NUM_9, "D1"},          {GPIO_NUM_10, "D2"},
        {GPIO_NUM_11, "D3"},         {GPIO_NUM_12, "D4"},
        {GPIO_NUM_13, "D5"},         {GPIO_NUM_14, "D6"},
        {GPIO_NUM_15, "D7"},         {GPIO_NUM_16, "clock"},
        {GPIO_NUM_17, "leh"},        {GPIO_NUM_18, "XOE"},
        {GPIO_NUM_19, "MODE"},       {GPIO_NUM_35, "stv"},
        {GPIO_NUM_37, "unk37"},      {GPIO_NUM_40, "ckv"},
    };
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        ESP_LOGI(TAG, "DIAG[%s] GPIO%d (%s) = %d", label,
                 (int)pins[i].num, pins[i].name,
                 gpio_get_level(pins[i].num));
    }
}

/* Hoi sinh panel vong 2 (lenh 'Q'): fix8 (expander) chua du — panel
 * van dong bang. Trinh tu: log muc GPIO -> panel_power_diag_recovery
 * (dump Q-A/doc INT, xa dien 300 ms, WAKEUP reset, dump Q-B) ->
 * power-on chuan -> dump Q-C -> log muc GPIO -> present DEN toan
 * man va GIU NGUYEN trang thai do lam moc kiem chung bang mat. */
static void panel_recovery_run(void) {
    ESP_LOGI(TAG, "=== DIAG Q: BAT DAU ===");
    powerman_notify_activity(false);
    log_epd_gpio_levels("Q-truoc");
    esp_err_t e = panel_power_diag_recovery();
    ESP_LOGI(TAG, "DIAG Q: recovery -> %s", esp_err_to_name(e));
    e = panel_power_on();
    ESP_LOGI(TAG, "DIAG Q: power-on -> %s", esp_err_to_name(e));
    panel_power_diag_dump("Q-C");
    log_epd_gpio_levels("Q-sau-on");
    fb_clear(s_fb, 0);
    display_epd_present(s_fb, NULL, "DIAG Q: DEN");
    ESP_LOGI(TAG, "=== DIAG Q: XONG — man hinh phai DEN toan bo ===");
}

static void open_book_entry_common(const book_entry_t *e, const char *why) {
    if (!e) return;
    store_position_t pos;
    bool have = store_load_position(&pos);
    bool same_pos = have && strcmp(pos.path, e->path) == 0;
    store_recent_item_t rec;
    bool same_rec = !same_pos && store_recent_find(e->path, &rec);

    int chap = same_pos ? pos.chap : (same_rec ? rec.chap : 0);
    uint32_t start = same_pos ? pos.offset : (same_rec ? rec.offset : 0);
    int font = same_pos ? pos.font_idx : (same_rec ? rec.font_idx : (have ? pos.font_idx : 0));

    esp_err_t err = open_book_any(e->path, e->title, chap, start, font);
    if (err != ESP_OK) {
        if (e->is_epub) {
            ESP_LOGW(TAG, "mo EPUB \"%s\" loi %s — hien trang thong bao",
                     e->title, esp_err_to_name(err));
            s_note_book = *e;
            s_note_valid = true;
            s_st.page = PAGE_EPUB_NOTE;
            present_full("thong bao EPUB (file loi)");
        } else {
            ESP_LOGW(TAG, "mo sach \"%s\" loi %s", e->title,
                     esp_err_to_name(err));
            present_full("mo sach loi");
        }
        return;
    }
    s_st.page = PAGE_READER;
    save_position_now(why);
    present_refresh(why);
}

static void handle_library_tap(int x, int y) {
    library_action_t act = library_handle_tap(x, y);
    switch (act) {
        case LIB_ACT_BACK:
            s_st.page = PAGE_HOME;
            present_full("thu vien -> trang chinh");
            break;
        case LIB_ACT_OPEN_TXT:
            open_book_entry_common(library_book(library_action_index()),
                                   "mo sach");
            break;
        case LIB_ACT_OPEN_EPUB:
            open_book_entry_common(library_book(library_action_index()),
                                   "mo EPUB");
            break;
        case LIB_ACT_PAGE_CHANGED:
            present_full("danh sach doi trang/highlight");
            break;
        default:
            break;
    }
}

/* Nhay chuong dung chung cho cham canh + giu VOL: EPUB dung bang
 * chuong NCX/nav, TXT dung nhan dien tieu de (du phong +-5%). Thanh
 * cong -> luu vi tri + ve lai trang doc. */
static bool do_chapter_step(int dir, const char *what) {
    int idx;
    if (epub_is_open()) {
        idx = epub_chapter_step(dir);
    } else {
        idx = reader_txt_chapter_step(dir);
    }
    if (idx >= 0) {
        save_position_now(what);
        present_full(what);
        return true;
    }
    ESP_LOGI(TAG, "%s: khong nhay chuong duoc (da o bien)", what);
    return false;
}

static void handle_reader_tap(int x, int y) {
    if (tts_is_active()) {
        ESP_LOGI(TAG, "READER TAP (%d,%d) -> DUNG doc to", x, y);
        stop_tts_reading(true);
        return;
    }
    reader_zone_id_t zid = reader_zone_id_at(x, y);
    reader_touch_action_t act = reader_hit_action(x, y);
    ESP_LOGI(TAG, "READER TAP (%d,%d) -> %s: %s (trang %d/%d)", x, y,
             reader_zone_name(zid), reader_touch_action_name(act),
             reader_page_index() + 1, reader_total_pages());
    switch (act) {
        case TACT_PREV_PAGE:
            reader_turn(-1, "cham vung: trang truoc");
            break;
        case TACT_NEXT_PAGE:
            reader_turn(1, "cham vung: trang sau");
            break;
        case TACT_PANEL:
            /* Vao cai dat doc: quet lai Fonts (quyet dinh 6.6 — chep
             * file vao la dung duoc, khong can khoi dong lai). */
            refresh_fonts_if_possible();
            reader_panel_set_aa(false);
            s_st.page = PAGE_PANEL;
            present_full("mo panel doc");
            break;
        case TACT_PREV_CHAPTER:
            do_chapter_step(-1, "cham canh trai: chuong truoc");
            break;
        case TACT_NEXT_CHAPTER:
            do_chapter_step(1, "cham canh phai: chuong sau");
            break;
        case TACT_BOOKMARK:
            store_save_bookmark(reader_path(),
                                epub_is_open() ? epub_current_chapter() : -1,
                                reader_page_offset());
            render_current_page();
            display_epd_present(s_fb, NULL, "cham vung: danh dau trang");
            break;
        case TACT_FULL_REFRESH:
            present_refresh("cham vung: lam moi toan phan");
            break;
        case TACT_HOME:
            store_recent_flush();
            s_st.page = PAGE_HOME;
            present_refresh("cham vung: ve trang chinh");
            break;
        case TACT_LIGHT:
            s_light_from_reader = true;
            s_st.page = PAGE_LIGHT;
            apply_frontlight("cham vung -> trang Den");
            present_full("cham vung: panel den");
            break;
        case TACT_NONE:
        default:
            ESP_LOGI(TAG, "READER TAP: vung chua gan hanh dong — bo qua");
            break;
    }
}

static void handle_font_tap(int x, int y) {
    readcfg_font_action_t act = readcfg_font_handle_tap(x, y);
    switch (act) {
        case RC_FONT_BACK:
            s_st.page = s_sub_return;
            present_full("trang font -> trang goi");
            break;
        case RC_FONT_PAGE_CHANGED:
            present_full("trang font: doi trang danh sach");
            break;
        case RC_FONT_SELECT: {
            int sel = readcfg_font_selected();
            esp_err_t err;
            if (sel < 0) {
                err = ttf_font_select(FONTS_DIR, NULL);
                if (err == ESP_OK) {
                    s_prefs.font_auto = false;
                    s_prefs.font_name[0] = '\0';
                }
            } else {
                const char *name = ttf_font_name(sel);
                err = name ? ttf_font_select(FONTS_DIR, name)
                           : ESP_ERR_NOT_FOUND;
                if (err == ESP_OK && name) {
                    s_prefs.font_auto = false;
                    snprintf(s_prefs.font_name, sizeof(s_prefs.font_name),
                             "%s", name);
                }
            }
            if (err == ESP_OK) {
                if (reader_is_open()) {
                    stop_tts_reading(false);
                    reader_on_font_changed();
                    save_position_now("doi font");
                }
                save_prefs_now("doi font");
            } else {
                ESP_LOGW(TAG, "doi font loi %s — giu font cu (%s)",
                         esp_err_to_name(err), reader_active_font_label());
            }
            s_st.page = s_sub_return;
            present_full("trang font: da chon");
            break;
        }
        default:
            break;
    }
}

static void handle_touchmap_tap(int x, int y) {
    readcfg_tm_action_t act = readcfg_touchmap_handle_tap(x, y);
    if (act == RC_TM_BACK) {
        s_st.page = s_sub_return;
        present_full("vung cham -> trang goi");
    } else if (act == RC_TM_CHANGED) {
        save_prefs_now("vung cham");
        present_full("vung cham: da doi — ap dung ngay");
    }
}

/* READER-TYPO: trang Trinh bay — readcfg da ap reader_apply_layout
 * (phan trang lai giu offset); main ben hoa prefs + luu lai vi tri
 * (tong so trang da doi theo trinh bay moi). */
static void handle_layout_tap(int x, int y) {
    if (tts_is_active()) {
        stop_tts_reading(false);
    }
    readcfg_layout_action_t act = readcfg_layout_handle_tap(x, y);
    if (act == RC_LAYOUT_BACK) {
        s_st.page = s_sub_return;
        present_full("trinh bay -> trang goi");
    } else if (act == RC_LAYOUT_CHANGED) {
        if (reader_is_open()) {
            save_position_now("doi trinh bay");
        }
        save_prefs_now("trinh bay");
        present_full("trinh bay: da doi — ap dung ngay");
    } else if (act == RC_LAYOUT_FR_CHANGED) {
        s_settings.full_refresh = (uint8_t)reader_full_refresh_every();
        store_save_settings(&s_settings);
        present_full("trinh bay: doi khoang lam moi toan phan");
    }
}

static void handle_panel_tap(int x, int y) {
    bool has_bm = reader_is_open() &&
                  store_load_bookmark(reader_path(), NULL, NULL);
    reader_panel_action_t act = reader_panel_hit(x, y, has_bm);
    ESP_LOGI(TAG, "PANEL TAP (%d,%d) -> action %d", x, y, (int)act);
    switch (act) {
        case PANEL_ACT_HOME:
            store_recent_flush();
            s_st.page = PAGE_HOME;
            present_refresh("panel -> trang chinh");
            break;
        case PANEL_ACT_BOOKMARK_SAVE:
            store_save_bookmark(reader_path(),
                                epub_is_open() ? epub_current_chapter() : -1,
                                reader_page_offset());
            present_full("panel: da luu bookmark");
            break;
        case PANEL_ACT_BOOKMARK_GO: {
            int bm_chap = -1;
            uint32_t bm = 0;
            if (store_load_bookmark(reader_path(), &bm_chap, &bm)) {
                bool jumped = epub_is_open()
                                  ? epub_goto_chapter_offset(
                                        bm_chap >= 0 ? bm_chap : 0, bm)
                                  : reader_goto_offset(bm);
                if (jumped) {
                    save_position_now("toi bookmark");
                }
            }
            s_st.page = PAGE_READER;
            present_full("panel: toi bookmark");
            break;
        }
        case PANEL_ACT_BOOKMARK_DISABLED:
            ESP_LOGI(TAG, "panel: sach nay chua co bookmark — giu panel");
            break;
        case PANEL_ACT_FULL_REFRESH:
            ESP_LOGI(TAG, "panel: FULL REFRESH thu cong theo yeu cau");
            s_st.page = PAGE_READER;
            present_refresh("panel: lam moi toan phan");
            break;
        case PANEL_ACT_FONT: {
            stop_tts_reading(false);
            int idx = reader_panel_font_index();
            if (reader_set_font(idx) == ESP_OK) {
                save_position_now("doi co chu");
            }
            present_full("panel: doi co chu");
            break;
        }
        case PANEL_ACT_TOC:
            epub_toc_enter();
            s_st.page = PAGE_TOC;
            present_full("panel -> muc luc");
            break;
        case PANEL_ACT_TOC_DISABLED:
            ESP_LOGI(TAG, "panel: sach nay khong co muc luc — giu panel");
            break;
        case PANEL_ACT_COVER:
            s_st.page = PAGE_COVER;
            present_full("panel -> bia sach");
            break;
        case PANEL_ACT_COVER_DISABLED:
            ESP_LOGI(TAG, "panel: sach nay khong co anh bia — giu panel");
            break;
        case PANEL_ACT_FONT_PAGE:
            s_sub_return = PAGE_PANEL;
            readcfg_font_enter();
            s_st.page = PAGE_FONT;
            present_full("panel -> trang font");
            break;
        case PANEL_ACT_TOUCHMAP:
            s_sub_return = PAGE_PANEL;
            s_st.page = PAGE_TOUCHMAP;
            present_full("panel -> vung cham");
            break;
        case PANEL_ACT_LAYOUT:
            s_sub_return = PAGE_PANEL;
            s_st.page = PAGE_LAYOUT;
            present_full("panel -> trinh bay");
            break;
        case PANEL_ACT_UNDERLINE:
            reader_set_underline(!reader_underline());
            save_prefs_now("gach chan");
            present_full("panel: doi gach chan");
            break;
        case PANEL_ACT_WEIGHT:
            ttf_font_set_weight((ttf_font_weight() + 1) %
                                (TTF_WEIGHT_MAX + 1));
            if (reader_is_open()) {
                reader_on_font_changed();
            }
            save_prefs_now("do dam");
            present_full("panel: doi do dam");
            break;
        case PANEL_ACT_AA:
            /* "Aa"/"Xong": bat/tat tam cai dat chu, giu thanh cong cu. */
            reader_panel_set_aa(!reader_panel_aa());
            present_full(reader_panel_aa() ? "panel: mo Aa"
                                           : "panel: dong Aa");
            break;
        case PANEL_ACT_TTS:
            if (tts_is_active()) {
                stop_tts_reading(false);
                s_st.page = PAGE_READER;
                present_full("panel: dung doc to");
            } else {
                start_tts_reading();
            }
            break;
        case PANEL_ACT_TTS_SPEED: {
            uint16_t sp = s_tts_prefs.speed_x100 + 10;
            if (sp > TTS_SPEED_MAX_X100) sp = TTS_SPEED_MIN_X100;
            s_tts_prefs.speed_x100 = sp;
            on_tts_prefs_changed();
            present_full("panel: doi toc do doc");
            break;
        }
        case PANEL_ACT_TTS_SETTINGS:
            tts_ui_enter(true, NULL);
            s_st.page = PAGE_TTS;
            present_full("panel -> TTS");
            break;
        case PANEL_ACT_CHAPTER_PREV:
        case PANEL_ACT_CHAPTER_NEXT:
            s_st.page = PAGE_READER;
            if (!do_chapter_step(act == PANEL_ACT_CHAPTER_NEXT ? 1 : -1,
                                 "panel: nhay chuong")) {
                present_full("panel: het chuong — ve trang doc");
            }
            break;
        case PANEL_ACT_TYPO: {
            stop_tts_reading(false);
            /* Nac Le / Gian dong / Gian chu: phan trang lai giu offset,
             * luu prefs + vi tri nhu trang Trinh bay (handle_layout_tap). */
            reader_layout_t lay;
            reader_layout_get(&lay);
            reader_panel_typo_apply(&lay);
            reader_apply_layout(&lay);
            save_position_now("doi trinh bay");
            save_prefs_now("trinh bay");
            present_full("panel: doi trinh bay");
            break;
        }
        case PANEL_ACT_IGNORE:
            break;
        case PANEL_ACT_BACK:
        case PANEL_ACT_NONE:
        default:
            s_st.page = PAGE_READER;
            present_full("dong panel");
            break;
    }
}

static void handle_toc_tap(int x, int y) {
    epub_toc_action_t act = epub_toc_handle_tap(x, y);
    switch (act) {
        case EPUB_TOC_JUMP:
            if (epub_goto_chapter(epub_toc_jump_index())) {
                save_position_now("nhay chuong tu muc luc");
            }
            s_st.page = PAGE_READER;
            present_full("muc luc: nhay chuong");
            break;
        case EPUB_TOC_BACK:
            s_st.page = PAGE_PANEL;
            present_full("muc luc -> panel");
            break;
        case EPUB_TOC_PAGE_CHANGED:
            present_full("muc luc: doi trang danh sach");
            break;
        case EPUB_TOC_NONE:
        default:
            break;
    }
}

static void handle_cover_tap(int x, int y) {
    ESP_LOGI(TAG, "COVER TAP (%d,%d) -> quay lai panel", x, y);
    s_st.page = PAGE_PANEL;
    present_full("bia sach -> panel");
}

/* --- Cham o cac trang GD4 ------------------------------------------- */
static void handle_settings_tap(int x, int y) {
    settings_action_t act = settings_handle_tap(x, y);
    switch (act) {
        case SET_ACT_BACK:
            s_st.page = PAGE_HOME;
            present_full("cai dat -> trang chinh");
            break;
        case SET_ACT_CHANGED:
            present_full("cai dat: da doi");
            break;
        case SET_ACT_OPEN_FONT:
            s_sub_return = PAGE_SETTINGS;
            readcfg_font_enter();
            s_st.page = PAGE_FONT;
            present_full("cai dat -> trang font");
            break;
        case SET_ACT_OPEN_TOUCHMAP:
            s_sub_return = PAGE_SETTINGS;
            s_st.page = PAGE_TOUCHMAP;
            present_full("cai dat -> vung cham");
            break;
        case SET_ACT_OPEN_LAYOUT:
            s_sub_return = PAGE_SETTINGS;
            s_st.page = PAGE_LAYOUT;
            present_full("cai dat -> trinh bay");
            break;
        case SET_ACT_OPEN_BUTTONS:
            s_st.page = PAGE_BUTTONS;
            present_full("cai dat -> nut bam");
            break;
        case SET_ACT_OPEN_TTS:
            tts_ui_enter(false, NULL);
            s_st.page = PAGE_TTS;
            present_full("cai dat -> TTS");
            break;
        case SET_ACT_OPEN_ABOUT:
            s_st.page = PAGE_ABOUT;
            present_full("cai dat -> thong tin may");
            break;
        default:
            break;
    }
}

static void handle_buttons_tap(int x, int y) {
    btnui_action_t act = btnui_handle_tap(x, y);
    switch (act) {
        case BTNUI_ACT_BACK:
            s_st.page = PAGE_SETTINGS;
            present_full("nut bam -> cai dat");
            break;
        case BTNUI_ACT_CHANGED:
            save_buttons_now("trang nut bam");
            present_full("nut bam: da doi — ap dung ngay");
            break;
        case BTNUI_ACT_VIEW:
            present_full("nut bam: chuyen view");
            break;
        default:
            break;
    }
}

/* --- Phien USB MSC (GĐ4-B) ------------------------------------------
 * Bat dau: luu vi tri doc -> dong sach dang mo (EPUB giu FILE* tren
 * the nen phai dong truoc khi unmount) -> library_unmount ->
 * usb_msc_start. Loi o bat ky buoc nao: mount lai the + quet lai
 * Fonts, trang USB hien ly do loi.
 * Ket thuc (host eject / rut cap / stack loi / nguoi dung cham
 * Back hoac nhan nut bat ky): usb_msc_stop -> mount lai the ->
 * quet lai Fonts + thu vien (sach vua chep vao xuat hien ngay). */
static void start_usb_session(void) {
    stop_tts_reading(false);
    if (webfile_active()) {
        webfile_stop();
    }
    transfer_usb_set_error(NULL);
    save_position_now("truoc USB MSC");
    if (reader_is_open()) {
        ESP_LOGI(TAG, "USB MSC: dong sach dang mo truoc khi unmount "
                      "(vi tri da luu, mo lai bang Doc tiep)");
        epub_close();
        reader_close();
    }
    esp_err_t err = library_unmount();
    if (err == ESP_OK) {
        err = usb_msc_start();
    }
    if (err != ESP_OK) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Lỗi bắt đầu: %s",
                 esp_err_to_name(err));
        transfer_usb_set_error(msg);
        ESP_LOGE(TAG, "USB MSC: bat dau phien THAT BAI (%s) — mount "
                      "lai the va quay ve trang thai cu",
                 esp_err_to_name(err));
        if (!usb_msc_active() && !library_is_mounted()) {
            if (library_ensure_mounted() == ESP_OK) {
                refresh_fonts_if_possible();
            }
        }
        s_st.page = PAGE_TRANSFER_USB;
        present_full("truyen file -> USB (loi bat dau)");
        return;
    }
    s_usb_prev_attached = false;
    s_st.page = PAGE_TRANSFER_USB;
    present_full("truyen file -> USB MSC dang chay");
}

static void end_usb_session(const char *why) {
    esp_err_t err = usb_msc_stop();
    ESP_LOGI(TAG, "USB MSC: ket thuc phien (%s) -> %s",
             why, esp_err_to_name(err));
    if (usb_msc_active()) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Chưa thoát được USB (%s) — hãy eject trên máy tính rồi thử lại",
                 esp_err_to_name(err));
        transfer_usb_set_error(msg);
        s_st.page = PAGE_TRANSFER_USB;
        present_full("USB MSC: cho nha phien de thoat");
        return;
    }
    if (library_ensure_mounted() == ESP_OK) {
        /* The da mount lai: ghi vet chan doan cua phien vua roi ra
         * /sdcard/msc-diag.txt TRƯỚC moi viec khac — dump log o
         * usb_msc_stop() co the da bi mat (khong nguoi nghe / chip
         * reset do capture noi lai), file nay la ban doc lai duoc
         * bat cu luc nao. */
        usb_msc_diag_save_to_file();
        refresh_fonts_if_possible();
        library_enter(); /* quét lại: sách vừa chép xuất hiện ngay */
    } else {
        ESP_LOGW(TAG, "USB MSC: mount lai the THAT BAI — thu vien "
                      "rong cho toi lan vao Thu vien tiep theo; vet "
                      "MSC van con trong RTC RAM, doc bang lenh 'D' "
                      "qua serial");
    }
    s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
    present_full("USB MSC ket thuc -> trang chinh");
}

static void handle_transfer_tap(int x, int y) {
    transfer_action_t act = transfer_handle_tap(x, y);
    switch (act) {
        case TR_ACT_BACK:
            s_st.page = PAGE_HOME;
            present_full("truyen file -> trang chinh");
            break;
        case TR_ACT_OPEN_USB:
            start_usb_session();
            break;
        case TR_ACT_OPEN_WIFI:
            s_st.page = PAGE_TRANSFER_WIFI;
            present_full("truyen file -> truyen qua WiFi");
            break;
        case TR_ACT_OPEN_PORTAL:
            portal_enter();
            s_st.page = PAGE_PORTAL;
            present_full("truyen file -> Portal day sach");
            break;
        case TR_ACT_OPEN_PHONE:
            s_st.page = PAGE_TRANSFER_PHONE;
            present_full("truyen file -> ket noi dien thoai");
            break;
        case TR_ACT_OPEN_CLOUD:
            mirror_enter();
            s_st.page = PAGE_CLOUD;
            present_full("truyen file -> Dong bo Cloud");
            break;
        default:
            break;
    }
}

static void handle_transfer_sub_tap(int x, int y) {
    if (s_st.page == PAGE_TRANSFER_PHONE) {
        transfer_action_t act = transfer_phone_handle_tap(x, y);
        if (act == TR_ACT_SUB_BACK) {
            /* Chi roi trang — phien AP van chay (trang Truyen file
             * hien trang thai dang bat o hang Dien thoai). */
            s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
            present_full("ket noi dien thoai -> trang chinh");
        } else if (act == TR_ACT_PHONE_TOGGLE) {
            if (phonelink_is_active()) {
                transfer_phone_set_note(NULL, NULL);
                phonelink_stop();
            } else {
                /* Lane SoftAP-crash (28/11): bat AP trong luc sach
                 * lon dang mo lam driver WiFi cap phat eb that bai
                 * (alloc eb len=752 type=4 fail) roi crash Guru
                 * Meditation — tai lap 2/2, chi xay ra khi sach da
                 * mo trong phien boot (sang 28/11 the chua co sach
                 * thi bat duoc). Heap noi sau khi mo sach lon do
                 * duoc free=92215 nhung largest block chi 31744 —
                 * duong phat AP la dot cap phat RAM noi lon nhat
                 * cua he thong (esp_wifi_init + esp_wifi_start).
                 * Chua AP: luu vi tri + DONG SACH dang mo (cung
                 * mau start_usb_session) de tra phien ve trang
                 * thai sach chua mo — vi tri da luu trong store
                 * sau moi lan lat trang, mo lai bang Doc tiep ve
                 * dung trang. Trang Dien thoai hien ghi chu noi ro
                 * sach da dong. */
                save_position_now("truoc SoftAP");
                ESP_LOGI(TAG, "SoftAP: heap noi truoc khi dong sach: "
                              "free=%u largest=%u",
                         (unsigned)heap_caps_get_free_size(
                             MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_largest_free_block(
                             MALLOC_CAP_INTERNAL));
                bool closed_book = false;
                if (reader_is_open()) {
                    ESP_LOGI(TAG, "SoftAP: dong sach dang mo de giai "
                                  "phong bo nho truoc khi phat AP "
                                  "(vi tri da luu, mo lai bang Doc "
                                  "tiep)");
                    epub_close();
                    reader_close();
                    closed_book = true;
                    ESP_LOGI(TAG, "SoftAP: heap noi sau khi dong "
                                  "sach: free=%u largest=%u",
                             (unsigned)heap_caps_get_free_size(
                                 MALLOC_CAP_INTERNAL),
                             (unsigned)heap_caps_get_largest_free_block(
                                 MALLOC_CAP_INTERNAL));
                }
                transfer_phone_set_note(NULL, NULL);
                esp_err_t err = phonelink_start();
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "phonelink: bat phien loi %s — %s",
                             esp_err_to_name(err),
                             phonelink_last_error());
                } else if (closed_book) {
                    transfer_phone_set_note(
                        "Đã đóng sách đang đọc để giải phóng bộ nhớ cho kết "
                        "nối. Mở lại sách sẽ về đúng trang đã lưu.",
                        NULL);
                }
            }
            present_full("ket noi dien thoai: doi trang thai phien");
        }
        return;
    }
    if (s_st.page == PAGE_TRANSFER_WIFI) {
        transfer_action_t act = transfer_wifi_handle_tap(x, y);
        if (act == TR_ACT_SUB_BACK) {
            s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
            present_full("truyen qua WiFi -> trang chinh");
        } else if (act == TR_ACT_WIFI_TOGGLE) {
            if (webfile_active()) {
                webfile_stop();
            } else {
                esp_err_t err = webfile_start();
                if (err != ESP_OK) {
                    ESP_LOGW(TAG, "webfile: bat may chu loi %s — %s",
                             esp_err_to_name(err), webfile_last_error());
                }
            }
            present_full("truyen qua WiFi: doi trang thai may chu");
        }
        return;
    }
    if (s_st.page == PAGE_TRANSFER_USB) {
        transfer_action_t act = transfer_usb_handle_tap(x, y);
        if (act == TR_ACT_USB_END) {
            if (usb_msc_active()) {
                end_usb_session("nguoi dung cham Back");
            } else {
                s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
                present_full("USB -> trang chinh");
            }
        }
        return;
    }
}

/* GĐ5-D: trang Portal day sach (portal_client). */
static void handle_portal_tap(int x, int y) {
    portal_action_t act = portal_handle_tap(x, y);
    switch (act) {
        case PORTAL_ACT_BACK:
            s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
            present_full("Portal -> trang chinh");
            break;
        case PORTAL_ACT_CHANGED:
            present_full("Portal: trang thai doi");
            break;
        default:
            break;
    }
}

/* GĐ5-E: trang Đồng bộ Cloud (mirror). */
static void handle_cloud_tap(int x, int y) {
    cloud_action_t act = mirror_handle_tap(x, y);
    switch (act) {
        case CLOUD_ACT_BACK:
            s_st.page = PAGE_HOME;  /* vo tab: ve tab Truyen sach */
            present_full("Cloud -> trang chinh");
            break;
        case CLOUD_ACT_CHANGED:
            present_full("Cloud: trang thai doi");
            break;
        default:
            break;
    }
}

static void handle_wifi_tap(int x, int y) {
    wifiui_action_t act = wifiui_handle_tap(x, y);
    switch (act) {
        case WIFIUI_ACT_BACK:
            s_st.page = PAGE_HOME;
            present_full("WiFi -> trang chinh");
            break;
        case WIFIUI_ACT_CHANGED:
            present_full("WiFi: trang thai doi");
            break;
        case WIFIUI_ACT_OPEN_KB:
            s_st.page = PAGE_KEYBOARD;
            present_full("WiFi -> ban phim cham");
            break;
        default:
            break;
    }
}

/* GĐ5-C: trang Bluetooth — ghep doi/ket noi BLE qua btui. */
static void handle_bt_tap(int x, int y) {
    btui_action_t act = btui_handle_tap(x, y);
    switch (act) {
        case BTUI_ACT_BACK:
            s_st.page = PAGE_HOME;
            present_full("Bluetooth -> trang chinh");
            break;
        case BTUI_ACT_CHANGED:
            present_full("Bluetooth: trang thai doi");
            break;
        case BTUI_ACT_OPEN_KB:
            s_st.page = PAGE_KEYBOARD;
            present_full("Bluetooth -> ban phim so passkey");
            break;
        default:
            break;
    }
}

/* GĐ5-C: trang ban phim cham dung chung. Dong ban phim -> ve trang
 * quay ve ma keyboard da ghi (return_page); callback mo tiep ban
 * phim moi (chain username -> password) thi KB_ACT_FULL va o lai. */
static void handle_keyboard_tap(int x, int y) {
    kb_action_t act = keyboard_handle_tap(x, y);
    switch (act) {
        case KB_ACT_FIELD: {
            int64_t t0 = esp_timer_get_time();
            keyboard_render_field(s_fb);
            int64_t t1 = esp_timer_get_time();
            ui_rect_t area = keyboard_field_rect();
            display_epd_present_fast(s_fb, &area, "ban phim: truong nhap doi");
            ESP_LOGI(TAG, "kb: ve o nhap render=%lld ms, tong=%lld ms",
                     (long long)((t1 - t0) / 1000),
                     (long long)((esp_timer_get_time() - t0) / 1000));
            break;
        }
        case KB_ACT_FULL:
            present_full("ban phim: ve lai toan trang");
            break;
        case KB_ACT_CLOSED:
            s_st.page = keyboard_return_page();
            present_full("ban phim dong -> trang quay ve");
            break;
        default:
            break;
    }
}

static home_act_t expected_action_for_pending(pending_tile_kind_t k) {
    switch (k) {
        case TILE_TAP_WIFI:  return HOME_ACT_TILE_WIFI;
        case TILE_TAP_BT:    return HOME_ACT_TILE_BT;
        case TILE_TAP_LIGHT: return HOME_ACT_TILE_LIGHT;
        default:             return HOME_ACT_NONE;
    }
}

static page_t settings_page_for_pending(pending_tile_kind_t k) {
    switch (k) {
        case TILE_TAP_WIFI:  return PAGE_WIFI;
        case TILE_TAP_BT:    return PAGE_BLUETOOTH;
        case TILE_TAP_LIGHT: return PAGE_LIGHT;
        default:             return PAGE_HOME;
    }
}

static void commit_pending_tile(void) {
    pending_tile_t p = s_pending_tile;
    if (p.kind == TILE_TAP_NONE) {
        return;
    }
    s_pending_tile.kind = TILE_TAP_NONE;
    s_pending_tile.ui_optimistic = false;

    if (p.kind == TILE_TAP_LIGHT) {
        /* Den da ap PWM ngay o cham dau tien; het cua so dup chi can chot. */
        return;
    }
    if (p.kind == TILE_TAP_WIFI) {
        bool want_on = !p.prev_on;
        if (want_on) {
            if (phonelink_is_active()) {
                ESP_LOGI(TAG, "tile WiFi: tat che do dien thoai truoc khi "
                              "bat WiFi nha");
                phonelink_stop();
            }
            if (library_is_mounted()) {
                wifi_manager_load_networks_file(LIB_MOUNT_POINT "/wifi.txt");
            }
            esp_err_t err = wifi_manager_power_on();
            if (err == ESP_OK && wifi_manager_network_count() > 0) {
                (void)wifi_manager_connect();
            }
            ESP_LOGI(TAG, "tile WiFi: xac nhan BAT -> %s (%d mang)",
                     esp_err_to_name(err), wifi_manager_network_count());
        } else {
            wifi_manager_disconnect();
            ESP_LOGI(TAG, "tile WiFi: xac nhan TAT");
        }
        bool real_on = wifi_manager_get_state() != WIFI_MGR_STATE_OFF;
        if (s_st.page == PAGE_HOME && real_on != s_home_wifi_drawn_on) {
            present_full("tile WiFi: dong bo trang thai that");
        }
        return;
    }
    if (p.kind == TILE_TAP_BT) {
        bool want_on = !p.prev_on;
        esp_err_t err = btui_set_enabled(want_on);
        ESP_LOGI(TAG, "tile Bluetooth: xac nhan %s -> %s",
                 want_on ? "BAT" : "TAT", esp_err_to_name(err));
        if (s_st.page == PAGE_HOME && btui_is_on() != s_home_bt_drawn_on) {
            present_full("tile Bluetooth: dong bo trang thai that");
        }
    }
}

static void commit_pending_tile_if_expired(uint32_t now_ms) {
    if (s_pending_tile.kind == TILE_TAP_NONE) {
        return;
    }
    if ((uint32_t)(now_ms - s_pending_tile.first_tap_ms) >
        (uint32_t)HOME_TILE_DOUBLE_TAP_MS) {
        commit_pending_tile();
    }
}

static void revert_pending_tile(void) {
    pending_tile_t p = s_pending_tile;
    s_pending_tile.kind = TILE_TAP_NONE;
    s_pending_tile.ui_optimistic = false;
    if (p.kind == TILE_TAP_LIGHT) {
        s_st.brightness = p.prev_brightness;
        s_light_restore = p.prev_restore;
        apply_frontlight("tile Den dup: hoan lai trang thai cu");
    }
}

static void start_tile_toggle(home_act_t act, uint32_t tap_ms) {
    if (act == HOME_ACT_TILE_LIGHT) {
        int prev_b = s_st.brightness;
        int prev_r = s_light_restore;
        if (s_st.brightness > 0) {
            s_light_restore = s_st.brightness;
            s_st.brightness = 0;
        } else {
            s_st.brightness = s_light_restore > 0 ? s_light_restore : 14;
        }
        apply_frontlight(s_st.brightness > 0 ? "tile Den: bat"
                                             : "tile Den: tat");
        s_pending_tile = (pending_tile_t){
            .kind = TILE_TAP_LIGHT,
            .first_tap_ms = tap_ms,
            .prev_brightness = prev_b,
            .prev_restore = prev_r,
            .ui_optimistic = false,
        };
        render_current_page();
        present_page(s_st.brightness > 0 ? "tile Den: bat" : "tile Den: tat");
        return;
    }
    if (act == HOME_ACT_TILE_WIFI) {
        bool prev_on = wifi_manager_get_state() != WIFI_MGR_STATE_OFF;
        s_pending_tile = (pending_tile_t){
            .kind = TILE_TAP_WIFI,
            .first_tap_ms = tap_ms,
            .prev_on = prev_on,
            .ui_optimistic = true,
        };
        render_current_page();
        present_page(prev_on ? "tile WiFi: tat" : "tile WiFi: bat");
        return;
    }
    if (act == HOME_ACT_TILE_BT) {
        bool prev_on = btui_is_on();
        s_pending_tile = (pending_tile_t){
            .kind = TILE_TAP_BT,
            .first_tap_ms = tap_ms,
            .prev_on = prev_on,
            .ui_optimistic = true,
        };
        render_current_page();
        present_page(prev_on ? "tile BT: tat" : "tile BT: bat");
    }
}

static void handle_tts_tap(int x, int y) {
    tts_ui_action_t act = tts_ui_handle_tap(x, y);
    switch (act) {
        case TTS_UI_BACK:
            if (tts_is_active() && !reader_is_open()) {
                stop_tts_reading(false);
            }
            s_st.page = tts_ui_from_reader() ? PAGE_PANEL : PAGE_SETTINGS;
            present_full("TTS -> quay lai");
            break;
        case TTS_UI_CHANGED:
            present_full("TTS: cap nhat");
            break;
        case TTS_UI_START_READ:
            start_tts_reading();
            break;
        case TTS_UI_TOGGLE_SAMPLE:
            if (tts_is_active()) {
                stop_tts_reading(false);
                present_full("TTS: dung nghe thu");
            } else {
                char err_msg[96] = {0};
                esp_err_t err = tts_start_sample(
                    s_tts_prefs.voice_id, s_tts_prefs.speed_x100,
                    s_tts_prefs.volume, err_msg, sizeof(err_msg));
                if (err != ESP_OK) {
                    tts_ui_set_note(err_msg[0] ? err_msg : "Lỗi nghe thử");
                }
                present_full("TTS: nghe thu");
            }
            break;
        case TTS_UI_DOWNLOAD:
            (void)tts_dl_start(tts_find_voice(s_tts_prefs.voice_id));
            present_full("TTS: bat dau tai giong");
            break;
        case TTS_UI_OPEN_WIFI:
            wifiui_enter();
            s_st.page = PAGE_WIFI;
            present_full("TTS -> WiFi");
            break;
        default:
            break;
    }
}

static void handle_tap_dispatch(int x, int y, uint32_t tap_ms) {
    if (s_st.page != PAGE_HOME && s_pending_tile.kind != TILE_TAP_NONE) {
        commit_pending_tile();
    }
    /* Cac trang GD3 xu ly rieng truoc khung ui. */
    if (s_st.page == PAGE_KEYBOARD) {
        handle_keyboard_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_BLUETOOTH) {
        handle_bt_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_LIBRARY) {
        handle_library_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_READER) {
        handle_reader_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_PANEL) {
        handle_panel_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_TOC) {
        handle_toc_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_COVER) {
        handle_cover_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_FONT) {
        handle_font_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_TOUCHMAP) {
        handle_touchmap_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_LAYOUT) {
        handle_layout_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_SETTINGS) {
        handle_settings_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_BUTTONS) {
        handle_buttons_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_ABOUT) {
        settings_about_action_t act = settings_about_handle_tap(x, y);
        if (act == SET_ABOUT_BACK) {
            s_st.page = s_about_from_home ? PAGE_HOME : PAGE_SETTINGS;
            present_full("thong tin may -> quay lai");
        } else if (act == SET_ABOUT_OPEN_OTA) {
            s_st.page = PAGE_OTA;
            present_full("thong tin may -> cap nhat firmware");
        }
        return;
    }
    if (s_st.page == PAGE_OTA) {
        ota_action_t act = otaupd_handle_tap(x, y);
        switch (act) {
            case OTA_ACT_BACK:
                s_st.page = s_ota_from_home ? PAGE_HOME : PAGE_ABOUT;
                present_full("cap nhat firmware -> quay lai");
                break;
            case OTA_ACT_CHECK: {
                esp_err_t err = otaupd_start_check();
                ESP_LOGI(TAG, "OTA: nguoi dung bam Kiem tra -> %s",
                         esp_err_to_name(err));
                present_full("OTA: bat dau kiem tra");
                break;
            }
            case OTA_ACT_UPDATE: {
                esp_err_t err = otaupd_start_update();
                ESP_LOGI(TAG, "OTA: nguoi dung XAC NHAN cap nhat -> %s",
                         esp_err_to_name(err));
                present_full("OTA: bat dau tai ban moi");
                break;
            }
            default:
                break;
        }
        return;
    }
    if (s_st.page == PAGE_WIFI) {
        handle_wifi_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_TRANSFER) {
        handle_transfer_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_TRANSFER_USB ||
        s_st.page == PAGE_TRANSFER_WIFI ||
        s_st.page == PAGE_TRANSFER_PHONE) {
        handle_transfer_sub_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_PORTAL) {
        handle_portal_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_CLOUD) {
        handle_cloud_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_TTS) {
        handle_tts_tap(x, y);
        return;
    }
    if (s_st.page == PAGE_DATETIME) {
        settings_dt_action_t act = settings_datetime_handle_tap(x, y);
        if (act == SET_DT_BACK) {
            s_st.page = PAGE_HOME;
            present_full("ngay gio -> trang chinh");
        } else if (act == SET_DT_CHANGED) {
            present_full("ngay gio: doi mui gio");
        } else if (act == SET_DT_SYNC_NOW) {
            present_full("ngay gio: dong bo SNTP");
        }
        return;
    }
    /* Trang Đèn mở TỪ trang đọc (hành động vùng chạm): Back quay về
     * trang đọc, không về trang chính như luồng ui thường. */
    if (s_st.page == PAGE_LIGHT && s_light_from_reader &&
        ui_rect_contains(ui_back_rect(), x, y)) {
        s_light_from_reader = false;
        s_st.page = PAGE_READER;
        present_full("trang Den -> lai trang doc");
        return;
    }
    if (s_st.page == PAGE_EPUB_NOTE) {
        ESP_LOGI(TAG, "TAP (%d,%d) -> EPUB note: quay ve Thu vien", x, y);
        s_st.page = PAGE_LIBRARY;
        library_enter();
        present_full("EPUB note -> thu vien");
        return;
    }
    /* Log hit truoc khi xu ly de doi chieu voi hit-map. */
    if (s_st.page == PAGE_HOME) {
        int tt = ui_home_hit_tab(x, y);
        int ti = tt < 0 ? ui_home_hit_tile(s_st.active_tab, x, y) : -1;
        ESP_LOGI(TAG, "TAP (%d,%d) -> home tab %d: %s", x, y,
                 s_st.active_tab,
                 tt >= 0 ? "(dai tab)"
                         : (ti >= 0 ? ui_home_tile_label(s_st.active_tab,
                                                         ti)
                                    : "(khong trung)"));
    } else if (s_st.page == PAGE_LIGHT) {
        ESP_LOGI(TAG, "TAP (%d,%d) -> trang Den: %s", x, y,
                 light_hit_name(ui_light_hit(x, y)));
    } else {
        bool back = ui_rect_contains(ui_back_rect(), x, y);
        ESP_LOGI(TAG, "TAP (%d,%d) -> placeholder %s: %s", x, y,
                 ui_tile_label(s_st.placeholder_tile),
                 back ? "BACK" : "(khong trung)");
    }
    if (s_st.page == PAGE_HOME && s_pending_tile.kind != TILE_TAP_NONE) {
        ui_state_t probe = s_st;
        probe.home_action = HOME_ACT_NONE;
        (void)ui_handle_tap(&probe, x, y);
        uint32_t dt = (uint32_t)(tap_ms - s_pending_tile.first_tap_ms);
        if (dt <= (uint32_t)HOME_TILE_DOUBLE_TAP_MS &&
            probe.home_action == expected_action_for_pending(s_pending_tile.kind)) {
            page_t dest = settings_page_for_pending(s_pending_tile.kind);
            ESP_LOGI(TAG, "CHAM DUP tile (dt=%lu ms <= %d ms): hoan lai "
                          "bat/tat -> mo trang %d",
                     (unsigned long)dt, HOME_TILE_DOUBLE_TAP_MS, (int)dest);
            revert_pending_tile();
            ui_state_t before = s_st;
            s_st.origin_tab = s_st.active_tab;
            s_st.page = dest;
            on_page_entered(before.page);
            redraw_after_change(&before, "cham dup tile");
            return;
        }
        /* Cham thu 2 khong thuoc cua so dup hoac khac tile -> chot cham 1
         * truoc khi xu ly cham moi. */
        commit_pending_tile();
    }
    ui_state_t before = s_st;
    bool changed = ui_handle_tap(&s_st, x, y);
    ESP_LOGI(TAG, "tap xu ly: changed=%d page %d->%d sang=%d vang=%d",
             changed, before.page, s_st.page, s_st.brightness, s_st.warmth);
    /* Hanh dong dac biet cua vo tab (ui.c chi dat co, main thuc thi):
     * xu ly ngay tai day va ket thuc, khong di qua redraw_after_change. */
    if (s_st.home_action != HOME_ACT_NONE) {
        home_act_t act = s_st.home_action;
        s_st.home_action = HOME_ACT_NONE;
        if (act == HOME_ACT_TAB_SWITCHED) {
            home_apply_tab_switch("cham dai tab");
        } else if (act == HOME_ACT_USB_SESSION) {
            start_usb_session();
        } else if (act == HOME_ACT_BRIGHT_UP ||
                   act == HOME_ACT_BRIGHT_DOWN) {
            int nb = s_st.brightness +
                     (act == HOME_ACT_BRIGHT_UP ? 1 : -1);
            if (nb < 0) nb = 0;
            if (nb > UI_LEVEL_MAX) nb = UI_LEVEL_MAX;
            s_st.brightness = nb;
            if (nb > 0) {
                s_light_restore = nb;
            }
            apply_frontlight("tile Den nhanh tren tab Thiet bi");
            render_current_page();
            ui_rect_t area = ui_home_lightbar_rect();
            display_epd_present(s_fb, &area, "tile Den nhanh");
        } else if (act == HOME_ACT_TILE_WIFI ||
                   act == HOME_ACT_TILE_BT ||
                   act == HOME_ACT_TILE_LIGHT) {
            start_tile_toggle(act, tap_ms);
        } else if (act == HOME_ACT_OPEN_RECENT) {
            int ri = s_st.home_recent_idx;
            s_st.home_recent_idx = -1;
            if (ri >= 0 && ri < UI_HOME_RECENT_MAX &&
                s_home_recent_paths[ri][0]) {
                const book_entry_t *be =
                    library_find_by_path(s_home_recent_paths[ri]);
                book_entry_t tmp;
                if (!be) {
                    memset(&tmp, 0, sizeof(tmp));
                    snprintf(tmp.path, sizeof(tmp.path), "%s",
                             s_home_recent_paths[ri]);
                    snprintf(tmp.title, sizeof(tmp.title), "%s",
                             s_st.recent[ri].title);
                    tmp.is_epub = s_st.recent[ri].is_epub;
                    be = &tmp;
                }
                open_book_entry_common(be, "mo sach gan day");
            }
        } else if (act == HOME_ACT_CYCLE_SLEEPSCR) {
            s_settings.screensaver_mode =
                (uint8_t)((s_settings.screensaver_mode + 1) %
                          STORE_SCREENSAVER_COUNT);
            on_settings_changed("Man hinh ngu");
            render_current_page();
            present_page("cai dat: man hinh ngu");
        } else if (act == HOME_ACT_CYCLE_THEME) {
            s_settings.ui_theme =
                (uint8_t)((s_settings.ui_theme + 1) % (UI_THEME_RANDOM + 1));
            apply_ui_theme();
            on_settings_changed("Giao dien");
            render_current_page();
            present_full("cai dat: giao dien");
        } else if (act == HOME_ACT_CYCLE_KBLANG) {
            keyboard_cycle_saved_lang();
            render_current_page();
            present_page("cai dat: kieu go ban phim");
        }
        return;
    }
    if (changed) {
        if (s_st.page != before.page) {
            on_page_entered(before.page);
        }
        redraw_after_change(&before, "tap");
    }
}

static void handle_tap_at(int x, int y, uint32_t tap_ms) {
    if (x < 0 || x >= FB_W || y < 0 || y >= FB_H) {
        ESP_LOGW(TAG, "TAP (%d,%d): NGOAI vung UI %dx%d — bo qua", x, y,
                 FB_W, FB_H);
        return;
    }
    page_t entry_page = s_st.page;
    handle_tap_dispatch(x, y, tap_ms);
    if (s_st.page != entry_page) {
        /* Chi bo su kien cham ton dong tu trang cu (<= 150 ms sau cham
         * mo trang), giu cham moi nguoi dung vua nhan khi trang dang ve. */
        ft6336u_flush_events_before(tap_ms + 150u);
    }
}

/* ------------------------------------------------------------------ */
/* Phim cam ung MAT TRUOC — dai kinh duoi man hinh (FT6336U)          */
/* Tam kinh cam ung dai hon vung hien thi 684x1216: duoi man hinh    */
/* con mot dai chua 3 phim TRAI / GIUA / PHAI. Toa do tho cua        */
/* controller tra thang he UI (diem trong man hinh da chung minh     */
/* 1:1 tren may that) nen dai phim bat dau dung tai y = FB_H.        */
/* So do doi chieu (dpReader tren cung dong may, he toa do cua ho    */
/* lech cua minh — xem LANE-REPORT lane-front-keys): tam giua dai    */
/* do duoc y ≈ 1500, rieng board metalio47 y ∈ [1570,1630]; cua so  */
/* duoi mo RONG co chu dich va moi cham duoi man hinh deu log rieng  */
/* de lan an that dau tien cua Mike hieu chuan lai cac hang so nay.  */
/* ------------------------------------------------------------------ */
#define FRONT_KEY_Y_MIN FB_H   /* 1216: ngay duoi mep man hinh */
#define FRONT_KEY_Y_MAX 1750   /* tran dai phim (do duoc toi 1630) */
#define FRONT_KEY_X_SPLIT1 150 /* L | M — hieu chuan may that 30/11: \
                                * tam 3 phim o x tho ~100/200/300 (dai \
                                * kinh dung truc rieng, khong phai \
                                * 0..684 cua vung hien thi) */
#define FRONT_KEY_X_SPLIT2 250 /* M | R — xem tren */
/* Xac nhan nhan: ngon tay phai giu dung phim >= 12 ms moi day canh
 * nhan (so lieu loc cua dpReader tren cung phan cung: press/release
 * confirm >= 12 ms; duong nut cung cua minh khang rung 10 ms cung
 * mot bac). Chong cham gia 1 nhip poll bien thanh lenh Back/Home. */
#define FRONT_KEY_CONFIRM_MS 12

static uint32_t front_now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* Nut dang duoc giu tu dai phim (INPUT_BTN_FRONT_*), -1 = khong co.
 * Canh DOWN (sau xac nhan) day pressed=true vao classifier, canh UP
 * day tha — phim mat truoc di dung duong su kien nhu nut cung. */
static int s_front_touch_btn = -1;
/* Ung vien dang cho xac nhan + moc bat dau cham. */
static int s_front_cand_btn = -1;
static uint32_t s_front_cand_since_ms;

/* Diem (x,y) tho -> nut mat truoc, hoac -1 neu khong thuoc dai phim. */
static int front_key_at(int x, int y) {
    if (y < FRONT_KEY_Y_MIN || y > FRONT_KEY_Y_MAX ||
        x < 0 || x >= FB_W) {
        return -1;
    }
    if (x < FRONT_KEY_X_SPLIT1) {
        return INPUT_BTN_FRONT_L;
    }
    if (x < FRONT_KEY_X_SPLIT2) {
        return INPUT_BTN_FRONT_M;
    }
    return INPUT_BTN_FRONT_R;
}

/* Xu ly su kien cham da tach trong task nen cua ft6336u.c: nhan duoc
 * ca 2 cham nhanh ke ca khi vong lap chinh dang ban ve e-ink (~0,9 s). */
static void touch_handle_event(const ft6336u_touch_event_t *ev) {
    if (ev->type == FT6336U_TOUCH_DOWN) {
        ESP_LOGI(TAG, "TOUCH DOWN diem 0: id=%u x=%u y=%u t=%lu ms "
                      "(INT level=%d)",
                 ev->id, ev->x, ev->y, (unsigned long)ev->time_ms,
                 ft6336u_int_level());
        if (powerman_asleep()) {
            /* Màn hình ngủ/khoá: chạm chỉ là cử chỉ đánh thức (hoặc
             * bị khoá bỏ qua) — KHÔNG chạy như lệnh UI. */
            commit_pending_tile();
            if (powerman_notify_activity(false)) {
                s_sleep_shown = false;
                present_full("danh thuc bang cham: ve lai trang cu");
            } else {
                ESP_LOGI(TAG, "cham bi bo qua — may dang KHOA");
            }
            return;
        }
        powerman_notify_activity(false);
        int fk = front_key_at((int)ev->x, (int)ev->y);
        if (fk >= 0) {
            /* Cham vao dai phim mat truoc: KHONG vao handle_tap_at
             * (ngoai vung UI) — mo cua so xac nhan >= FRONT_KEY_CONFIRM_MS. */
            s_front_cand_btn = fk;
            s_front_cand_since_ms = ev->time_ms;
            ESP_LOGI(TAG, "PHIM MAT TRUOC: cham tho x=%u y=%u -> "
                          "%s — cho xac nhan >= %d ms (dai y "
                          "%d..%d, nguong x %d/%d)",
                     ev->x, ev->y,
                     input_button_name((input_button_t)fk),
                     FRONT_KEY_CONFIRM_MS,
                     FRONT_KEY_Y_MIN, FRONT_KEY_Y_MAX,
                     FRONT_KEY_X_SPLIT1, FRONT_KEY_X_SPLIT2);
        } else {
            if ((int)ev->y >= FB_H) {
                ESP_LOGI(TAG, "CHAM DUOI MAN HINH: x=%u y=%u — "
                              "ngoai dai phim %d..%d, ghi lai de "
                              "hieu chuan",
                         ev->x, ev->y, FRONT_KEY_Y_MIN,
                         FRONT_KEY_Y_MAX);
            }
            handle_tap_at((int)ev->x, (int)ev->y, ev->time_ms);
        }
        return;
    }

    /* FT6336U_TOUCH_UP */
    ESP_LOGI(TAG, "TOUCH UP (t=%lu ms, INT level=%d)",
             (unsigned long)ev->time_ms, ft6336u_int_level());
    if (s_front_cand_btn >= 0) {
        uint32_t held = (uint32_t)(ev->time_ms - s_front_cand_since_ms);
        if (held >= (uint32_t)FRONT_KEY_CONFIRM_MS) {
            int btn = s_front_cand_btn;
            s_front_cand_btn = -1;
            ESP_LOGI(TAG, "PHIM MAT TRUOC: DOWN+UP xac nhan (%lu ms) -> %s",
                     (unsigned long)held,
                     input_button_name((input_button_t)btn));
            button_classifier_push_raw((input_button_t)btn, true);
            button_classifier_push_raw((input_button_t)btn, false);
        } else {
            ESP_LOGI(TAG, "PHIM MAT TRUOC: tha truoc xac nhan (%s, "
                          "%lu < %d ms) — bo qua",
                     input_button_name((input_button_t)s_front_cand_btn),
                     (unsigned long)held, FRONT_KEY_CONFIRM_MS);
            s_front_cand_btn = -1;
        }
    }
    if (s_front_touch_btn >= 0) {
        ESP_LOGI(TAG, "PHIM MAT TRUOC: UP — tha %s",
                 input_button_name((input_button_t)s_front_touch_btn));
        button_classifier_push_raw(
            (input_button_t)s_front_touch_btn, false);
        s_front_touch_btn = -1;
    }
    if (!powerman_asleep()) {
        powerman_notify_activity(false);
    }
}

static void touch_process_events(uint32_t wait_ms) {
    if (!s_touch_ok) {
        return;
    }
    ft6336u_touch_event_t ev;
    if (ft6336u_pop_event(&ev, pdMS_TO_TICKS(wait_ms))) {
        touch_handle_event(&ev);
        while (ft6336u_pop_event(&ev, 0)) {
            touch_handle_event(&ev);
        }
    }
    if (s_front_cand_btn >= 0) {
        bool active = false;
        uint16_t lx = 0, ly = 0;
        ft6336u_current_point(&active, &lx, &ly);
        if (active) {
            int fk = front_key_at((int)lx, (int)ly);
            if (fk == s_front_cand_btn) {
                if (front_now_ms() - s_front_cand_since_ms >=
                    (uint32_t)FRONT_KEY_CONFIRM_MS) {
                    s_front_touch_btn = s_front_cand_btn;
                    s_front_cand_btn = -1;
                    ESP_LOGI(TAG, "PHIM MAT TRUOC: DOWN xac nhan -> %s",
                             input_button_name(
                                 (input_button_t)s_front_touch_btn));
                    button_classifier_push_raw(
                        (input_button_t)s_front_touch_btn, true);
                }
            } else if (fk >= 0) {
                s_front_cand_btn = fk;
                s_front_cand_since_ms = front_now_ms();
                ESP_LOGI(TAG, "PHIM MAT TRUOC: ung vien doi -> %s (x=%u "
                              "y=%u), xac nhan lai",
                         input_button_name((input_button_t)fk), lx, ly);
            } else {
                ESP_LOGI(TAG, "PHIM MAT TRUOC: ung vien %s bi huy — "
                              "ngon tay truot khoi dai (x=%u y=%u)",
                         input_button_name(
                             (input_button_t)s_front_cand_btn),
                         lx, ly);
                s_front_cand_btn = -1;
            }
        }
    }
}

/* ------------------------------------------------------------------ */
/* Nut bam                                                             */
/* ------------------------------------------------------------------ */
/* Sau khi tab home doi (cham dai tab — ui.c da doi state — hoac
 * nut VOL dup qua home_switch_tab): luu tab vao store va ve lai
 * toan bo vo (chuyen tab = 1 full refresh, TAB-UI-SPEC muc 4.1). */
static void home_apply_tab_switch(const char *what) {
    store_save_home_tab((uint8_t)s_st.active_tab);
    render_current_page();
    present_page(what);
}

static void home_switch_tab(int dir, const char *what) {
    s_st.tab_highlight[s_st.active_tab] = s_st.highlight;
    int t = (s_st.active_tab + dir + TAB_COUNT) % TAB_COUNT;
    s_st.active_tab = t;
    s_st.origin_tab = t;
    s_st.highlight = s_st.tab_highlight[t];
    ESP_LOGI(TAG, "%s: chuyen tab -> %d", what, t);
    home_apply_tab_switch(what);
}

static void move_highlight(int dir, const char *what) {
    int n = ui_home_tile_count(s_st.active_tab);
    if (n <= 0) {
        return;
    }
    int cur = s_st.highlight;
    int next;
    if (cur < 0 || cur >= n) {
        next = dir > 0 ? 0 : n - 1;
    } else {
        next = (cur + dir + n) % n;
    }
    if (next == cur) {
        return;
    }
    s_st.highlight = next;
    ESP_LOGI(TAG, "%s: highlight tab %d: %d -> %d (%s)", what,
             s_st.active_tab, cur, next,
             ui_home_tile_label(s_st.active_tab, next));
    render_current_page();
    ui_rect_t area = ui_home_tile_rect(s_st.active_tab, next);
    if (cur >= 0 && cur < n) {
        area = rect_union(area, ui_home_tile_rect(s_st.active_tab, cur));
    }
    if (s_st.active_tab == TAB_DOC) {
        display_epd_present_text(s_fb, &area, what);
    } else {
        display_epd_present(s_fb, &area, what);
    }
}

static void light_adjust_brightness(int delta, const char *what) {
    int nb = s_st.brightness + delta;
    if (nb < 0) nb = 0;
    if (nb > UI_LEVEL_MAX) nb = UI_LEVEL_MAX;
    if (nb == s_st.brightness) {
        ESP_LOGI(TAG, "%s: do sang da o muc %d/%d — khong doi", what,
                 s_st.brightness, UI_LEVEL_MAX);
        return;
    }
    ui_state_t before = s_st;
    s_st.brightness = nb;
    if (nb > 0) {
        s_light_restore = nb;
    }
    redraw_after_change(&before, what);
}

/* Nut o trang Thu vien: ngan = di chuyen highlight, giu = lat trang
 * danh sach (quy uoc da chot cho danh sach). */
static void handle_library_button(const input_event_t *evt) {
    if (evt->button != INPUT_BTN_VOL_UP &&
        evt->button != INPUT_BTN_VOL_DN) {
        return;
    }
    int dir = evt->button == INPUT_BTN_VOL_UP ? 1 : -1;
    library_action_t act = LIB_ACT_NONE;
    if (evt->type == INPUT_EVT_NHAN_NGAN) {
        act = library_move_highlight(dir);
    } else if (evt->type == INPUT_EVT_NHAN_GIU) {
        act = library_turn_list_page(dir);
    } else {
        ESP_LOGI(TAG, "thu vien: nhan dup VOL — chua gan chuc nang");
        return;
    }
    if (act == LIB_ACT_PAGE_CHANGED) {
        present_full("thu vien: nut VOL");
    }
}

/* Tang/giam sang TRUC TIEP bang nut khi dang doc (hanh dong cua
 * profile): doi muc trong ui_state + ap xuong phan cung ngay,
 * khong ve lai trang (noi dung trang doc khong doi). */
static void light_step_direct(int delta, const char *what) {
    int nb = s_st.brightness + delta;
    if (nb < 0) nb = 0;
    if (nb > UI_LEVEL_MAX) nb = UI_LEVEL_MAX;
    if (nb == s_st.brightness) {
        ESP_LOGI(TAG, "%s: do sang da o muc %d/%d — khong doi", what,
                 s_st.brightness, UI_LEVEL_MAX);
        return;
    }
    s_st.brightness = nb;
    if (nb > 0) {
        s_light_restore = nb;
    }
    apply_frontlight(what);
}

/* Thuc thi mot hanh dong cua profile nut trong ngu canh DOC SACH
 * (PAGE_READER) — diem duy nhat profile duoc ap dung (xem btnmap.h
 * ve lop ngu canh). Mac dinh Combo 1 giu nguyen hanh vi da chung
 * minh: ngan = lat trang, giu = nhay chuong; dup la phan mo rong. */
static void execute_reader_button_action(btn_action_t act,
                                         const input_event_t *evt) {
    char what[96];
    snprintf(what, sizeof(what), "nut %s/%s [%s]",
             input_button_name(evt->button),
             input_event_name(evt->type),
             btn_profile_name(btnmap_profile()));
    ESP_LOGI(TAG, "%s -> hanh dong: %s", what,
             btn_action_name(act));
    switch (act) {
        case BACT_PAGE_NEXT:
            reader_turn(1, what);
            break;
        case BACT_PAGE_PREV:
            reader_turn(-1, what);
            break;
        case BACT_CHAPTER_NEXT:
            do_chapter_step(1, what);
            break;
        case BACT_CHAPTER_PREV:
            do_chapter_step(-1, what);
            break;
        case BACT_PANEL:
            refresh_fonts_if_possible();
            reader_panel_set_aa(false);
            s_st.page = PAGE_PANEL;
            present_full(what);
            break;
        case BACT_BOOKMARK:
            store_save_bookmark(reader_path(),
                                epub_is_open() ? epub_current_chapter() : -1,
                                reader_page_offset());
            render_current_page();
            present_page(what);
            break;
        case BACT_FULL_REFRESH:
            present_refresh(what);
            break;
        case BACT_HOME:
            store_recent_flush();
            s_st.page = PAGE_HOME;
            present_refresh(what);
            break;
        case BACT_LIGHT_PAGE:
            s_light_from_reader = true;
            s_st.page = PAGE_LIGHT;
            apply_frontlight(what);
            present_full(what);
            break;
        case BACT_BRIGHT_UP:
            light_step_direct(1, what);
            break;
        case BACT_BRIGHT_DOWN:
            light_step_direct(-1, what);
            break;
        case BACT_LIGHT_TOGGLE:
            if (s_st.brightness > 0) {
                s_light_restore = s_st.brightness;
                s_st.brightness = 0;
            } else {
                s_st.brightness = s_light_restore > 0
                                      ? s_light_restore
                                      : UI_LEVEL_MAX / 2;
            }
            ESP_LOGI(TAG, "%s: bat/tat den -> muc %d/%d", what,
                     s_st.brightness, UI_LEVEL_MAX);
            apply_frontlight(what);
            break;
        case BACT_NONE:
        default:
            ESP_LOGI(TAG, "%s: o chua gan hanh dong — bo qua", what);
            break;
    }
}

/* Nut o trang doc: tra cuu btnmap roi thuc thi — VOL theo profile,
 * phim mat truoc theo ban do rieng 9 o (cung mot duong
 * btnmap_action_for). POWER / AI khong bao gio toi day
 * (handle_button xu ly truoc va khong gan lai). */
static void handle_reader_button(const input_event_t *evt) {
    if (evt->button != INPUT_BTN_VOL_UP &&
        evt->button != INPUT_BTN_VOL_DN &&
        evt->button != INPUT_BTN_FRONT_L &&
        evt->button != INPUT_BTN_FRONT_M &&
        evt->button != INPUT_BTN_FRONT_R) {
        return;
    }
    if (tts_is_active()) {
        stop_tts_reading(false);
    }
    btn_action_t act = btnmap_action_for(evt->button, evt->type);
    execute_reader_button_action(act, evt);
}

/* Phim cam ung mat truoc NGOAI trang doc — tu KEYS2 tra ban do
 * bt_fout (mac dinh dung hanh vi cung cu: nhan ngan L/R = Back,
 * M = Home; dup/giu khong gan -> chi log nhu quy uoc VOL ngoai
 * trang doc). Diem den Back sao nguyen tu xu ly cham cua tung
 * trang (gom ca quy uoc khong goi enter-hook khi Back, rieng EPUB
 * note -> Thu vien thi library_enter nhu duong cham). Trong trang
 * doc: di duong btnmap qua handle_reader_button. */
static void handle_front_button(const input_event_t *evt) {
    if (s_st.page == PAGE_READER) {
        handle_reader_button(evt);
        return;
    }
    front_out_action_t act =
        btnmap_front_out_action_for(evt->button, evt->type);
    if (act == FOUT_HOME) {
        if (s_st.page == PAGE_HOME || s_st.page == PAGE_KEYBOARD) {
            /* Dang o trang chinh, hoac ban phim tu quan viec dong —
             * khong co Home de di. */
            ESP_LOGI(TAG, "phim mat truoc %s o trang %d: gan Ve man "
                          "hinh chinh nhung khong ap dung — bo qua",
                     input_button_name(evt->button), (int)s_st.page);
            return;
        }
        bool from_reader =
            (s_st.page == PAGE_PANEL || s_st.page == PAGE_TOC ||
             s_st.page == PAGE_COVER ||
             ((s_st.page == PAGE_FONT || s_st.page == PAGE_TOUCHMAP ||
               s_st.page == PAGE_LAYOUT) && s_sub_return == PAGE_PANEL) ||
             (s_st.page == PAGE_LIGHT && s_light_from_reader) ||
             (s_st.page == PAGE_TTS && tts_ui_from_reader()));
        s_light_from_reader = false;
        store_recent_flush();
        s_st.page = PAGE_HOME;
        if (from_reader) {
            present_refresh("phim mat truoc: ra sach -> trang chinh");
        } else {
            present_full("phim mat truoc: ve trang chinh (theo ban do)");
        }
        return;
    }
    if (act != FOUT_BACK) {
        ESP_LOGI(TAG, "phim mat truoc %s o trang %d: %s — o chua gan "
                      "hanh dong ngoai trang doc, bo qua",
                 input_button_name(evt->button), (int)s_st.page,
                 input_event_name(evt->type));
        return;
    }
    /* FOUT_BACK: Back theo trang hien tai. */
    page_t dest;
    switch (s_st.page) {
        case PAGE_LIBRARY:  dest = PAGE_HOME; break;
        case PAGE_SETTINGS: dest = PAGE_HOME; break;
        case PAGE_DATETIME: dest = PAGE_HOME; break;
        case PAGE_WIFI:     dest = PAGE_HOME; break;
        case PAGE_BLUETOOTH: dest = PAGE_HOME; break;
        case PAGE_TRANSFER: dest = PAGE_HOME; break;
        case PAGE_TRANSFER_USB:
        case PAGE_TRANSFER_WIFI:
        case PAGE_TRANSFER_PHONE: dest = PAGE_HOME; break;
        case PAGE_PORTAL:   dest = PAGE_HOME; break;
        case PAGE_CLOUD:    dest = PAGE_HOME; break;
        case PAGE_TTS:      dest = tts_ui_from_reader() ? PAGE_PANEL
                                                        : PAGE_SETTINGS;
                            break;
        case PAGE_BUTTONS:  dest = PAGE_SETTINGS; break;
        case PAGE_ABOUT:    dest = s_about_from_home ? PAGE_HOME
                                                     : PAGE_SETTINGS;
                            break;
        case PAGE_OTA:      dest = s_ota_from_home ? PAGE_HOME
                                                   : PAGE_ABOUT;
                            break;
        case PAGE_PANEL:    dest = PAGE_READER; break;
        case PAGE_TOC:      dest = PAGE_PANEL; break;
        case PAGE_COVER:    dest = PAGE_PANEL; break;
        case PAGE_FONT:     dest = s_sub_return; break;
        case PAGE_TOUCHMAP: dest = s_sub_return; break;
        case PAGE_LAYOUT:   dest = s_sub_return; break;
        case PAGE_EPUB_NOTE: dest = PAGE_LIBRARY; break;
        case PAGE_LIGHT:
            if (s_light_from_reader) {
                s_light_from_reader = false;
                dest = PAGE_READER;
            } else {
                dest = PAGE_HOME;
            }
            break;
        default:
            /* Kieu hub (khong thanh day): Back o muc con -> ve trang
             * chinh (tab Doc). */
            if (s_st.page == PAGE_HOME && ui_theme_is_hub() &&
                s_st.active_tab != TAB_DOC) {
                s_st.tab_highlight[s_st.active_tab] = s_st.highlight;
                s_st.active_tab = TAB_DOC;
                s_st.origin_tab = TAB_DOC;
                s_st.highlight = s_st.tab_highlight[TAB_DOC];
                home_apply_tab_switch("phim Back: hub ve trang chinh");
                return;
            }
            /* PAGE_HOME (khong co Back), PAGE_KEYBOARD (ban phim tu
             * quan viec dong) — PAGE_READER da xu ly o tren. */
            ESP_LOGI(TAG, "phim mat truoc %s o trang %d: khong co "
                          "Back — bo qua",
                     input_button_name(evt->button), (int)s_st.page);
            return;
    }
    if (dest == PAGE_LIBRARY) {
        library_enter(); /* nhu nhanh EPUB note cua handle_tap */
    }
    s_st.page = dest;
    present_full("phim mat truoc: Back");
}

static void handle_button(const input_event_t *evt) {
    ESP_LOGI(TAG, "NUT %s -> %s (giu %lu ms, t=%lu ms)",
             input_button_name(evt->button), input_event_name(evt->type),
             (unsigned long)evt->held_ms, (unsigned long)evt->time_ms);
    /* Cổng thang idle GĐ4: đang ở màn hình ngủ/khoá thì nút bấm chỉ
     * là cử chỉ đánh thức — POWER (expander P17) / AI (GPIO61) mở
     * được cả khi KHOÁ; trạng thái SCREEN_OFF thì nút nào cũng mở;
     * đang KHOÁ mà không phải nút nguồn -> bỏ qua. Khi đánh thức:
     * vẽ lại đúng trang đang mở dở, không xử lý tiếp nút đó. */
    /* 02/12: chỉ POWER mở khoá (phím AI nằm mặt trước, dễ chạm lạc). */
    bool power_key = evt->button == INPUT_BTN_POWER;
    /* 03/12 Mike bao "may do sau ngu sau": thuc day mat ~7 s moi ve
     * xong trang sach, nguoi dung tuong chua thuc nen bam POWER them;
     * lan bam do xep hang, chay sau boot va thanh lenh KHOA (tu
     * c27659cc) -> cham nao cung bi bo qua. POWER bam trong luc boot
     * la cu chi danh thuc, khong phai lenh khoa: bo qua. */
    if (power_key && evt->time_ms < s_loop_start_ms) {
        ESP_LOGI(TAG, "nut POWER bam luc dang boot (t=%lu < %lu ms) — "
                      "bo qua, khong khoa",
                 (unsigned long)evt->time_ms,
                 (unsigned long)s_loop_start_ms);
        return;
    }
    if (powerman_asleep()) {
        if (powerman_notify_activity(power_key)) {
            s_sleep_shown = false;
            present_full("danh thuc bang nut: ve lai trang cu");
        } else {
            ESP_LOGI(TAG, "nut bi bo qua — may dang KHOA");
        }
        return;
    }
    powerman_notify_activity(power_key);
    /* Phien USB MSC dang chay (GĐ4-B): nut bat ky tren may = ket
     * thuc phien an toan (duong thoat thu hai ngoai eject tren may
     * tinh / cham Back). */
    if (usb_msc_active()) {
        end_usb_session("nguoi dung nhan nut tren may");
        return;
    }
    switch (evt->button) {
        case INPUT_BTN_POWER:
            /* Nut nguon KHONG gan lai qua btnmap (quyet dinh da
             * chot), nhung NHAN NGAN khi dang thuc = vao man hinh
             * ngu ngay: cung trang thai SCREEN_OFF + cung duong
             * show_sleep_screen() cua moc tat man trong thang idle.
             * Danh thuc bang chinh nut nay qua nhanh
             * powerman_asleep() o dau handle_button. Nhan giu/dup:
             * bo qua nhu truoc. */
            if (evt->type == INPUT_EVT_NHAN_NGAN &&
                powerman_request_screen_off()) {
                show_sleep_screen();
            } else {
                ESP_LOGI(TAG, "nut nguon: %s — bo qua",
                         input_event_name(evt->type));
            }
            return;
        case INPUT_BTN_AI:
            /* Phim AI (GPIO61): chua gan chuc nang — chi log de thay
             * duoc su kien (truoc day la "BOOT (dev)" bi bo qua
             * trong im lang). */
            ESP_LOGI(TAG, "nut AI (GPIO61): %s — chua gan chuc nang, "
                          "chi log",
                     input_event_name(evt->type));
            return;
        case INPUT_BTN_FRONT_L:
        case INPUT_BTN_FRONT_M:
        case INPUT_BTN_FRONT_R:
            handle_front_button(evt);
            return;
        case INPUT_BTN_VOL_UP:
        case INPUT_BTN_VOL_DN: {
            /* Cac trang GD3 co gan nut rieng. */
            if (s_st.page == PAGE_LIBRARY) {
                handle_library_button(evt);
                return;
            }
            if (s_st.page == PAGE_READER) {
                handle_reader_button(evt);
                return;
            }
            if (s_st.page == PAGE_TOC) {
                if (evt->type == INPUT_EVT_NHAN_NGAN &&
                    epub_toc_turn_page(
                        evt->button == INPUT_BTN_VOL_UP ? 1 : -1)) {
                    present_full("muc luc: nut VOL doi trang");
                } else {
                    ESP_LOGI(TAG, "VOL o trang muc luc: khong doi trang");
                }
                return;
            }
            if (s_st.page == PAGE_SETTINGS) {
                /* VOL ngắn = di chuyển khung chọn, giữ = lật trang
                 * danh sách (như Thư viện). Đổi giá trị bằng chạm. */
                int sdir = evt->button == INPUT_BTN_VOL_UP ? 1 : -1;
                settings_action_t act = SET_ACT_NONE;
                if (evt->type == INPUT_EVT_NHAN_NGAN) {
                    act = settings_move_highlight(sdir);
                } else if (evt->type == INPUT_EVT_NHAN_GIU) {
                    act = settings_turn_page(sdir);
                }
                if (act == SET_ACT_CHANGED) {
                    present_full("cai dat: nut VOL");
                }
                return;
            }
            if (s_st.page == PAGE_PANEL || s_st.page == PAGE_EPUB_NOTE ||
                s_st.page == PAGE_COVER || s_st.page == PAGE_ABOUT ||
                s_st.page == PAGE_BUTTONS ||
                s_st.page == PAGE_TRANSFER ||
                s_st.page == PAGE_TRANSFER_USB ||
                s_st.page == PAGE_TRANSFER_WIFI ||
                s_st.page == PAGE_TRANSFER_PHONE ||
                s_st.page == PAGE_PORTAL ||
                s_st.page == PAGE_OTA ||
                s_st.page == PAGE_DATETIME ||
                s_st.page == PAGE_BLUETOOTH ||
                s_st.page == PAGE_KEYBOARD ||
                s_st.page == PAGE_WIFI) {
                ESP_LOGI(TAG, "VOL o trang panel/EPUB note/bia/thong "
                              "tin/nut bam/truyen file/WiFi: chua gan "
                              "chuc nang (profile nut chi ap dung "
                              "trong man hinh doc)");
                return;
            }
            int dir = evt->button == INPUT_BTN_VOL_UP ? 1 : -1;
            if (evt->type != INPUT_EVT_NHAN_NGAN) {
                /* Vo tab: dup VOL+/VOL− o trang chinh = chuyen tab
                 * (TAB-UI-SPEC muc 4.1 — mac dinh cung, chua qua
                 * btnmap de tranh dung lan KEYS2; cac trang khac
                 * giu nguyen chua gan). */
                if (s_st.page == PAGE_HOME &&
                    evt->type == INPUT_EVT_NHAN_DUP) {
                    home_switch_tab(dir, "nut VOL dup (trang chinh)");
                } else {
                    ESP_LOGI(TAG, "VOL: vong nay chi gan %s cho nhan "
                                  "ngan — bo qua",
                             input_event_name(evt->type));
                }
                return;
            }
            if (s_st.page == PAGE_HOME) {
                move_highlight(dir, "nut VOL (trang chinh)");
            } else if (s_st.page == PAGE_LIGHT) {
                light_adjust_brightness(dir, "nut VOL (trang Den)");
            } else {
                ESP_LOGI(TAG, "VOL o trang placeholder: chua gan chuc nang");
            }
            return;
        }
        default:
            return;
    }
}

/* ------------------------------------------------------------------ */
/* app_main                                                            */
/* ------------------------------------------------------------------ */
/* Nha pad-hold cho toan bo GPIO panel NGAY DAU app_main — port tu
 * display_test (thi nghiem #36, 27/11). Tren ESP32-S31 hold la theo
 * tung chan (SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP=1, khong co ham
 * nha toan cuc) va song sot qua deep sleep/reset: chan bi hold thi
 * gpio_config/ghi sau do deu "thanh cong" nhung pad dong bang o
 * trang thai cu — dung trieu chung present err=0 ma panel khong dap.
 * Ban tich hop GĐ2 chua tung co buoc nay. */
static void panel_gpio_unhold_all(void) {
    static const struct {
        gpio_num_t num;
        const char *name;
    } pins[] = {
        {GPIO_NUM_4, "start_pulse"}, {GPIO_NUM_8, "data D0"},
        {GPIO_NUM_9, "data D1"},     {GPIO_NUM_10, "data D2"},
        {GPIO_NUM_11, "data D3"},    {GPIO_NUM_12, "data D4"},
        {GPIO_NUM_13, "data D5"},    {GPIO_NUM_14, "data D6"},
        {GPIO_NUM_15, "data D7"},    {GPIO_NUM_16, "clock"},
        {GPIO_NUM_17, "leh"},        {GPIO_NUM_18, "XOE"},
        {GPIO_NUM_19, "MODE"},       {GPIO_NUM_35, "stv"},
        {GPIO_NUM_40, "ckv"},        {GPIO_NUM_37, "unk37"},
    };
    ESP_LOGI(TAG, "UNHOLD: bat dau nha pad-hold GPIO panel");
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        esp_err_t e = gpio_hold_dis(pins[i].num);
        ESP_LOGI(TAG, "UNHOLD: GPIO%d (%s) gpio_hold_dis -> %s",
                 (int)pins[i].num, pins[i].name, esp_err_to_name(e));
    }
    ESP_LOGI(TAG, "UNHOLD: da nha %u chan panel",
             (unsigned)(sizeof(pins) / sizeof(pins[0])));
}

/* Go ket bus I2C (UM10204 muc 3.1.16): neu slave giu SDA (GPIO0) thap
 * do giao dich bi cat giua chung (reset/deep sleep), nha hold neu co
 * (theo mau FreeInk SDK / bartiprime gpio_hold_dis + bus recover truoc
 * khi khoi tao I2C master), phat toi da 9 xung SCL (~100 kHz) toi khi
 * SDA cao roi phat dieu kien STOP. */
static void i2c_bus_recover(void) {
    const gpio_num_t sda = (gpio_num_t)BOARD_I2C_SDA_GPIO;
    const gpio_num_t scl = (gpio_num_t)BOARD_I2C_SCL_GPIO;

    (void)gpio_hold_dis(sda);
    (void)gpio_hold_dis(scl);
    gpio_set_level(sda, 1);
    gpio_set_level(scl, 1);
    gpio_config_t od_cfg = {
        .pin_bit_mask = (1ULL << sda) | (1ULL << scl),
        .mode = GPIO_MODE_INPUT_OUTPUT_OD,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&od_cfg);
    esp_rom_delay_us(10);

    int sda_lvl = gpio_get_level(sda);
    int scl_lvl = gpio_get_level(scl);
    if (sda_lvl == 0) {
        ESP_LOGW(TAG, "I2C: SDA=GPIO%d bi giu thap (SCL=%d) — phat toi da 9 "
                      "xung SCL + STOP de go ket",
                 (int)sda, scl_lvl);
        for (int i = 0; i < 9; i++) {
            gpio_set_level(scl, 0);
            esp_rom_delay_us(5);
            gpio_set_level(scl, 1);
            esp_rom_delay_us(5);
            if (gpio_get_level(sda) != 0) {
                ESP_LOGI(TAG, "I2C: SDA nha cao sau %d xung SCL", i + 1);
                break;
            }
        }
        /* Dieu kien STOP: SDA thap khi SCL thap -> nang SCL -> nha SDA. */
        gpio_set_level(scl, 0);
        esp_rom_delay_us(5);
        gpio_set_level(sda, 0);
        esp_rom_delay_us(5);
        gpio_set_level(scl, 1);
        esp_rom_delay_us(5);
        gpio_set_level(sda, 1);
        esp_rom_delay_us(5);
        ESP_LOGI(TAG, "I2C: sau go ket SDA=%d SCL=%d",
                 gpio_get_level(sda), gpio_get_level(scl));
    } else {
        ESP_LOGI(TAG, "I2C: kiem tra bus truoc init SDA=%d SCL=%d (ranh)",
                 sda_lvl, scl_lvl);
    }

    gpio_reset_pin(sda);
    gpio_reset_pin(scl);
}

void app_main(void) {
    panel_gpio_unhold_all();
    /* GPIO36 = cong tac duong USB: giu HIGH (duong Serial-JTAG)
     * ngay tu dau boot; chi phien MSC moi keo LOW — xem usb_msc.c. */
    (void)usb_msc_route_init();
    ESP_LOGI(TAG, "=== Metalio 4 Plus — firmware %s (tiles) ===",
             FW_VERSION_STR);
    ESP_LOGI(TAG, "Board: %s (SKU %s)", BOARD_NAME, BOARD_SKU);
    powerman_log_wakeup_cause();
    ESP_LOGI(TAG, "An toan: VCOM co dinh %d mV, khong ghi OTP TPS, rail "
                  "watchdog %d ms",
             PANEL_VCOM_MV_FIXED, RAIL_WATCHDOG_LIMIT_MS);

    /* --- PSRAM: dieu kien cung cho framebuffer highlevel ------------- */
    size_t psram_total = heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    ESP_LOGI(TAG, "PSRAM: tong %u byte, initialized = %s",
             (unsigned)psram_total,
             esp_psram_is_initialized() ? "YES" : "NO");
    if (!esp_psram_is_initialized() || psram_total == 0) {
        ESP_LOGE(TAG, "PSRAM KHONG san sang — khong the chay, vao heartbeat");
        fatal_heartbeat();
    }

    /* --- I2C master (go ket neu SDA thap + khoi tao nhu probe) ---------- */
    i2c_bus_recover();
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = BOARD_I2C_PORT_NUM,
        .sda_io_num = BOARD_I2C_SDA_GPIO,
        .scl_io_num = BOARD_I2C_SCL_GPIO,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    i2c_master_bus_handle_t bus = NULL;
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &bus);
    esp_err_t probe_err = (err == ESP_OK) ? i2c_master_probe(bus, 0x20, 100) : err;
    if (probe_err != ESP_OK) {
        ESP_LOGW(TAG, "I2C: init/probe @0x20 loi (%s) — go ket va tao lai bus",
                 esp_err_to_name(probe_err));
        if (bus != NULL) {
            (void)i2c_del_master_bus(bus);
            bus = NULL;
        }
        i2c_bus_recover();
        err = i2c_new_master_bus(&bus_cfg, &bus);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C master init loi %s — vao heartbeat",
                 esp_err_to_name(err));
        fatal_heartbeat();
    }
    ESP_LOGI(TAG, "I2C master san sang: port=%d SDA=GPIO%d SCL=GPIO%d %d Hz",
             BOARD_I2C_PORT_NUM, BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO,
             BOARD_I2C_FREQ_HZ);

    err = panel_power_bind(bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "panel_power_bind loi %s — vao heartbeat",
                 esp_err_to_name(err));
        fatal_heartbeat();
    }
    rail_watchdog_start();
    shot_task_start();

    /* --- GĐ4: gauge pin + RTC (cung bus I2C; loi thi chi mat so
     * lieu hien thi, khong chan boot) ------------------------------- */
    (void)periph_init(bus);

    /* --- Chan doan expander + TPS (rut gon tu stage A display_test) -- */
    ESP_LOGI(TAG, "--- chan doan: expander + danh thuc TPS ---");
    panel_expander_dump("hien-trang");
    err = panel_expander_prepare();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "prepare expander loi %s — tat rail, vao heartbeat",
                 esp_err_to_name(err));
        panel_power_off();
        fatal_heartbeat();
    }
    vTaskDelay(pdMS_TO_TICKS(50));
    if (i2c_master_probe(bus, 0x68, 100) != ESP_OK) {
        ESP_LOGE(TAG, "TPS65185 @0x68 KHONG online sau WAKEUP=1 — tat "
                      "rail, vao heartbeat");
        panel_power_off();
        fatal_heartbeat();
    }
    ESP_LOGI(TAG, "TPS65185 @0x68 da online sau WAKEUP=1");
    panel_tps_probe_id();

    /* --- epd_init: BAT BUOC EPD_LUT_64K (patch #33) -------------------- */
    ESP_LOGI(TAG, "--- epd_init (board Metalio + E0470A14-AF, LUT 64K) ---");
    epd_init(&metalio_epd_board, &metalio_display, EPD_LUT_64K);
    ESP_LOGI(TAG, "epd_init xong: %dx%d", epd_width(), epd_height());
    ESP_LOGI(TAG, "heap noi sau epd_init: free=%u, khoi lon nhat=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));

    s_fb = display_epd_init();
    if (!s_fb) {
        ESP_LOGE(TAG, "display_epd_init loi — vao heartbeat");
        fatal_heartbeat();
    }

    /* --- Dau vao: ISR service -> classifier -> touch/keys ------------- */
    err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "gpio_install_isr_service loi %s", esp_err_to_name(err));
    }
    err = button_classifier_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "button_classifier_init loi %s — nut se khong chay",
                 esp_err_to_name(err));
    }
    err = ft6336u_init(bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "ft6336u_init loi %s — bo qua touch", esp_err_to_name(err));
        s_touch_ok = false;
    } else {
        s_touch_ok = true;
    }
    err = tca9555_keys_init(bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "tca9555_keys_init loi %s — bo qua nut expander",
                 esp_err_to_name(err));
    }
    err = frontlight_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "frontlight_init loi %s — trang Den se chi ve, "
                      "khong sang that",
                 esp_err_to_name(err));
    }

    /* --- NVS + khoi phuc vi tri doc (GD3-A) + prefs (GD3-B2) ---------- */
    ui_state_init(&s_st);
    /* frontlight_init() bat dau voi den TAT (duty=0); dong bo s_st.brightness
     * = 0 de trang thai ve va thao tac cham 1 lan bat/tat khop phan cung. */
    s_st.brightness = 0;
    ui_set_cover_painter(home_draw_continue_cover);
    ui_set_recent_cover_painter(home_draw_recent_cover);
    store_position_t boot_pos;
    bool have_pos = false;
    err = store_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "store_init loi %s — doc khong luu duoc vi tri",
                 esp_err_to_name(err));
    } else {
        int lv = s_light_restore, wm = s_st.warmth;
        if (store_load_light(&lv, &wm)) {
            if (lv > 0 && lv <= UI_LEVEL_MAX) s_light_restore = lv;
            if (wm >= 0 && wm <= UI_LEVEL_MAX) s_st.warmth = wm;
            ESP_LOGI(TAG, "muc den da nho: bat lai %d, vang %d",
                     s_light_restore, s_st.warmth);
        }
        if (store_load_position(&boot_pos)) {
            have_pos = true;
            snprintf(s_continue_path, sizeof(s_continue_path), "%s",
                     boot_pos.path);
            store_recent_item_t rec;
            if (store_recent_find(boot_pos.path, &rec) && rec.title[0]) {
                snprintf(s_st.continue_title, sizeof(s_st.continue_title),
                         "%s", rec.title);
                snprintf(s_st.continue_author, sizeof(s_st.continue_author),
                         "%s", rec.author);
            } else {
                library_title_from_path(boot_pos.path, s_st.continue_title,
                                        sizeof(s_st.continue_title));
            }
            s_st.continue_pct = boot_pos.pct >= 0
                                    ? boot_pos.pct
                                    : (boot_pos.total > 0
                                           ? boot_pos.page * 100 / boot_pos.total
                                           : 0);
            ESP_LOGI(TAG, "khoi phuc vi tri doc: %s @ ch=%d off=%lu trang "
                          "%d/%d (%d%%), co chu %s",
                     boot_pos.path, boot_pos.chap,
                     (unsigned long)boot_pos.offset, boot_pos.page,
                     boot_pos.total, s_st.continue_pct,
                     reader_font_name(boot_pos.font_idx));
        } else {
            ESP_LOGI(TAG, "khoi phuc vi tri doc: chua co vi tri nao da "
                          "luu trong NVS");
        }
        /* Prefs: ap vung cham + gach chan ngay tu boot; font giai
         * quyet o buoc mount SD som ngay duoi. */
        store_load_reader_prefs(&s_prefs);
        if (s_prefs.zones_valid) {
            for (int i = 0; i < RZ_COUNT; i++) {
                reader_zone_set((reader_zone_id_t)i,
                                (reader_touch_action_t)s_prefs.zones[i]);
            }
            ESP_LOGI(TAG, "prefs: da ap ban do vung cham da luu "
                          "(preset hien tai: %s)",
                     reader_zone_detect_preset() == READER_PRESET_KINDLE
                         ? "Kindle"
                     : reader_zone_detect_preset() == READER_PRESET_NEO
                         ? "Neo Reader"
                         : "Tu gan");
        }
        reader_set_underline(s_prefs.underline);
        ttf_font_set_weight(s_prefs.weight);
        /* READER-TYPO: ap thong so trinh bay da luu (chua mo sach —
         * reader chi giu trang thai, phan trang se dung khi mo). */
        {
            reader_layout_t lay = {
                .margin_x_idx = s_prefs.lay_margin_x,
                .margin_top_idx = s_prefs.lay_margin_top,
                .margin_bot_idx = s_prefs.lay_margin_bot,
                .line_spacing = s_prefs.lay_spacing,
                .tracking = s_prefs.lay_tracking,
            };
            reader_apply_layout(&lay);
        }
        /* GĐ4-B: cau hinh nut theo profile (6.13). Chua tung luu ->
         * Combo 1 mac dinh, ban do tuy chinh lay hat giong Combo 1
         * (btnmap_init voi custom_map = NULL). */
        store_load_button_cfg(&s_btncfg);
        btnmap_init(s_btncfg.profile,
                    s_btncfg.valid ? s_btncfg.map : NULL);
        /* KEYS2: hai ban do phim cam ung mat truoc (blob rieng
         * bt_fmap/bt_fout); chua tung luu -> mac dinh cua btnmap
         * (dung hanh vi truoc KEYS2). */
        btnmap_front_init(s_btncfg.front_valid ? s_btncfg.front : NULL,
                          s_btncfg.front_out_valid ? s_btncfg.front_out
                                                   : NULL);
        btnmap_log_effective("boot");
    }

    /* --- GĐ4: settings he thong + thang idle + khung WiFi ------------
     * store_load_settings dien mac dinh thang 6.2 khi chua co du
     * lieu; settings_bind noi trang Cai dat vao dung struct nay. */
    store_load_settings(&s_settings);
    apply_ui_theme();
    store_load_tts(s_tts_prefs.voice_id, sizeof(s_tts_prefs.voice_id),
                   &s_tts_prefs.speed_x100, &s_tts_prefs.volume,
                   &s_tts_prefs.highlight);
    tts_ui_bind(&s_tts_prefs, on_tts_prefs_changed);
    reader_panel_set_tts_speed(s_tts_prefs.speed_x100);
    reader_set_tts_highlight(s_tts_prefs.highlight);
    audio_out_set_volume(s_tts_prefs.volume);
    /* Vỏ tab (TAB-UI-SPEC mục 4.1): khôi phục tab home đang mở lần
     * trước; chưa từng lưu -> tab Đọc (mặc định của ui_state_init). */
    {
        uint8_t saved_tab;
        if (store_load_home_tab(&saved_tab)) {
            s_st.active_tab = saved_tab;
            s_st.origin_tab = saved_tab;
            ESP_LOGI(TAG, "vo tab: khoi phuc tab %d", (int)saved_tab);
        }
    }
    settings_bind(&s_settings, on_settings_changed);
    powerman_init(&s_settings);
    reader_set_full_refresh_every(s_settings.full_refresh);
    {
        wifi_manager_config_t wcfg = {
            .idle_timeout_ms = s_settings.wifi_off_min > 0
                                   ? (uint32_t)s_settings.wifi_off_min *
                                         60000u
                                   : WIFI_MANAGER_IDLE_MAX_MS,
            .event_cb = on_wifi_event,
        };
        esp_err_t werr = wifi_manager_init(&wcfg);
        if (werr != ESP_OK) {
            ESP_LOGW(TAG, "wifi_manager_init loi %s — khung WiFi khong "
                          "chay (radio that o GD5)",
                     esp_err_to_name(werr));
        }
        /* Moc idle WiFi tu Cai dat la nguon su that (khung tu luu
         * NVS rieng cua no o namespace "wifi"). */
        apply_settings_to_subsystems();
    }

    /* --- GĐ5-D: Web Portal day sach — nap trang thai lien ket tu
     * NVS + log ma may (dinh danh cong khai, xem trang About). --- */
    portal_client_init();
    ESP_LOGI(TAG, "ma may (Portal/About): %s", device_code());

    /* --- GĐ5-E: Mirror OneDrive — nap state + refresh token tu
     * NVS (onedrive_init ben trong); chua cau hinh client_id thi
     * chi log, khong loi. --- */
    mirror_init();

    /* --- GD3-B2 (6.9): boot vao thang sach dang doc --------------------
     * Mount SD som + quet/giai quyet font TRUOC khi mo sach de phan
     * trang dung ngay font da chon. Khong co vi tri / file da mat /
     * mo loi -> vao trang chinh nhu cu, log ro nhanh da di. */
    bool boot_into_book = false;
    refresh_fonts_if_possible();
    /* GĐ5-A: the da mount (refresh_fonts_if_possible) -> nap danh
     * sach mang WiFi tu wifi.txt san cho trang WiFi. Radio van TAT —
     * chi bat khi nguoi dung yeu cau. */
    if (library_is_mounted()) {
        usb_msc_diag_dump_saved_file();
        esp_err_t wferr = wifi_manager_load_networks_file(
            LIB_MOUNT_POINT "/wifi.txt");
        ESP_LOGI(TAG, "boot: nap wifi.txt -> %s (%d mang)",
                 esp_err_to_name(wferr), wifi_manager_network_count());
        /* GĐ5-B: URL manifest OTA tu /sdcard/fwupdate.txt (neu co). */
        otaupd_init();
    }
    if (have_pos) {
        struct stat stf;
        if (stat(boot_pos.path, &stf) != 0) {
            ESP_LOGI(TAG, "BOOT: file sach da luu khong con tren the "
                          "(%s) — vao trang chinh",
                     boot_pos.path);
        } else {
            esp_err_t oerr = open_book_any(boot_pos.path, NULL, boot_pos.chap,
                                           boot_pos.offset,
                                           boot_pos.font_idx);
            if (oerr == ESP_OK) {
                if (boot_pos.chap < 0 && path_is_epub(boot_pos.path)) {
                    save_position_now("chuyen doi vi tri cu");
                }
                boot_into_book = true;
                s_st.page = PAGE_READER;
                sync_continue_from_reader();
                ESP_LOGI(TAG, "BOOT: VAO THANG SACH DANG DOC \"%s\" "
                              "trang %d/%d (font %s)",
                         reader_title(), reader_page_index() + 1,
                         reader_total_pages(), reader_active_font_label());
            } else {
                ESP_LOGW(TAG, "BOOT: mo sach da luu loi %s — vao trang "
                              "chinh",
                         esp_err_to_name(oerr));
            }
        }
    } else {
        ESP_LOGI(TAG, "BOOT: chua co vi tri doc — vao trang chinh");
    }

    /* --- Ve lan dau (chu trinh boot co epd_clear) ---------------------- */
    if (boot_into_book) {
        reader_render(s_fb);
        err = display_epd_boot_present(s_fb, "boot: vao thang sach");
    } else {
        /* Phai lam moi gio/pin TRUOC khi ve — thieu buoc nay man hinh
         * chinh luc boot luon hien "Pin --" va "--:--" (loi Mike bao
         * 27/11: cac duong ve trang chinh khac co refresh, duong boot
         * thi khong). */
        refresh_status_fields();
        ui_render_home(s_fb, &s_st);
        err = display_epd_boot_present(s_fb, "boot: trang chinh");
    }
    s_loop_start_ms = (uint32_t)(esp_timer_get_time() / 1000);
    ESP_LOGI(TAG, "boot present tra %s — bat dau vong su kien",
             esp_err_to_name(err));
    /* Chan doan ghi the 27/11: kiem lai ghi the NGAY SAU present
     * dau tien (DMA man hinh da chay that) nhung TRUOC khi WiFi
     * bat — phan biet tac nhan man hinh/DMA voi WiFi. */
    ESP_LOGI(TAG, "LIB WTEST2 (sau present dau, chua WiFi): %s",
             library_write_test_run() ? "OK" : "LOI");

    /* Xac nhan anh OTA dang chay la hop le (huy rollback neu dang
     * o trang thai ESP_OTA_IMG_PENDING_VERIFY). */
    esp_err_t ota_ok = esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "OTA: mark_app_valid_cancel_rollback -> %s",
             esp_err_to_name(ota_ok));

    /* --- Vong lap su kien ---------------------------------------------- */
    QueueHandle_t evt_queue = button_classifier_event_queue();
    while (true) {
        /* Nut: xu ly het su kien dang cho (khong chan). */
        input_event_t evt;
        while (evt_queue != NULL &&
               xQueueReceive(evt_queue, &evt, 0) == pdTRUE) {
            commit_pending_tile();
            handle_button(&evt);
        }

        /* Cham gia lap qua serial (tu lai tu xa khi kiem thu):
         * cung ngu nghia voi cham that — dang ngu thi la cu chi
         * danh thuc, dang khoa thi bo qua. */
        tap_cmd_t tc;
        while (s_tap_queue != NULL &&
               xQueueReceive(s_tap_queue, &tc, 0) == pdTRUE) {
            if (powerman_asleep()) {
                commit_pending_tile();
                if (powerman_notify_activity(false)) {
                    s_sleep_shown = false;
                    present_full("danh thuc bang cham serial");
                } else {
                    ESP_LOGI(TAG, "cham serial bi bo qua — dang KHOA");
                }
            } else {
                powerman_notify_activity(false);
                ESP_LOGI(TAG, "INJECT TAP (%d, %d) tai trang %d",
                         tc.x, tc.y, (int)s_st.page);
                handle_tap_at(tc.x, tc.y, tc.time_ms);
            }
        }

        /* Lenh 'Z' ep ngu sau de thu duong thuc day (03/12). */
        if (s_force_sleep_pending) {
            s_force_sleep_pending = false;
            powerman_force_next_sleep();
            enter_deep_sleep_flow();
        }

        /* Lenh 'P' chan doan panel (shot task bat co). */
        if (s_diag_pending) {
            s_diag_pending = false;
            panel_diag_run();
        }

        /* Lenh 'Q' hoi sinh TPS (shot task bat co). */
        if (s_recovery_pending) {
            s_recovery_pending = false;
            panel_recovery_run();
        }

        /* Lenh 'W' tu kiem tra ghi the: spawn task rieng (lau),
         * khong chan vong chinh. */
        if (s_sdtest_pending) {
            s_sdtest_pending = false;
            if (!s_sdtest_running) {
                s_sdtest_running = true;
                if (xTaskCreate(sdtest_task, "sdtest", 8192, NULL, 5,
                                NULL) != pdPASS) {
                    s_sdtest_running = false;
                    ESP_LOGW(TAG, "sdtest: tao task that bai");
                }
            } else {
                ESP_LOGI(TAG, "sdtest: dang chay — bo qua lenh 'W'");
            }
        }

        /* Touch: cho su kien tu task doc nen ft6336u toi da TOUCH_WAIT_MS
         * (rut ngan khi dang cho xac nhan phim mat truoc hoac het cua so
         * cham dup tile). Khi touch hong, ngu 30 ms bang delay. */
        uint32_t touch_wait = TOUCH_WAIT_MS;
        if (s_front_cand_btn >= 0 && touch_wait > FRONT_KEY_CONFIRM_MS) {
            touch_wait = FRONT_KEY_CONFIRM_MS;
        }
        if (s_pending_tile.kind != TILE_TAP_NONE) {
            uint32_t elapsed = main_now_ms() - s_pending_tile.first_tap_ms;
            if (elapsed >= (uint32_t)HOME_TILE_DOUBLE_TAP_MS) {
                touch_wait = 0;
            } else {
                uint32_t rem = (uint32_t)HOME_TILE_DOUBLE_TAP_MS - elapsed + 1;
                if (rem < touch_wait) {
                    touch_wait = rem;
                }
            }
        }
        if (s_touch_ok) {
            touch_process_events(touch_wait);
        } else if (touch_wait > 0) {
            vTaskDelay(pdMS_TO_TICKS(touch_wait));
        }

        /* Chi chot pending tile SAU khi da hut het hang doi cham/serial
         * de khong lo cham thu 2 da toi trong cua so 400 ms luc ve e-ink. */
        commit_pending_tile_if_expired(main_now_ms());

        /* Thang idle GĐ4 (powerman): tat man hinh -> khoa -> ngu
         * sau; moc radio WiFi/BT xu ly ben trong poll. Dien panel
         * chi bat trong tung chu trinh present nen o trang thai
         * nghi rail da OFF — rail watchdog van canh doc lap.
         * May chu truyen file dang mo = giu radio khoi thang idle:
         * nguoi dung bat may chu roi sang may tinh day sach, khong
         * cham man hinh — cat WiFi sau 3 phut la cat ngang phien. */
        /* Guard ngu sau (fix7.3): lam moi tieu chi nguon ngoai moi
         * ~5 s ngay ca khi dang idle khong co lan ve nao — thoi
         * fix7.1 tieu chi chi duoc danh gia khi ve trang thai nen
         * co the cu den ca episode nghi. */
        {
            static int64_t s_last_ext_eval_us = 0;
            int64_t now_us = esp_timer_get_time();
            if (now_us - s_last_ext_eval_us >= 5000000LL) {
                s_last_ext_eval_us = now_us;
                update_external_power();
            }
        }

        bool sync_busy = portal_busy() || otaupd_busy() ||
                         mirror_busy();
        powerman_set_transfer_hold(sync_busy || tts_is_active() ||
                                   tts_dl_busy());
        powerman_set_radio_hold(webfile_active() || sync_busy ||
                                tts_dl_busy());
        pm_action_t pact = powerman_poll();
        if (pact == PM_ACT_SHOW_SLEEP) {
            commit_pending_tile();
            show_sleep_screen();
        } else if (pact == PM_ACT_DEEP_SLEEP) {
            commit_pending_tile();
            /* 6.18: phien SoftAP dang chay thi KHONG ngu sau —
             * powerman khong biet AP; phien co het han rieng
             * (30 phut khong request, phonelink_poll xu ly). Man
             * hinh ngu/khoa o tren van theo thang nhu thuong.
             * Cung quy tac cho may chu STA (webfile): con hoat dong
             * HTTP trong 30 phut thi chua ngu sau; may chu mo quen
             * qua 30 phut khong request thi thang thang. */
            static bool s_deep_defer_logged;
            bool web_recent = webfile_active() &&
                (esp_timer_get_time() - webfile_last_activity_us() <
                 30LL * 60 * 1000000);
            if (phonelink_is_active() || web_recent) {
                if (!s_deep_defer_logged) {
                    s_deep_defer_logged = true;
                    ESP_LOGI(TAG, "powerman: tri hoan ngu sau vi "
                                  "phien truyen file dang chay");
                }
            } else {
                s_deep_defer_logged = false;
                enter_deep_sleep_flow();
            }
        }

        /* GĐ5-A: trang thai WiFi doi (callback o task event loop chi
         * danh dau) -> ve lai trang WiFi neu dang o do. GĐ5-C: chuyen
         * su kien cho wifiui truoc khi ve de ghi chu ket qua noi
         * mang moi (da luu / sai mat khau) kip hien. */
        if (s_wifi_dirty) {
            s_wifi_dirty = false;
            wifiui_on_wifi_event(s_wifi_last_state, s_wifi_last_reason);
            if (s_wifi_last_state == WIFI_MGR_STATE_CONNECTED) {
                /* GĐ5-D: WiFi vua noi — portal tu keo sach moi
                 * neu da lien ket (portal_client tu guard). */
                portal_on_wifi_connected();
                /* GĐ5-E: mirror OneDrive tu dong bo neu da lien
                 * ket (mirror tu guard). */
                mirror_on_wifi_connected();
            }
            if (s_st.page == PAGE_WIFI) {
                present_full("WiFi: trang thai radio doi");
            } else if (s_st.page == PAGE_HOME &&
                       s_pending_tile.kind == TILE_TAP_NONE) {
                wifi_mgr_state_t wst = wifi_manager_get_state();
                bool now_on = wst != WIFI_MGR_STATE_OFF;
                bool now_conn = wst == WIFI_MGR_STATE_CONNECTED;
                if (now_on != s_home_wifi_drawn_on ||
                    now_conn != s_home_wifi_drawn_conn) {
                    present_full("WiFi: trang thai doi (home)");
                }
            } else if (s_st.page == PAGE_TRANSFER_WIFI) {
                present_full("WiFi: trang thai doi — ve lai trang "
                             "truyen WiFi");
            } else if (s_st.page == PAGE_OTA) {
                present_full("WiFi: trang thai doi — ve lai trang OTA");
            } else if (s_st.page == PAGE_PORTAL) {
                present_full("WiFi: trang thai doi — ve lai trang "
                             "Portal");
            } else if (s_st.page == PAGE_CLOUD) {
                present_full("WiFi: trang thai doi — ve lai trang "
                             "Cloud");
            } else if (s_st.page == PAGE_DATETIME) {
                present_full("WiFi: trang thai doi — ve lai trang "
                             "Ngay gio");
            }
        }



        /* GĐ5-C: Bluetooth — btui_poll chay thang tu tat cua
         * powerman + het han passkey + ghi mirror bond xuong NVS;
         * co dirty tu NimBLE host task thi ve lai trang BT. Peer
         * doi nhap passkey ma dang o trang BT thi mo ban phim so. */
        bool bt_dirty = btui_poll();
        /* Phím từ remote/bàn phím Bluetooth (bt_hid): trong trang đọc
         * thì lật trang như nút cứng; đang ngủ thì chỉ đánh thức. */
        for (int k; (k = bt_hid_take_key()) != BT_KEY_NONE;) {
            commit_pending_tile();
            if (powerman_asleep()) {
                if (powerman_notify_activity(false)) {
                    s_sleep_shown = false;
                    present_full("danh thuc bang phim Bluetooth");
                }
                continue;
            }
            powerman_notify_activity(false);
            if (s_st.page == PAGE_READER) {
                if (tts_is_active()) {
                    stop_tts_reading(false);
                }
                reader_turn(k == BT_KEY_NEXT ? 1 : -1, "phim Bluetooth");
            } else {
                ESP_LOGI(TAG, "phim Bluetooth o trang %d — chi tinh la "
                              "hoat dong", (int)s_st.page);
            }
        }
        if (bt_dirty && s_st.page == PAGE_BLUETOOTH) {
            present_full("Bluetooth: trang thai doi");
        } else if (bt_dirty && s_st.page == PAGE_HOME &&
                   s_pending_tile.kind == TILE_TAP_NONE &&
                   btui_is_on() != s_home_bt_drawn_on) {
            present_full("Bluetooth: trang thai doi (home)");
        }
        if (s_st.page == PAGE_BLUETOOTH && btui_passkey_pending() &&
            !keyboard_is_open()) {
            if (btui_open_passkey_keyboard() == BTUI_ACT_OPEN_KB) {
                s_st.page = PAGE_KEYBOARD;
                present_full("Bluetooth -> ban phim so passkey");
            }
        }

        /* 6.18: phien SoftAP — het han 30 phut khong request thi
         * phonelink tu tat; so dien thoai noi vao doi thi ve lai
         * trang Ket noi neu dang mo. */
        if (phonelink_poll() && s_st.page == PAGE_TRANSFER_PHONE) {
            present_full("phonelink: trang thai phien doi");
        }

        /* GĐ5-B: web dang tai len/xoa sach xong -> quet lai thu
         * vien de sach moi xuat hien (nhu sau phien USB MSC). */
        if (webfile_take_library_dirty()) {
            ESP_LOGI(TAG, "webfile: co thay doi sach qua web — quet "
                          "lai thu vien");
            library_enter();
            if (s_st.page == PAGE_LIBRARY ||
                (s_st.page == PAGE_HOME && s_st.active_tab == TAB_DOC)) {
                present_full("webfile: thu vien co sach moi");
            }
        }

        /* GĐ5-A: neu dang o trang Ngay gio va SNTP vua chay xong -> ve lai. */
        {
            static bool s_dt_last_busy = false;
            static bool s_dt_last_done = false;
            bool busy = timesync_in_progress();
            bool done = timesync_done_this_session();
            if (s_st.page == PAGE_DATETIME &&
                (busy != s_dt_last_busy || done != s_dt_last_done)) {
                present_full("Ngay gio: cap nhat dong bo SNTP");
            }
            s_dt_last_busy = busy;
            s_dt_last_done = done;
        }

        /* GĐ5-B: OTA — ve lai trang OTA khi phase/% doi; DONE thi
         * bao nguoi dung roi khoi dong lai vao ban moi. */
        {
            static ota_phase_t s_ota_last_phase = OTA_PHASE_IDLE;
            static int s_ota_last_bucket = -1;
            ota_status_t ost;
            otaupd_status(&ost);
            if (ost.phase == OTA_PHASE_DONE) {
                if (s_st.page == PAGE_OTA) {
                    present_full("OTA: cap nhat xong — sap khoi dong "
                                 "lai");
                }
                ESP_LOGW(TAG, "OTA: da set boot sang ban %s — khoi "
                              "dong lai sau 2.5 s",
                         ost.new_version);
                vTaskDelay(pdMS_TO_TICKS(2500));
                esp_restart();
            }
            if (s_st.page == PAGE_OTA &&
                (ost.phase != s_ota_last_phase ||
                 (ost.phase == OTA_PHASE_DOWNLOADING &&
                  ost.progress_pct / 5 != s_ota_last_bucket))) {
                present_full("OTA: trang thai/tien do doi");
            }
            s_ota_last_phase = ost.phase;
            s_ota_last_bucket = ost.progress_pct / 5;
        }

        /* GĐ5-D: ket qua phien Portal tu task nen. Sach moi ->
         * quet lai thu vien (nhu webfile/USB MSC) — chi can log +
         * ve lai neu dang o trang Portal/Truyen file. Phase doi khi
         * dang o trang Portal thi ve lai de thay trang thai. */
        {
            static portal_phase_t s_portal_last_phase =
                PORTAL_PHASE_IDLE;
            portal_result_t pres;
            portal_phase_t pph = portal_poll(&pres);
            if (pph == PORTAL_PHASE_DONE ||
                pph == PORTAL_PHASE_ERROR) {
                ESP_LOGI(TAG, "phien Portal ket thuc [%d]: %s",
                         (int)pph, pres.message);
                if (pph == PORTAL_PHASE_DONE && pres.new_books > 0) {
                    library_enter(); /* sach moi xuat hien ngay */
                    if (s_st.page == PAGE_LIBRARY ||
                        (s_st.page == PAGE_HOME && s_st.active_tab == TAB_DOC)) {
                        present_full("Portal: thu vien co sach moi");
                    }
                }
                if (s_st.page == PAGE_PORTAL ||
                    s_st.page == PAGE_TRANSFER) {
                    present_full("Portal: cap nhat trang thai");
                }
            }
            portal_phase_t pnow = portal_phase();
            if (s_st.page == PAGE_PORTAL &&
                pnow != s_portal_last_phase) {
                present_full("Portal: phase doi");
            }
            s_portal_last_phase = pnow;
        }

        /* GĐ5-E: ket qua phien mirror OneDrive tu task nen + trang
         * thai device-code flow (onedrive auth doi o task rieng,
         * khong qua mirror_poll) — dang o trang Cloud thi ve lai
         * khi phase/auth doi de ma dang nhap va dem nguoc cap nhat. */
        {
            static mirror_phase_t s_mirror_last_phase =
                MIRROR_PHASE_IDLE;
            static od_auth_state_t s_od_last_auth = OD_AUTH_UNLINKED;
            mirror_result_t mres;
            mirror_phase_t mph = mirror_poll(&mres);
            if (mph == MIRROR_PHASE_DONE ||
                mph == MIRROR_PHASE_ERROR) {
                ESP_LOGI(TAG, "phien Mirror ket thuc [%d]: %s",
                         (int)mph, mres.message);
                if (mph == MIRROR_PHASE_DONE &&
                    (mres.downloaded > 0 || mres.trashed > 0)) {
                    library_enter(); /* sach moi/bot di -> quet lai */
                    if (s_st.page == PAGE_LIBRARY ||
                        (s_st.page == PAGE_HOME && s_st.active_tab == TAB_DOC)) {
                        present_full("Mirror: thu vien thay doi");
                    }
                }
                if (s_st.page == PAGE_CLOUD ||
                    s_st.page == PAGE_TRANSFER) {
                    present_full("Mirror: cap nhat trang thai");
                }
            }
            mirror_phase_t mnow = mirror_phase();
            od_auth_state_t odnow = onedrive_auth_state();
            if (s_st.page == PAGE_CLOUD &&
                (mnow != s_mirror_last_phase ||
                 odnow != s_od_last_auth)) {
                present_full("Cloud: phase/auth doi");
            }
            s_mirror_last_phase = mnow;
            s_od_last_auth = odnow;
        }

        /* TTS doc to: tu lat trang + to sang cau dang phat + dung sach khi het. */
        if (tts_is_active() && s_st.page == PAGE_READER) {
            int tts_page = -1;
            uint32_t tts_start = 0, tts_end = 0;
            if (tts_poll_span(&tts_page, &tts_start, &tts_end)) {
                reader_set_tts_span(tts_start, tts_end);
                if (tts_page != reader_page_index() &&
                    reader_goto_page(tts_page)) {
                    bool full = reader_last_turn_full();
                    reader_render(s_fb);
                    ui_rect_t area = reader_content_rect();
                    if (full) {
                        display_epd_present_full(s_fb, "TTS lat trang");
                    } else {
                        display_epd_present_text(s_fb, &area, "TTS lat trang");
                    }
                    save_position_now("TTS lat trang");
                    ESP_LOGI(TAG, "TTS tu lat sang trang %d/%d",
                             reader_page_index() + 1, reader_total_pages());
                } else if (reader_tts_highlight_active()) {
                    ui_rect_t dirty = {0, 0, 0, 0};
                    if (reader_update_tts_highlight(s_fb, &dirty) &&
                        dirty.w > 0 && dirty.h > 0) {
                        display_epd_present_fast(s_fb, &dirty,
                                                 "TTS: to sang cau");
                    }
                }
            }
        }
        if (tts_take_finished()) {
            bool was_reader = (s_st.page == PAGE_READER);
            bool on_tts_ui = (s_st.page == PAGE_TTS);
            stop_tts_reading(was_reader);
            if (on_tts_ui) {
                present_full("TTS: nghe thu xong");
            }
        }
        if (s_st.page == PAGE_TTS) {
            static tts_dl_phase_t s_dl_last_phase = TTS_DL_IDLE;
            static int s_dl_last_bucket = -1;
            tts_dl_status_t dst;
            tts_dl_get_status(&dst);
            int bucket = dst.progress_pct >= 0 ? (dst.progress_pct / 10) : -1;
            if (dst.phase != s_dl_last_phase ||
                (dst.phase == TTS_DL_RUNNING && bucket != s_dl_last_bucket)) {
                present_full("TTS: cap nhat tai giong");
                s_dl_last_phase = dst.phase;
                s_dl_last_bucket = bucket;
            }
        }

        /* Phien USB MSC (GĐ4-B): dang chep file thi giu may thuc
         * (reset bo dem idle — may dang cam dien USB, khong tat
         * man/khoa/ngu sau giua phien); cac co su kien cua stack
         * (host eject / rut cap / loi) thi ket thuc phien ngay. */
        if (usb_msc_active()) {
            powerman_notify_activity(false);
            if (usb_msc_take_error()) {
                end_usb_session("stack bao loi mount/format");
            } else if (usb_msc_take_ejected()) {
                end_usb_session("host eject an toan");
            } else if (usb_msc_take_detached()) {
                end_usb_session("mat ket noi USB (rut cap)");
            } else if (usb_msc_take_no_host_timeout()) {
                end_usb_session("qua 20 s khong co host enumerate");
            } else if (usb_msc_take_idle_timeout()) {
                end_usb_session("qua 3 phut khong co lenh READ/WRITE");
            } else if (s_st.page == PAGE_TRANSFER_USB &&
                       usb_msc_host_attached() != s_usb_prev_attached) {
                s_usb_prev_attached = usb_msc_host_attached();
                present_full("USB: trang thai ket noi host thay doi");
            }
        }
        usb_msc_diag_poll_post_dump();
    }
}
