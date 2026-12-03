// powerman.c — xem powerman.h.
#include "powerman.h"

#include <string.h>

#include "display_epd.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "frontlight.h"
#include "ft6336u.h"
#include "panel_power.h"
#include "tca9555_keys.h"
#include "webfile.h"
#include "wifi_manager.h"

static const char *TAG = "powerman";

/* Chân INT của TCA9555 (expander phím) — xem tca9555_keys.h. Đây là
 * RTC IO (GPIO0..7) nên làm ext1 wake source được; GPIO61 thì không
 * (SOC_RTCIO_PIN_COUNT = 8 tren ESP32-S31). */
#define PM_WAKE_GPIO GPIO_NUM_2

static store_settings_t s_cfg;
static pm_state_t s_state;
static int64_t s_last_activity_us;
static bool s_wifi_mark_done;  // đã xử lý mốc WiFi trong episode này
static bool s_bt_mark_done;
static bool s_radio_hold;      // main giu radio cho phien truyen file
static bool s_transfer_hold;   // main giu dong ho idle cho dong bo/OTA nen
static bool s_hold_logged;     // da log lan bo qua moc vi hold chua
static bool s_bt_on;           // trạng thái BT khung (main đồng bộ)
static bool s_external_power;  // dang co nguon ngoai (cam USB/sac) —
                               // main danh gia dinh ky bang tieu chi
                               // to hop fix7.3 (xem powerman.h);
                               // co nguon ngoai thi KHONG ngu sau
                               // (28/11: may cam Mac phai luon voi
                               // toi duoc tu xa)
static pm_guard_inputs_t s_guard;  // dau vao tho lan danh gia gan
                               // nhat (main dien qua
                               // powerman_set_external_power) — chi
                               // de log lam chung, logic o main
static bool s_ext_pow_logged;  // da log lan chan ngu sau dau tien
                               // cua episode idle nay
static int64_t s_last_countdown_us;

static uint32_t min_to_s(uint16_t min) {
    return (uint32_t)min * 60u;
}

static const char *state_name(pm_state_t s) {
    switch (s) {
        case PM_STATE_AWAKE: return "AWAKE";
        case PM_STATE_SCREEN_OFF: return "SCREEN_OFF (man hinh ngu)";
        case PM_STATE_LOCKED: return "LOCKED (khoa)";
        default: return "?";
    }
}

void powerman_init(const store_settings_t *settings) {
    if (settings) {
        s_cfg = *settings;
    } else {
        store_settings_defaults(&s_cfg);
    }
    s_state = PM_STATE_AWAKE;
    s_last_activity_us = esp_timer_get_time();
    s_last_countdown_us = s_last_activity_us;
    s_wifi_mark_done = false;
    s_bt_mark_done = false;
    s_transfer_hold = false;
    s_bt_on = false;
    memset(&s_guard, 0, sizeof(s_guard));
    s_guard.vbus_raw = -1;
    s_guard.vbus_src = -1;
    s_guard.chg_stage = -1;
    s_guard.chg_enabled = -1;
    s_guard.hiz_otg = -1;
    s_guard.batt_status = -1;
    s_guard.dsg = -1;
    ESP_LOGI(TAG, "thang idle: tat man %u phut, khoa %u phut, ngu sau "
                  "%u phut, wifi %u phut, bt %u phut (0 = tat moc)",
             s_cfg.screen_off_min, s_cfg.lock_min, s_cfg.deep_sleep_min,
             s_cfg.wifi_off_min, s_cfg.bt_off_min);
}

void powerman_set_settings(const store_settings_t *settings) {
    if (!settings) {
        return;
    }
    s_cfg = *settings;
    ESP_LOGI(TAG, "ap cai dat moi: tat man %u', khoa %u', ngu sau %u', "
                  "wifi %u', bt %u' (giu nguyen bo dem idle)",
             s_cfg.screen_off_min, s_cfg.lock_min, s_cfg.deep_sleep_min,
             s_cfg.wifi_off_min, s_cfg.bt_off_min);
}

uint32_t powerman_idle_seconds(void) {
    int64_t d = esp_timer_get_time() - s_last_activity_us;
    return d > 0 ? (uint32_t)(d / 1000000) : 0;
}

pm_state_t powerman_state(void) {
    return s_state;
}

bool powerman_asleep(void) {
    return s_state != PM_STATE_AWAKE;
}

void powerman_set_bt_on(bool on) {
    s_bt_on = on;
}

/* Dinh dang toan bo dau vao guard thanh mot cum gon, khong dau
 * cach thua — de grep va doi chieu giua cac episode. Gia tri chua
 * doc duoc in -1 (so) hoac LOI (byte/flags). */
static void guard_format(char *buf, size_t size) {
    const pm_guard_inputs_t *g = &s_guard;
    char raw_s[8], flags_s[8];
    if (g->chg_ok) {
        snprintf(raw_s, sizeof(raw_s), "0x%02X",
                 (unsigned)(g->vbus_raw & 0xFF));
    } else {
        snprintf(raw_s, sizeof(raw_s), "LOI");
    }
    if (g->batt_status >= 0) {
        snprintf(flags_s, sizeof(flags_s), "0x%04X",
                 (unsigned)(g->batt_status & 0xFFFF));
    } else {
        snprintf(flags_s, sizeof(flags_s), "LOI");
    }
    snprintf(buf, size,
             "vbus_raw=%s src=%d stage=%d chg_en=%d hiz=%d usj=%d "
             "gauge=%s%d mA flags=%s dsg=%d legs=0x%lX",
             raw_s, g->vbus_src, g->chg_stage, g->chg_enabled,
             g->hiz_otg, (int)g->usj, g->gauge_ok ? "" : "LOI/",
             g->gauge_ma, flags_s, g->dsg, (unsigned long)g->legs);
}

void powerman_set_external_power(bool present,
                                 const pm_guard_inputs_t *inputs) {
    if (inputs) {
        s_guard = *inputs;
    }
    if (present != s_external_power) {
        char gbuf[192];
        guard_format(gbuf, sizeof(gbuf));
        ESP_LOGI(TAG, "nguon ngoai: %s [guard: %s]",
                 present ? "CO (cam USB/sac — se khong ngu sau)"
                         : "MAT (chay pin — thang ngu sau hoat dong lai)",
                 gbuf);
        s_external_power = present;
    }
}

bool powerman_notify_activity(bool power_key) {
    int64_t now = esp_timer_get_time();
    uint32_t idle_s = powerman_idle_seconds();
    if (s_state == PM_STATE_LOCKED && !power_key) {
        /* Đang khoá: tương tác thường bị bỏ qua, NHƯNG vẫn tính là
         * hoạt động cho mốc ngủ sâu? Không — khoá nghĩa là bỏ qua
         * hẳn: không reset bộ đếm (nếu reset, máy không bao giờ ngủ
         * sâu khi có chạm lạc), chỉ log. */
        ESP_LOGI(TAG, "idle: tuong tac bi KHOA bo qua (idle %lu s) — "
                      "chi nut POWER moi danh thuc",
                 (unsigned long)idle_s);
        return false;
    }
    bool woke = s_state != PM_STATE_AWAKE;
    if (woke) {
        ESP_LOGI(TAG, "idle: DANH THUC tu %s sau %lu s nghi (tuong "
                      "tac %s)",
                 state_name(s_state), (unsigned long)idle_s,
                 power_key ? "nut nguon" : "thuong");
    }
    s_state = PM_STATE_AWAKE;
    s_last_activity_us = now;
    s_last_countdown_us = now;
    s_wifi_mark_done = false;
    s_bt_mark_done = false;
    s_ext_pow_logged = false;
    if (woke) {
        /* P1 + P4 (lan panel-fix): day la DIEM DUY NHAT moi duong
         * thuc (nut/cham/serial) deu di qua, va chay TRUOC present
         * ve lai trang cua main:
         *   P1 — khoi phuc rail logic panel dung thu tu VOUT truoc,
         *        SCR_EN sau (no-op neu rail chua bi cat);
         *   P4 — present ke tiep clear GC16 toan man truoc khi ve. */
        esp_err_t rerr = panel_power_sleep_restore_rails();
        if (rerr != ESP_OK) {
            ESP_LOGW(TAG, "P1: khoi phuc rail khi thuc loi %s — "
                          "present ke tiep van thu lai qua prepare",
                     esp_err_to_name(rerr));
        }
        display_epd_request_wake_clear();
    }
    wifi_manager_notify_interaction();
    return woke;
}

/* Vào SCREEN_OFF theo lệnh nút POWER (main gọi khi đang AWAKE —
 * handle_button đã notify_activity trước đó nên bộ đếm idle tính
 * lại từ lần nhấn này; từ đây poll() leo khoá/ngủ sâu y như episode
 * do thang tự vào). */
bool powerman_request_screen_off(void) {
    if (s_state != PM_STATE_AWAKE) {
        return false;
    }
    /* 02/12 Mike báo lỗi nghiêm trọng: bấm POWER trước đây chỉ vào
     * SCREEN_OFF nên chạm/VOL/phím trước đều mở lại máy — tốn pin và
     * bấm lạc trong túi. Bấm POWER = KHOÁ NGAY, chỉ POWER mở. */
    s_state = PM_STATE_LOCKED;
    ESP_LOGI(TAG, "nut POWER: vao man hinh ngu + KHOA ngay theo "
                  "lenh nguoi dung — chi POWER mo");
    return true;
}

void powerman_set_radio_hold(bool hold) {
    s_radio_hold = hold;
    if (!hold) {
        s_hold_logged = false;
    }
    /* Chuyen tiep xuong wifi_manager — SUA CO CHE cua fix3
     * (28/11): truoc day co giu chi khoa duoc moc radio cua
     * powerman, trong khi timer idle BEN TRONG wifi_manager moi
     * la co che that su ngat radio (WIFI_MGR_OFF_AUTO_IDLE) va
     * chinh no la cai dem nguoc tren trang WiFi. Ket qua tren may
     * that: may chu webfile dang mo, trang WiFi van dem nguoc
     * 3 phut va radio van bi ngat giua phien. Nay mot tin hieu giu
     * (webfile_active || sync_busy, main tinh moi vong lap) khoa ca hai thang. */
    wifi_manager_set_idle_hold(hold);
}

void powerman_set_transfer_hold(bool hold) {
    if (s_transfer_hold == hold) {
        return;
    }
    s_transfer_hold = hold;
    ESP_LOGI(TAG, "dong bo/tai dang chay: %s dong ho idle",
             hold ? "giu" : "tha");
}

/* Xử lý mốc radio khi idle chạm ngưỡng: log would-off + nếu WiFi
 * đang CONNECTED (khung) thì ngắt thật qua wifi_manager. */
static void handle_radio_marks(uint32_t idle_s) {
    if (s_radio_hold) {
        /* Phien truyen file dang mo: bo qua ca hai moc radio.
         * Log mot lan de thay tu xa, tranh spam moi vong lap. */
        if (!s_hold_logged &&
            s_cfg.wifi_off_min > 0 &&
            idle_s >= min_to_s(s_cfg.wifi_off_min)) {
            s_hold_logged = true;
            ESP_LOGI(TAG, "idle %lu s: cham moc radio nhung dang "
                          "giu (may chu truyen file dang mo) — "
                          "khong tat WiFi/BT",
                     (unsigned long)idle_s);
        }
        return;
    }
    if (s_cfg.wifi_off_min > 0 && !s_wifi_mark_done &&
        idle_s >= min_to_s(s_cfg.wifi_off_min)) {
        s_wifi_mark_done = true;
        wifi_mgr_state_t ws = wifi_manager_get_state();
        if (ws != WIFI_MGR_STATE_OFF) {
            ESP_LOGI(TAG, "idle %lu s: cham moc WiFi %u phut — tu tat "
                          "WiFi (dang o state %d)",
                     (unsigned long)idle_s, s_cfg.wifi_off_min, (int)ws);
            wifi_manager_disconnect();
        } else {
            ESP_LOGI(TAG, "idle %lu s: cham moc WiFi %u phut — WiFi "
                          "dang TAT (radio that o GD5), would-off",
                     (unsigned long)idle_s, s_cfg.wifi_off_min);
        }
    }
    if (s_cfg.bt_off_min > 0 && !s_bt_mark_done &&
        idle_s >= min_to_s(s_cfg.bt_off_min)) {
        s_bt_mark_done = true;
        ESP_LOGI(TAG, "idle %lu s: cham moc Bluetooth %u phut — BT "
                      "dang %s (radio that o GD5), would-off",
                 (unsigned long)idle_s, s_cfg.bt_off_min,
                 s_bt_on ? "BAT (khung)" : "TAT");
        s_bt_on = false;
    }
}

pm_action_t powerman_poll(void) {
    /* Hoat dong HTTP (webfile/phonelink) hoac tac vu dong bo/OTA nen
     * cung la hoat dong truyen du lieu: dang truyen/tai ma khong cham
     * man hinh thi thang idle KHONG duoc tat man, ngu sau, hoac cat
     * WiFi giua chung. Chi dua moc thoi gian + lam moi moc radio,
     * KHONG doi trang thai — man hinh dang khoa/ngu khong bi danh
     * thuc boi luu luong mang. */
    int64_t now = esp_timer_get_time();
    int64_t hold_us = 0;
    if (s_transfer_hold) {
        hold_us = now;
    } else if (webfile_active()) {
        hold_us = webfile_last_activity_us();
    }
    if (hold_us > s_last_activity_us) {
        s_last_activity_us = hold_us;
        s_last_countdown_us = hold_us;
        s_wifi_mark_done = false;
        s_bt_mark_done = false;
    }
    uint32_t idle_s = powerman_idle_seconds();

    handle_radio_marks(idle_s);

    /* Log đếm ngược mỗi 30 s khi đã idle >= 30 s — bằng chứng từ xa
     * cho mọi mốc của thang (kiểm chứng thật cần chờ phút + ngón tay).
     * Kem theo dau vao + ket luan cua guard nguon ngoai (fix7.3):
     * moi episode idle deu de lai vet guard da thay gi va xu ly sao,
     * ke ca khi may khong ngu (dung bai hoc 28/11: 60 s cuoi truoc
     * su co ngu sau khong co log lam chung). */
    if (idle_s >= 30 &&
        now - s_last_countdown_us >= 30LL * 1000000LL) {
        s_last_countdown_us = now;
        char gbuf[192];
        guard_format(gbuf, sizeof(gbuf));
        ESP_LOGI(TAG, "idle: %lu s nghi — trang thai %s; moc: tat "
                      "man %u s, khoa %u s, ngu sau %u s; guard: "
                      "%s -> nguon ngoai %s",
                 (unsigned long)idle_s, state_name(s_state),
                 (unsigned)min_to_s(s_cfg.screen_off_min),
                 (unsigned)min_to_s(s_cfg.lock_min),
                 (unsigned)min_to_s(s_cfg.deep_sleep_min),
                 gbuf, s_external_power ? "CO" : "MAT");
    }

    /* Mốc ngủ sâu xét TRƯỚC: nếu deep < screen_off thì đi thẳng.
     * NGOAI LE (28/11): dang co nguon ngoai (cam USB/sac) thi KHONG
     * ngu sau — may cam vao may tinh phai luon voi toi duoc (ca
     * nguoi dung sac qua dem lan phien lam viec tu xa); thang van
     * chay tiep xuong cac moc tat man/khoa o duoi. */
    if (s_cfg.deep_sleep_min > 0 &&
        idle_s >= min_to_s(s_cfg.deep_sleep_min)) {
        if (s_external_power) {
            if (!s_ext_pow_logged) {
                s_ext_pow_logged = true;
                char gbuf[192];
                guard_format(gbuf, sizeof(gbuf));
                ESP_LOGI(TAG, "idle %lu s: cham moc ngu sau NHUNG dang "
                              "co nguon ngoai — giu may thuc (chi tat "
                              "man/khoa theo thang) [guard: %s]",
                         (unsigned long)idle_s, gbuf);
            }
        } else {
            ESP_LOGI(TAG, "idle %lu s: cham moc NGU SAU %u phut",
                     (unsigned long)idle_s, s_cfg.deep_sleep_min);
            return PM_ACT_DEEP_SLEEP;
        }
    }

    if (s_state == PM_STATE_AWAKE) {
        bool scr_due = s_cfg.screen_off_min > 0 &&
                       idle_s >= min_to_s(s_cfg.screen_off_min);
        bool lock_due = s_cfg.lock_min > 0 &&
                        idle_s >= min_to_s(s_cfg.lock_min);
        if (scr_due || lock_due) {
            /* Vào màn hình ngủ; nếu mốc khoá cũng đã tới (hoặc screen
             * tắt nhưng lock bật và đã quá mốc) -> khoá ngay. */
            s_state = lock_due ? PM_STATE_LOCKED : PM_STATE_SCREEN_OFF;
            ESP_LOGI(TAG, "idle %lu s: vao man hinh ngu (%s)",
                     (unsigned long)idle_s, state_name(s_state));
            return PM_ACT_SHOW_SLEEP;
        }
    } else if (s_state == PM_STATE_SCREEN_OFF) {
        if (s_cfg.lock_min > 0 && idle_s >= min_to_s(s_cfg.lock_min)) {
            s_state = PM_STATE_LOCKED;
            ESP_LOGI(TAG, "idle %lu s: cham moc KHOA %u phut — tu gio "
                          "chi POWER/BOOT danh thuc",
                     (unsigned long)idle_s, s_cfg.lock_min);
        }
    }
    return PM_ACT_NONE;
}

/* Huy ngu sau lan nay: ve AWAKE + reset bo dem idle (giong duong
 * loi arm ext1 truoc day) — thang se dem lai tu dau o episode sau,
 * tranh poll goi lai lien tuc khi dieu kien chua sach. */
static void abort_deep_sleep(void) {
    s_state = PM_STATE_AWAKE;
    s_last_activity_us = esp_timer_get_time();
    s_last_countdown_us = s_last_activity_us;
}

/*
 * Don sach trang thai INT cua TCA9555 truoc khi arm ext1 (sua loi
 * bat duoc tren may that 26/11: may tinh lai gan nhu ngay sau
 * esp_deep_sleep_start()).
 *
 * INT cua TCA9555 la open-drain active-low va CHI nha khi input
 * port duoc doc (hoac input tro lai khop trang thai da doc). Neu
 * con mot thay doi input chua doc khop (hoac chan INT dang ngoi
 * thap vi bat ky ly do gi), ext1 ANY_LOW tren GPIO2 se kich hoat
 * TUC THI ngay khi vao ngu. Vay nen tai day:
 *   (1) doc ca hai InputPort qua driver keys de xoa INT treo;
 *   (2) kiem tra GPIO2 dang CAO; con thap thi cho 40 ms doc lai,
 *       tong toi da ~200 ms;
 *   (3) van thap -> tra false de HUY ngu sau lan nay (khong ngu
 *       voi wake source dang kich hoat).
 */
#define PM_INT_CLEAR_ATTEMPTS 5
#define PM_INT_CLEAR_STEP_MS  40

static bool powerman_int_clear_and_check(void) {
    for (int attempt = 1; attempt <= PM_INT_CLEAR_ATTEMPTS; attempt++) {
        uint8_t in0 = 0, in1 = 0;
        esp_err_t err = tca9555_keys_read_inputs(&in0, &in1);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "NGU SAU: doc InputPort TCA9555 de xoa INT "
                          "loi %s (lan %d/%d) — khong chac chan INT "
                          "sach", esp_err_to_name(err), attempt,
                     PM_INT_CLEAR_ATTEMPTS);
            return false;
        }
        int level = gpio_get_level(PM_WAKE_GPIO);
        ESP_LOGI(TAG, "NGU SAU: xoa INT lan %d/%d: InputPort0=0x%02X "
                      "InputPort1=0x%02X -> GPIO%d (INT) = %d",
                 attempt, PM_INT_CLEAR_ATTEMPTS, in0, in1,
                 (int)PM_WAKE_GPIO, level);
        if (level != 0) {
            return true;
        }
        if (attempt < PM_INT_CLEAR_ATTEMPTS) {
            vTaskDelay(pdMS_TO_TICKS(PM_INT_CLEAR_STEP_MS));
        }
    }
    ESP_LOGE(TAG, "NGU SAU: chan INT expander (GPIO%d) VAN THAP sau "
                  "%d lan doc port trong ~%d ms — HUY ngu sau lan "
                  "nay (khong ngu voi wake source dang kich hoat)",
             (int)PM_WAKE_GPIO, PM_INT_CLEAR_ATTEMPTS,
             PM_INT_CLEAR_ATTEMPTS * PM_INT_CLEAR_STEP_MS);
    return false;
}

static bool s_force_sleep;
void powerman_force_next_sleep(void) { s_force_sleep = true; }

void powerman_enter_deep_sleep(void) {
    /* Chan cuoi (28/11): nguon ngoai xuat hien sau lan poll cuoi
     * thi huy ngu sau — khong ngu khi dang cam USB/sac. Lenh serial
     * 'Z' (03/12) bo qua chan nay mot lan de bat log luc thuc day. */
    bool forced = s_force_sleep;
    s_force_sleep = false;
    if (s_external_power && !forced) {
        ESP_LOGW(TAG, "NGU SAU bi huy: dang co nguon ngoai");
        abort_deep_sleep();
        return;
    }
    uint32_t idle_s = powerman_idle_seconds();
    ESP_LOGI(TAG, "NGU SAU: chuan bi vao esp_deep_sleep sau %lu s "
                  "idle; wake source = ext1 GPIO%d (INT expander "
                  "TCA9555, ANY_LOW) — chi POWER danh thuc (VOL la output)",
             (unsigned long)idle_s, (int)PM_WAKE_GPIO);

    frontlight_off();
    if (panel_power_is_on()) {
        panel_power_off();
    }

    /* Tam dung hai task nen doc I2C (tca_keys + ft6336u, priority 5) va
     * tat ngat GPIO2/GPIO5 truoc khi doi Config expander va goi
     * esp_deep_sleep_start(), tranh chen giao dich I2C giua chung (co the
     * khien slave giu SDA=GPIO0 thap -> chip vao download mode). */
    tca9555_keys_suspend_for_sleep();
    ft6336u_suspend_for_sleep();

    /* KHONG cat VOUT truoc ngu sau (Nae 30/11, go P1 cua lan panel-fix):
     * dpReader 1.6.5 giu P1.4/VOUT o muc 1 qua ngu sau "de tranh reset sut
     * ap" (prepare_key_wake giu bit 0x14). Rail HV cua panel da tat o
     * panel_power_off() phia tren. */
    /* P2 (lan panel-fix): dua expander ve trang thai ngu xac dinh
     * TRUOC khi xoa INT + arm ext1, de khong chan nao tha noi qua
     * ngu sau (vu 28/11: TCA9555 roi ve POR). Loi thi log va di
     * tiep: cau hinh chuan duoc panel_expander_prepare() khoi phuc
     * o present dau tien sau boot. */
    esp_err_t perr = panel_expander_sleep_prepare();
    if (perr != ESP_OK) {
        ESP_LOGW(TAG, "P2: chuan bi expander ngu loi %s — van tiep "
                      "tuc ngu sau", esp_err_to_name(perr));
    }

    /* Xoa INT treo + chac chan chan INT dang CAO truoc khi arm
     * ext1 (xem powerman_int_clear_and_check). */
    if (!powerman_int_clear_and_check()) {
        if (panel_expander_prepare() == ESP_OK) {
            panel_power_off();
        }
        ft6336u_resume_from_sleep();
        tca9555_keys_resume_from_sleep();
        abort_deep_sleep();
        return;
    }

    /* GPIO2 la RTC IO: cau hinh input + pullup noi (chan INT cua
     * expander la open-drain active-low). Pullup duoc giu trong luc
     * ngu bang co che HOLD cua RTC khi domain RTC_PERIPH tat (ghi
     * chu trong esp_sleep.h cua IDF v6.1). */
    bool rtc_inited = false;
    esp_err_t err = rtc_gpio_init(PM_WAKE_GPIO);
    if (err == ESP_OK) {
        rtc_inited = true;
        rtc_gpio_set_direction(PM_WAKE_GPIO, RTC_GPIO_MODE_INPUT_ONLY);
        rtc_gpio_pullup_en(PM_WAKE_GPIO);
        rtc_gpio_pulldown_dis(PM_WAKE_GPIO);
    } else {
        ESP_LOGW(TAG, "rtc_gpio_init(GPIO%d) loi %s — van thu ext1",
                 (int)PM_WAKE_GPIO, esp_err_to_name(err));
    }
    err = esp_sleep_enable_ext1_wakeup_io(1ULL << PM_WAKE_GPIO,
                                          ESP_EXT1_WAKEUP_ANY_LOW);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_sleep_enable_ext1_wakeup_io loi %s — HUY "
                      "ngu sau lan nay de tranh may ngu khong day duoc",
                 esp_err_to_name(err));
        /* Khoi phuc GPIO2 (nha khoi RTC IO) + expander + cac task quet
         * truoc khi quay lai AWAKE. */
        if (rtc_inited) {
            (void)rtc_gpio_deinit(PM_WAKE_GPIO);
        }
        if (panel_expander_prepare() == ESP_OK) {
            panel_power_off();
        }
        ft6336u_resume_from_sleep();
        tca9555_keys_resume_from_sleep();
        abort_deep_sleep();
        return;
    }
    ESP_LOGI(TAG, "NGU SAU: ext1 san sang (mask=0x%llx) — "
                  "esp_deep_sleep_start()",
             (unsigned long long)(1ULL << PM_WAKE_GPIO));
    esp_deep_sleep_start();
    /* Không bao giờ tới đây. */
}

void powerman_log_wakeup_cause(void) {
    uint32_t causes = esp_sleep_get_wakeup_causes();
    /* Doc ca ext1 status mask du nguyen nhan la gi: ham cua IDF chi
     * tra khac 0 khi lan tinh truoc dung la ext1, nen dong log nay
     * phan xu dut diem chan nao da danh thuc (sua loi 26/11: ban cu
     * chi log mask khi bit EXT1 khop, con reset kieu khac chi thay
     * "causes=0x1" mo ho — 0x1 la BIT(ESP_SLEEP_WAKEUP_UNDEFINED),
     * tuc reset KHONG phai wake tu deep sleep). */
    uint64_t ext1_pins = esp_sleep_get_ext1_wakeup_status();
    if (causes & (1U << ESP_SLEEP_WAKEUP_EXT1)) {
        ESP_LOGI(TAG, "boot: WAKE TU DEEP SLEEP — ext1, chan da keo: "
                      "mask=0x%llx (GPIO%d = INT expander: nut "
                      "POWER); causes=0x%lx",
                 (unsigned long long)ext1_pins, (int)PM_WAKE_GPIO,
                 (unsigned long)causes);
    } else if (causes == 0 ||
               causes == (1U << ESP_SLEEP_WAKEUP_UNDEFINED)) {
        ESP_LOGI(TAG, "boot: boot lanh / reset thuong (KHONG phai "
                      "wake tu deep sleep), causes=0x%lx, "
                      "ext1_status=0x%llx",
                 (unsigned long)causes,
                 (unsigned long long)ext1_pins);
    } else {
        ESP_LOGI(TAG, "boot: wake tu sleep, causes=0x%lx, "
                      "ext1_status=0x%llx",
                 (unsigned long)causes,
                 (unsigned long long)ext1_pins);
    }
}
