/*
 * SPDX-FileCopyrightText: 2026 mindreset
 * SPDX-License-Identifier: Apache-2.0
 *
 * usb_msc.c — Port tu kiikoread-s31 (Apache-2.0):
 *   - boards/metalio47/src/main/apps/usb_storage.c
 *   - components/metalio_hw/metalio_usb.c
 *   - components/metalio_hw/metalio_hw.c (metalio_ana_sw, release hold SD)
 *
 * S31 USJ/UTMI la hai khoi doc lap; GPIO36 chi chuyen tuyen vat ly
 * tren board (HIGH = USB-Serial-JTAG, LOW = UTMI/OTG HS), khong dung
 * chung PHY kieu ESP32-S3.
 *
 * Nguyen tac port:
 *   1. auto_mount_off = 1: firmware va host tuyet doi khong mount
 *      the cung luc, ke ca khi host eject; do_not_format = true.
 *   2. Theo b780ad17 (da chay tren Mac mini + board that): giu cau hinh
 *      chuan TINYUSB_DEFAULT_CONFIG, nhung sau tinyusb_driver_install can
 *      bat GOTGCTL VBUS/B-session override (dcd_init xoa override) va ep
 *      DCFG.DSPD=1 (Full Speed tren UTMI PHY, tranh loi control sau
 *      SET_ADDRESS o High Speed). Ghi MSC_EV_INSTALLED truoc override de
 *      giu bang chung bsesvld tho.
 *   3. Tat ESP_LOG* khi GPIO36=LOW de console phu USB_SERIAL_JTAG
 *      khong nghen TX FIFO lam treo UI/nut Back va task TinyUSB; giu
 *      vet chan doan chi-doc o RTC RAM de dump ra log + /sdcard.
 *   4. Thoat an toan: tud_disconnect -> cho nha mount -> retry
 *      delete_storage -> uninstall TinyUSB -> uninstall MSC -> tra
 *      GPIO36 HIGH -> free card. Co timeout 20 s neu khong co host,
 *      bat host eject (START STOP UNIT via --wrap) va timeout 3 phut
 *      neu khong co lenh READ/WRITE.
 */
#include "usb_msc.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "class/msc/msc_device.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "library.h" /* LIB_MOUNT_POINT, storage_* */
#include "metalio_4plus.h"
#include "sdmmc_cmd.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "tinyusb_msc.h"

static const char *TAG = "usb_msc";

#define USB_ROUTE_GPIO GPIO_NUM_36
#define MSC_ASC_MEDIUM_NOT_PRESENT 0x3A

/* ------------------------------------------------------------------ */
/* Doc chi-doc thanh ghi DWC2 (USB OTG HS, base 0x20300000 tren S31)  */
/* phuc vu vet chan doan RTC RAM — KHONG ghi thanh ghi DWC2.          */
/* ------------------------------------------------------------------ */
#define DWC2_REG(off) (*(volatile uint32_t *)(0x20300000UL + (off)))
#define DWC2_GOTGCTL DWC2_REG(0x000)
#define DWC2_GINTSTS DWC2_REG(0x014)
#define DWC2_DCFG DWC2_REG(0x800)
#define DWC2_DCTL DWC2_REG(0x804)
#define DWC2_DSTS DWC2_REG(0x808)

#define GOTGCTL_VBVALIDOVEN (1u << 2)
#define GOTGCTL_VBVALIDOVAL (1u << 3)
#define GOTGCTL_BVALIDOVEN (1u << 6)
#define GOTGCTL_BVALIDOVAL (1u << 7)
#define GOTGCTL_OVERRIDES \
    (GOTGCTL_VBVALIDOVEN | GOTGCTL_VBVALIDOVAL | \
     GOTGCTL_BVALIDOVEN | GOTGCTL_BVALIDOVAL)
#define GOTGCTL_BSESVLD (1u << 19)
#define DCTL_SDIS (1u << 1)
#define DCFG_DEVADDR(v) (((v) >> 4) & 0x7fu)

/* ------------------------------------------------------------------ */
/* Vet chan doan MSC — ring buffer o RTC RAM                          */
/* ------------------------------------------------------------------ */
enum {
    MSC_EV_ROUTE_INIT = 1,
    MSC_EV_BOOT_LEFTOVER,
    MSC_EV_SESSION_BEGIN,
    MSC_EV_FLIP_OTG,
    MSC_EV_INSTALLED,
    MSC_EV_OVERRIDE_ON,
    MSC_EV_FS_FORCED,
    MSC_EV_TICK,
    MSC_EV_ATTACHED,
    MSC_EV_DETACHED,
    MSC_EV_SUSPENDED,
    MSC_EV_RESUMED,
    MSC_EV_MSC_EVENT,
    MSC_EV_EJECTED,
    MSC_EV_NO_HOST_TIMEOUT,
    MSC_EV_IDLE_TIMEOUT,
    MSC_EV_STOP_BEGIN,
    MSC_EV_OVERRIDE_OFF,
    MSC_EV_FLIP_SERIAL,
    MSC_EV_STOP_END,
};

typedef struct {
    uint32_t t_ms;
    uint32_t ev_aux; /* bit0..7: ev, bit8..15: aux, bit16..23: gpio36,
                        bit24: tud_mounted */
    uint32_t gotgctl;
    uint32_t gintsts;
    uint32_t dcfg;
    uint32_t dctl;
    uint32_t dsts;
} msc_diag_rec_t;

#define MSC_DIAG_MAGIC 0x4D534344u /* "MSCD" */
#define MSC_DIAG_CAP 64

typedef struct {
    uint32_t magic;
    uint32_t session;
    uint32_t head;
    uint32_t total;
    bool dumped;
    /* Dem lenh SCSI host gui (vong 4): biet macOS dung o buoc nao khi
     * thay thiet bi ma khong hien o dia (khong IOMedia). */
    uint32_t n_inquiry, n_tur_ok, n_tur_fail, n_capacity, n_other;
    uint32_t cap_blocks, cap_bsize, last_other_op;
    uint32_t loop_beat; /* main loop con chay trong phien khong */
    msc_diag_rec_t rec[MSC_DIAG_CAP];
} msc_diag_store_t;

static RTC_DATA_ATTR msc_diag_store_t s_diag;
static portMUX_TYPE s_diag_mux = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_io_mux = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_dwc2_live;
static esp_timer_handle_t s_diag_timer;
static int s_post_dump_left;
static int64_t s_post_dump_next_us;

static sdmmc_card_t *s_card;
static tinyusb_msc_storage_handle_t s_storage;
static bool s_host_ready;
static bool s_msc_ready;
static bool s_usb_ready;
static bool s_active;
static bool s_cleanup_pending;
static int64_t s_start_us;
static int64_t s_last_io_us;
static uint32_t s_read_ops;
static uint32_t s_write_ops;
static volatile bool s_attached;
static volatile bool s_ever_attached;
static volatile bool s_ejected;
static volatile bool s_ejected_seen;
static volatile bool s_detached;
static volatile bool s_error;
static bool s_no_host_fired;
static bool s_idle_fired;

static const char *msc_ev_name(uint32_t ev) {
    switch (ev) {
        case MSC_EV_ROUTE_INIT: return "ROUTE_INIT";
        case MSC_EV_BOOT_LEFTOVER: return "BOOT_LEFTOVER";
        case MSC_EV_SESSION_BEGIN: return "SESSION_BEGIN";
        case MSC_EV_FLIP_OTG: return "FLIP_OTG";
        case MSC_EV_INSTALLED: return "INSTALLED";
        case MSC_EV_OVERRIDE_ON: return "OVERRIDE_ON";
        case MSC_EV_FS_FORCED: return "FS_FORCED";
        case MSC_EV_TICK: return "TICK";
        case MSC_EV_ATTACHED: return "ATTACHED";
        case MSC_EV_DETACHED: return "DETACHED";
        case MSC_EV_SUSPENDED: return "SUSPENDED";
        case MSC_EV_RESUMED: return "RESUMED";
        case MSC_EV_MSC_EVENT: return "MSC_EVENT";
        case MSC_EV_EJECTED: return "EJECTED";
        case MSC_EV_NO_HOST_TIMEOUT: return "NO_HOST_TMO";
        case MSC_EV_IDLE_TIMEOUT: return "IDLE_TMO";
        case MSC_EV_STOP_BEGIN: return "STOP_BEGIN";
        case MSC_EV_OVERRIDE_OFF: return "OVERRIDE_OFF";
        case MSC_EV_FLIP_SERIAL: return "FLIP_SERIAL";
        case MSC_EV_STOP_END: return "STOP_END";
        default: return "?";
    }
}

static void diag_rec(uint32_t ev, uint32_t aux, int gpio_aux) {
    uint32_t gotgctl = 0xFFFFFFFFu, gintsts = 0xFFFFFFFFu;
    uint32_t dcfg = 0xFFFFFFFFu, dctl = 0xFFFFFFFFu, dsts = 0xFFFFFFFFu;
    if (s_dwc2_live) {
        gotgctl = DWC2_GOTGCTL;
        gintsts = DWC2_GINTSTS;
        dcfg = DWC2_DCFG;
        dctl = DWC2_DCTL;
        dsts = DWC2_DSTS;
    }
    bool mounted = s_usb_ready && tud_mounted();
    uint32_t ev_aux = (ev & 0xffu) | ((aux & 0xffu) << 8) |
                      (((uint32_t)(gpio_aux < 0 ? 0xff : gpio_aux)) << 16) |
                      ((mounted ? 1u : 0u) << 24);
    portENTER_CRITICAL(&s_diag_mux);
    if (s_diag.magic != MSC_DIAG_MAGIC) {
        memset(&s_diag, 0, sizeof(s_diag));
        s_diag.magic = MSC_DIAG_MAGIC;
    }
    msc_diag_rec_t *r = &s_diag.rec[s_diag.head];
    r->t_ms = (uint32_t)(esp_timer_get_time() / 1000);
    r->ev_aux = ev_aux;
    r->gotgctl = gotgctl;
    r->gintsts = gintsts;
    r->dcfg = dcfg;
    r->dctl = dctl;
    r->dsts = dsts;
    s_diag.head = (s_diag.head + 1) % MSC_DIAG_CAP;
    s_diag.total++;
    portEXIT_CRITICAL(&s_diag_mux);
}

static void diag_timer_cb(void *arg) {
    (void)arg;
    diag_rec(MSC_EV_TICK, 0, gpio_get_level(USB_ROUTE_GPIO));
    /* 02/12: may ket o phien USB >9 phut, idle 3 phut khong ban — vong
     * chinh (noi goi usb_msc_take_*) da dung. Mat cong serial nen khong
     * reset tu xa duoc; timer nay chay o task esp_timer, doc lap vong
     * chinh. loop_beat dung yen 60 s trong phien -> khoi dong lai, vet
     * RTC (gom dem SCSI) con nguyen va duoc in ra o lan boot sau. */
    static uint32_t last_beat;
    static int stuck_ticks;
    if (!s_active || s_cleanup_pending) {
        stuck_ticks = 0;
        return;
    }
    if (s_diag.loop_beat != last_beat) {
        last_beat = s_diag.loop_beat;
        stuck_ticks = 0;
    } else if (++stuck_ticks >= 30) { /* 30 x 2 s */
        diag_rec(MSC_EV_STOP_BEGIN, 0xEE, -1);
        esp_restart();
    }
}

typedef void (*diag_emit_fn)(void *ctx, const char *line);

static void diag_emit_log(void *ctx, const char *line) {
    (void)ctx;
    ESP_LOGI(TAG, "%s", line);
}

static void diag_dump_to(diag_emit_fn emit, void *ctx) {
    char line[256];
    if (s_diag.magic != MSC_DIAG_MAGIC || s_diag.total == 0) {
        emit(ctx, "MSC DIAG: chua co vet nao duoc ghi");
        return;
    }
    uint32_t n = s_diag.total < MSC_DIAG_CAP ? s_diag.total : MSC_DIAG_CAP;
    uint32_t start = (s_diag.head + MSC_DIAG_CAP - n) % MSC_DIAG_CAP;
    snprintf(line, sizeof(line),
             "MSC DIAG: phien %u, %u record (in %u cuoi) — cot: "
             "t_ms ev aux gpio mounted | GOTGCTL(bsesvld) "
             "GINTSTS DCFG(devaddr) DCTL(sdis) DSTS(enumspd)",
             (unsigned)s_diag.session, (unsigned)s_diag.total, (unsigned)n);
    emit(ctx, line);
    snprintf(line, sizeof(line),
             "MSC SCSI: inquiry=%u tur_ok=%u tur_fail=%u capacity=%u "
             "(blocks=%u bsize=%u) other=%u (op cuoi=0x%02x) "
             "read=%u write=%u loop_beat=%u",
             (unsigned)s_diag.n_inquiry, (unsigned)s_diag.n_tur_ok,
             (unsigned)s_diag.n_tur_fail, (unsigned)s_diag.n_capacity,
             (unsigned)s_diag.cap_blocks, (unsigned)s_diag.cap_bsize,
             (unsigned)s_diag.n_other, (unsigned)s_diag.last_other_op,
             (unsigned)s_read_ops, (unsigned)s_write_ops,
             (unsigned)s_diag.loop_beat);
    emit(ctx, line);
    for (uint32_t i = 0; i < n; i++) {
        const msc_diag_rec_t *r = &s_diag.rec[(start + i) % MSC_DIAG_CAP];
        uint32_t ev = r->ev_aux & 0xffu;
        uint32_t aux = (r->ev_aux >> 8) & 0xffu;
        uint32_t gpio = (r->ev_aux >> 16) & 0xffu;
        uint32_t mounted = (r->ev_aux >> 24) & 1u;
        bool regs_live = (r->gotgctl != 0xFFFFFFFFu ||
                          r->gintsts != 0xFFFFFFFFu ||
                          r->dcfg != 0xFFFFFFFFu ||
                          r->dctl != 0xFFFFFFFFu ||
                          r->dsts != 0xFFFFFFFFu);
        char bses_s[4], addr_s[6], sdis_s[4], spd_s[4];
        if (regs_live) {
            snprintf(bses_s, sizeof(bses_s), "%u",
                     (unsigned)((r->gotgctl & GOTGCTL_BSESVLD) ? 1 : 0));
            snprintf(addr_s, sizeof(addr_s), "%u",
                     (unsigned)DCFG_DEVADDR(r->dcfg));
            snprintf(sdis_s, sizeof(sdis_s), "%u",
                     (unsigned)((r->dctl & DCTL_SDIS) ? 1 : 0));
            snprintf(spd_s, sizeof(spd_s), "%u",
                     (unsigned)((r->dsts >> 1) & 0x3u));
        } else {
            strcpy(bses_s, "-");
            strcpy(addr_s, "-");
            strcpy(sdis_s, "-");
            strcpy(spd_s, "-");
        }
        snprintf(line, sizeof(line),
                 "  [%3u] t=%u %-13s aux=%u gpio=%s mounted=%u | "
                 "gotgctl=%08x bsesvld=%s | gintsts=%08x | "
                 "dcfg=%08x addr=%s | dctl=%08x sdis=%s | dsts=%08x spd=%s",
                 (unsigned)i, (unsigned)r->t_ms, msc_ev_name(ev),
                 (unsigned)aux,
                 gpio == 0xff ? "-" : (gpio ? "1" : "0"),
                 (unsigned)mounted, (unsigned)r->gotgctl, bses_s,
                 (unsigned)r->gintsts, (unsigned)r->dcfg, addr_s,
                 (unsigned)r->dctl, sdis_s, (unsigned)r->dsts, spd_s);
        emit(ctx, line);
    }
}

void usb_msc_diag_dump(void) {
    diag_dump_to(diag_emit_log, NULL);
    if (s_diag.magic == MSC_DIAG_MAGIC && s_diag.total > 0) {
        s_diag.dumped = true;
    }
}

typedef struct {
    bool ok;
} diag_file_ctx_t;

static void diag_emit_file(void *vctx, const char *line) {
    diag_file_ctx_t *ctx = (diag_file_ctx_t *)vctx;
    if (!ctx->ok) {
        return;
    }
    if (!storage_write((const uint8_t *)line, (int)strlen(line)) ||
        !storage_write((const uint8_t *)"\n", 1)) {
        ctx->ok = false;
    }
}

esp_err_t usb_msc_diag_save_to_file(void) {
    static const char *path = LIB_MOUNT_POINT "/msc-diag.txt";
    bool valid = (s_diag.magic == MSC_DIAG_MAGIC);
    if (!storage_begin(path)) {
        ESP_LOGW(TAG, "MSC DIAG: mo phien ghi %s THAT BAI (errno=%d)",
                 path, storage_last_errno());
        return ESP_FAIL;
    }
    diag_file_ctx_t ctx = {.ok = true};
    char hdr[192];
    snprintf(hdr, sizeof(hdr),
             "# msc-diag — uptime %llu s, epoch %lld, phien %u, "
             "tong %u record, read=%u, write=%u",
             (unsigned long long)(esp_timer_get_time() / 1000000),
             (long long)time(NULL),
             valid ? (unsigned)s_diag.session : 0u,
             valid ? (unsigned)s_diag.total : 0u,
             (unsigned)s_read_ops, (unsigned)s_write_ops);
    diag_emit_file(&ctx, hdr);
    diag_dump_to(diag_emit_file, &ctx);
    bool committed = storage_end(ctx.ok);
    if (!committed || !ctx.ok) {
        ESP_LOGW(TAG, "MSC DIAG: ghi %s THAT BAI (errno=%d)", path,
                 storage_last_errno());
        return ESP_FAIL;
    }
    if (valid && s_diag.total > 0) {
        s_diag.dumped = true;
    }
    ESP_LOGI(TAG, "MSC DIAG: da ghi vet vao %s", path);
    return ESP_OK;
}

void usb_msc_diag_dump_saved_file(void) {
    static const char *path = LIB_MOUNT_POINT "/msc-diag.txt";
    static const char *old_path = LIB_MOUNT_POINT "/msc-diag.txt.old";
    FILE *f = fopen(path, "r");
    if (!f) {
        return;
    }
    ESP_LOGI(TAG, "MSC DIAG [boot]: phat hien %s tu phien truoc — in log:",
             path);
    char line[280];
    while (fgets(line, sizeof(line), f) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        ESP_LOGI(TAG, "MSC DIAG [file]: %s", line);
    }
    fclose(f);
    unlink(old_path);
    if (rename(path, old_path) == 0) {
        ESP_LOGI(TAG, "MSC DIAG [boot]: da doi ten %s -> %s", path, old_path);
    } else {
        ESP_LOGW(TAG, "MSC DIAG [boot]: doi ten %s -> %s that bai",
                 path, old_path);
    }
}

void usb_msc_diag_poll_post_dump(void) {
    if (s_active || s_post_dump_left <= 0) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    if (now_us < s_post_dump_next_us) {
        return;
    }
    int lap = 16 - s_post_dump_left;
    s_post_dump_left--;
    s_post_dump_next_us = now_us + 2000000LL;
    ESP_LOGI(TAG, "MSC DIAG [lap %d/15 sau phien]:", lap);
    usb_msc_diag_dump();
}

/* ------------------------------------------------------------------ */
/* Cong tac dinh tuyen USB GPIO36 (theo metalio_usb.c kiikoread-s31)  */
/* ------------------------------------------------------------------ */
static esp_err_t usb_route_to_serial(void) {
    gpio_set_level(USB_ROUTE_GPIO, 1);
    esp_err_t err = gpio_hold_dis(USB_ROUTE_GPIO);
    gpio_set_level(USB_ROUTE_GPIO, 1);
    int lvl = gpio_get_level(USB_ROUTE_GPIO);
    if (err == ESP_OK && lvl != 0) {
        err = gpio_hold_en(USB_ROUTE_GPIO);
    } else if (err == ESP_OK) {
        err = ESP_ERR_INVALID_STATE;
    }
    diag_rec(MSC_EV_FLIP_SERIAL, 0, lvl);
    esp_log_level_set("*", (esp_log_level_t)CONFIG_LOG_DEFAULT_LEVEL);
    ESP_LOGI(TAG, "USB route: GPIO36 -> HIGH (cong ve USB-Serial-JTAG, "
                  "doc lai=%d, err=%s)",
             lvl, esp_err_to_name(err));
    return err;
}

static esp_err_t usb_route_to_otg(void) {
    /* Log truoc khi tat console va lat cong tac sang UTMI/OTG. */
    ESP_LOGI(TAG, "USB route: GPIO36 -> LOW (nha cong cho UTMI/OTG, "
                  "console serial tam mat trong phien MSC)");
    esp_log_level_set("*", ESP_LOG_NONE);
    esp_err_t err = gpio_hold_dis(USB_ROUTE_GPIO);
    if (err != ESP_OK) {
        esp_log_level_set("*", (esp_log_level_t)CONFIG_LOG_DEFAULT_LEVEL);
        ESP_LOGE(TAG, "USB route: gpio_hold_dis GPIO36 loi %s",
                 esp_err_to_name(err));
        return err;
    }
    gpio_set_level(USB_ROUTE_GPIO, 0);
    int lvl = gpio_get_level(USB_ROUTE_GPIO);
    diag_rec(MSC_EV_FLIP_OTG, 0, lvl);
    if (lvl != 0) {
        (void)usb_route_to_serial();
        ESP_LOGE(TAG, "USB route: GPIO36 khong xuong LOW (doc lai=%d)", lvl);
        return ESP_ERR_INVALID_STATE;
    }
    /* Cho host thay ngat sach Serial-JTAG truoc khi OTG bat pull-up. */
    vTaskDelay(pdMS_TO_TICKS(100));
    return ESP_OK;
}

esp_err_t usb_msc_route_init(void) {
    if (s_diag.magic == MSC_DIAG_MAGIC && s_diag.total > 0 &&
        !s_diag.dumped) {
        ESP_LOGW(TAG, "MSC DIAG: phien truoc chua kip dump — in vet "
                      "con sot trong RTC RAM");
        diag_rec(MSC_EV_BOOT_LEFTOVER, 0, -1);
        usb_msc_diag_dump();
    }
    /* Dat muc truoc gpio_config, dung INPUT_OUTPUT + PULLUP de doc lai duoc
     * muc chan that, roi nha hold cu va giu HIGH qua host reset. */
    gpio_set_level(USB_ROUTE_GPIO, 1);
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << USB_ROUTE_GPIO,
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "USB route: gpio_config GPIO36 loi %s",
                 esp_err_to_name(err));
        return err;
    }
    gpio_hold_dis(USB_ROUTE_GPIO);
    gpio_set_level(USB_ROUTE_GPIO, 1);
    gpio_hold_en(USB_ROUTE_GPIO);
    int lvl = gpio_get_level(USB_ROUTE_GPIO);
    ESP_LOGI(TAG, "USB route: GPIO36 init INPUT_OUTPUT HIGH (duong "
                  "Serial-JTAG — trang thai thuong, doc lai=%d)",
             lvl);
    diag_rec(MSC_EV_ROUTE_INIT, 0, lvl);
    return (lvl != 0) ? ESP_OK : ESP_ERR_INVALID_STATE;
}

/* ------------------------------------------------------------------ */
/* Callbacks TinyUSB (chay trong task TinyUSB — khong log qua USJ)     */
/* ------------------------------------------------------------------ */
static inline void msc_touch_io(bool count_op, bool is_write) {
    int64_t now_us = esp_timer_get_time();
    portENTER_CRITICAL(&s_io_mux);
    s_last_io_us = now_us;
    if (count_op) {
        if (is_write) {
            s_write_ops++;
        } else {
            s_read_ops++;
        }
    }
    portEXIT_CRITICAL(&s_io_mux);
}

/* Linker --wrap boc cac callback manh trong esp_tinyusb/tinyusb_msc.c
 * ma khong sua managed_components: bat START STOP UNIT (load_eject=1,
 * start=0) cua macOS/host va theo doi thoi diem READ(10)/WRITE(10) cuoi. */
bool __real_tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition,
                                   bool start, bool load_eject);
bool __wrap_tud_msc_start_stop_cb(uint8_t lun, uint8_t power_condition,
                                   bool start, bool load_eject) {
    bool ok = __real_tud_msc_start_stop_cb(lun, power_condition, start,
                                           load_eject);
    if (load_eject && !start && s_active && !s_cleanup_pending) {
        s_ejected = true;
        s_ejected_seen = true;
        diag_rec(MSC_EV_EJECTED, lun, -1);
    }
    return ok;
}

bool __real_tud_msc_test_unit_ready_cb(uint8_t lun);
bool __wrap_tud_msc_test_unit_ready_cb(uint8_t lun) {
    /* Khi auto_mount_off=1, mount_point giu nguyen MOUNT_USB sau eject;
     * tra NOT READY (0x3A) neu host hoi tiep trong luc cho stop(). */
    if (s_ejected_seen || s_cleanup_pending) {
        tud_msc_set_sense(lun, SCSI_SENSE_NOT_READY,
                          MSC_ASC_MEDIUM_NOT_PRESENT, 0x00);
        s_diag.n_tur_fail++;
        return false;
    }
    bool ok = __real_tud_msc_test_unit_ready_cb(lun);
    if (ok) {
        s_diag.n_tur_ok++;
    } else {
        s_diag.n_tur_fail++;
    }
    return ok;
}

/* TinyUSB goi tud_msc_inquiry2_cb() truoc tud_msc_inquiry_cb() trong
 * msc_device.c:796; ca hai deu co stub WEAK trong cung object file nen
 * --wrap=tud_msc_inquiry_cb vo hieu. esp_tinyusb khong dinh nghia
 * tud_msc_inquiry2_cb, nen dinh nghia ham manh o day se thang stub weak
 * va tra thang ten "Metalio / E-Ink 4 Plus" ma khong sua managed_components. */
uint32_t tud_msc_inquiry2_cb(uint8_t lun, scsi_inquiry_resp_t *inquiry_resp,
                             uint32_t bufsize) {
    (void)lun;
    if (!inquiry_resp || bufsize < sizeof(*inquiry_resp)) {
        return 0;
    }
    /* Truong SCSI dem bang dau cach, khong ket thuc bang NUL. */
    memset(inquiry_resp->vendor_id, ' ', sizeof(inquiry_resp->vendor_id));
    memset(inquiry_resp->product_id, ' ', sizeof(inquiry_resp->product_id));
    memset(inquiry_resp->product_rev, ' ', sizeof(inquiry_resp->product_rev));
    memcpy(inquiry_resp->vendor_id, "Metalio", 7);
    memcpy(inquiry_resp->product_id, "E-Ink 4 Plus", 12);
    memcpy(inquiry_resp->product_rev, "1.0", 3);
    s_diag.n_inquiry++;
    return (uint32_t)sizeof(*inquiry_resp);
}

void __real_tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count,
                                uint16_t *block_size);
void __wrap_tud_msc_capacity_cb(uint8_t lun, uint32_t *block_count,
                                uint16_t *block_size) {
    __real_tud_msc_capacity_cb(lun, block_count, block_size);
    s_diag.n_capacity++;
    s_diag.cap_blocks = *block_count;
    s_diag.cap_bsize = *block_size;
}

int32_t __real_tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16],
                               void *buffer, uint16_t bufsize);
int32_t __wrap_tud_msc_scsi_cb(uint8_t lun, uint8_t const scsi_cmd[16],
                               void *buffer, uint16_t bufsize) {
    s_diag.n_other++;
    s_diag.last_other_op = scsi_cmd[0];
    return __real_tud_msc_scsi_cb(lun, scsi_cmd, buffer, bufsize);
}

int32_t __real_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                 void *buffer, uint32_t bufsize);
int32_t __wrap_tud_msc_read10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                 void *buffer, uint32_t bufsize) {
    if (s_active && !s_cleanup_pending) {
        msc_touch_io(true, false);
    }
    int32_t ret = __real_tud_msc_read10_cb(lun, lba, offset, buffer, bufsize);
    if (s_active && !s_cleanup_pending) {
        msc_touch_io(false, false);
    }
    return ret;
}

int32_t __real_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                  uint8_t *buffer, uint32_t bufsize);
int32_t __wrap_tud_msc_write10_cb(uint8_t lun, uint32_t lba, uint32_t offset,
                                  uint8_t *buffer, uint32_t bufsize) {
    if (s_active && !s_cleanup_pending) {
        msc_touch_io(true, true);
    }
    int32_t ret = __real_tud_msc_write10_cb(lun, lba, offset, buffer, bufsize);
    if (s_active && !s_cleanup_pending) {
        msc_touch_io(false, true);
    }
    return ret;
}

static void usb_event_cb(tinyusb_event_t *event, void *arg) {
    (void)arg;
    switch (event->id) {
        case TINYUSB_EVENT_ATTACHED:
            s_attached = true;
            s_ever_attached = true;
            portENTER_CRITICAL(&s_io_mux);
            if (s_last_io_us == 0) {
                s_last_io_us = esp_timer_get_time();
            }
            portEXIT_CRITICAL(&s_io_mux);
            diag_rec(MSC_EV_ATTACHED, event->rhport, -1);
            break;
        case TINYUSB_EVENT_DETACHED:
            s_attached = false;
            s_detached = true;
            diag_rec(MSC_EV_DETACHED, event->rhport, -1);
            break;
#ifdef CONFIG_TINYUSB_SUSPEND_CALLBACK
        case TINYUSB_EVENT_SUSPENDED:
            diag_rec(MSC_EV_SUSPENDED, 0, -1);
            break;
#endif
#ifdef CONFIG_TINYUSB_RESUME_CALLBACK
        case TINYUSB_EVENT_RESUMED:
            diag_rec(MSC_EV_RESUMED, 0, -1);
            break;
#endif
        default:
            break;
    }
}

static void msc_event_cb(tinyusb_msc_storage_handle_t handle,
                         tinyusb_msc_event_t *event, void *arg) {
    (void)handle;
    (void)arg;
    diag_rec(MSC_EV_MSC_EVENT, (uint32_t)event->id, -1);
    if (event->id == TINYUSB_MSC_EVENT_MOUNT_FAILED ||
        event->id == TINYUSB_MSC_EVENT_FORMAT_REQUIRED ||
        event->id == TINYUSB_MSC_EVENT_FORMAT_FAILED) {
        s_error = true;
    }
}

/* ------------------------------------------------------------------ */
/* SDMMC doc lap (1-bit nhu library.c) + nha hold chan SD              */
/* ------------------------------------------------------------------ */
static void sd_release_hold(void) {
    gpio_hold_dis((gpio_num_t)BOARD_SD_CLK_GPIO);
    gpio_hold_dis((gpio_num_t)BOARD_SD_CMD_GPIO);
    gpio_hold_dis((gpio_num_t)BOARD_SD_D0_GPIO);
}

static esp_err_t card_init_standalone(void) {
    sd_release_hold();
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; /* 20 MHz nhu kiikoread & library */
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = (gpio_num_t)BOARD_SD_CLK_GPIO;
    slot.cmd = (gpio_num_t)BOARD_SD_CMD_GPIO;
    slot.d0 = (gpio_num_t)BOARD_SD_D0_GPIO;
    slot.d1 = GPIO_NUM_NC;
    slot.d2 = GPIO_NUM_NC;
    slot.d3 = GPIO_NUM_NC;
    slot.d4 = GPIO_NUM_NC;
    slot.d5 = GPIO_NUM_NC;
    slot.d6 = GPIO_NUM_NC;
    slot.d7 = GPIO_NUM_NC;
    slot.cd = SDMMC_SLOT_NO_CD;
    slot.wp = SDMMC_SLOT_NO_WP;
    slot.width = 1;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;

    esp_err_t err = sdmmc_host_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdmmc_host_init loi %s", esp_err_to_name(err));
        return err;
    }
    s_host_ready = true;
    err = sdmmc_host_init_slot(host.slot, &slot);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdmmc_host_init_slot loi %s", esp_err_to_name(err));
        return err;
    }
    s_card = (sdmmc_card_t *)calloc(1, sizeof(*s_card));
    if (!s_card) {
        return ESP_ERR_NO_MEM;
    }
    err = sdmmc_card_init(&host, s_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sdmmc_card_init loi %s", esp_err_to_name(err));
        free(s_card);
        s_card = NULL;
        return err;
    }
    ESP_LOGI(TAG, "card doc lap san sang: %llu MB, sector %u byte",
             (unsigned long long)s_card->csd.capacity *
                     s_card->csd.sector_size / (1024 * 1024),
             s_card->csd.sector_size);
    return ESP_OK;
}

static void card_deinit_standalone(void) {
    if (s_card) {
        free(s_card);
        s_card = NULL;
    }
    if (s_host_ready) {
        sdmmc_host_deinit();
        s_host_ready = false;
    }
}

/* ------------------------------------------------------------------ */
/* Start / stop (port tu usb_storage.c cua kiikoread-s31)              */
/* ------------------------------------------------------------------ */
static void dwc2_vbus_override(bool on) {
    if (on) {
        DWC2_GOTGCTL |= GOTGCTL_OVERRIDES;
    } else {
        DWC2_GOTGCTL &= ~GOTGCTL_OVERRIDES;
    }
}

esp_err_t usb_msc_start(void) {
    if (s_cleanup_pending || s_active) {
        return ESP_ERR_INVALID_STATE;
    }
    s_post_dump_left = 0;
    s_attached = false;
    s_ever_attached = false;
    s_ejected = false;
    s_ejected_seen = false;
    s_detached = false;
    s_error = false;
    s_no_host_fired = false;
    s_idle_fired = false;
    portENTER_CRITICAL(&s_io_mux);
    s_last_io_us = 0;
    s_read_ops = 0;
    s_write_ops = 0;
    portEXIT_CRITICAL(&s_io_mux);

    portENTER_CRITICAL(&s_diag_mux);
    if (s_diag.magic != MSC_DIAG_MAGIC) {
        memset(&s_diag, 0, sizeof(s_diag));
        s_diag.magic = MSC_DIAG_MAGIC;
    }
    s_diag.session++;
    s_diag.head = 0;
    s_diag.total = 0;
    s_diag.dumped = false;
    s_diag.n_inquiry = s_diag.n_tur_ok = s_diag.n_tur_fail = 0;
    s_diag.n_capacity = s_diag.n_other = 0;
    s_diag.cap_blocks = s_diag.cap_bsize = s_diag.last_other_op = 0;
    s_diag.loop_beat = 0;
    portEXIT_CRITICAL(&s_diag_mux);
    diag_rec(MSC_EV_SESSION_BEGIN, 0, gpio_get_level(USB_ROUTE_GPIO));

    esp_err_t err = card_init_standalone();
    if (err != ESP_OK) {
        goto fail;
    }

    /* Port kiikoread: tat auto_mount_off=1 de TinyUSB khong bao gio
     * tu mount /sdcard khi bus reset hay eject; chi library mount lai. */
    tinyusb_msc_driver_config_t drv_cfg = {
        .user_flags.auto_mount_off = 1,
        .callback = msc_event_cb,
        .callback_arg = NULL,
    };
    err = tinyusb_msc_install_driver(&drv_cfg);
    if (err != ESP_OK) {
        goto fail;
    }
    s_msc_ready = true;

    tinyusb_msc_storage_config_t scfg = {
        .medium.card = s_card,
        .mount_point = TINYUSB_MSC_STORAGE_MOUNT_USB,
        .fat_fs = {
            .do_not_format = true,
            .config.max_files = 4,
        },
    };
    err = tinyusb_msc_new_storage_sdmmc(&scfg, &s_storage);
    if (err != ESP_OK) {
        goto fail;
    }

    err = usb_route_to_otg();
    if (err != ESP_OK) {
        goto fail;
    }

    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG(usb_event_cb);
    err = tinyusb_driver_install(&tusb_cfg);
    if (err != ESP_OK) {
        goto fail;
    }
    s_usb_ready = true;
    s_dwc2_live = true;
    s_start_us = esp_timer_get_time();
    s_active = true;
    diag_rec(MSC_EV_INSTALLED, 0, gpio_get_level(USB_ROUTE_GPIO));

    /* Khoi phuc 2 buoc da chung minh tren Mac mini o commit b780ad17:
     * 1) dcd_init xoa BVALOEN/BVALOVAL/VBVALOVAL nen bat lai GOTGCTL override.
     * 2) Ep DCFG.DSPD=1 (Full Speed tren UTMI PHY) de tranh loi control
     *    transfer sau SET_ADDRESS o High Speed qua cong tac GPIO36. */
    dwc2_vbus_override(true);
    diag_rec(MSC_EV_OVERRIDE_ON, 0, gpio_get_level(USB_ROUTE_GPIO));
    DWC2_DCTL |= DCTL_SDIS;
    vTaskDelay(pdMS_TO_TICKS(30));
    DWC2_DCFG = (DWC2_DCFG & ~3u) | 1u;
    vTaskDelay(pdMS_TO_TICKS(30));
    DWC2_DCTL &= ~DCTL_SDIS;
    diag_rec(MSC_EV_FS_FORCED, 0, gpio_get_level(USB_ROUTE_GPIO));

    if (!s_diag_timer) {
        const esp_timer_create_args_t targs = {
            .callback = diag_timer_cb,
            .name = "msc_diag",
        };
        if (esp_timer_create(&targs, &s_diag_timer) != ESP_OK) {
            s_diag_timer = NULL;
        }
    }
    if (s_diag_timer) {
        esp_timer_start_periodic(s_diag_timer, 2000 * 1000);
    }
    return ESP_OK;

fail:
    /* Dung cung duong don dep nhu stop(); giu handle neu xoa that bai. */
    s_active = true;
    (void)usb_msc_stop();
    ESP_LOGE(TAG, "USB MSC start that bai: %s", esp_err_to_name(err));
    return err;
}

esp_err_t usb_msc_stop(void) {
    if (!s_active && !s_storage && !s_usb_ready && !s_msc_ready &&
        !s_host_ready) {
        return usb_route_to_serial();
    }
    if (s_diag_timer) {
        esp_timer_stop(s_diag_timer);
    }
    diag_rec(MSC_EV_STOP_BEGIN, 0, gpio_get_level(USB_ROUTE_GPIO));
    s_cleanup_pending = true;

    /* Ngat pull-up va cho host nha phien + callback ghi SD dong bo xong
     * truoc khi giai phong storage (ket hop FreeInk + kiikoread). */
    if (s_usb_ready) {
        if (s_ejected_seen) {
            /* Cho TinyUSB gui xong CSW cua START STOP UNIT truoc khi nha pull-up. */
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        tud_disconnect();
        for (int i = 0; i < 15 && tud_mounted(); i++) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
        vTaskDelay(pdMS_TO_TICKS(150));
    }

    esp_err_t err = ESP_OK;
    for (int attempt = 0; s_storage && attempt < 20; ++attempt) {
        err = tinyusb_msc_delete_storage(s_storage);
        if (err == ESP_OK) {
            s_storage = NULL;
            break;
        }
        if (err != ESP_ERR_INVALID_STATE) {
            goto cleanup;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if (s_storage) {
        goto cleanup;
    }

    if (s_usb_ready) {
        if (s_dwc2_live) {
            dwc2_vbus_override(false);
            diag_rec(MSC_EV_OVERRIDE_OFF, 0, gpio_get_level(USB_ROUTE_GPIO));
            s_dwc2_live = false;
        }
        err = tinyusb_driver_uninstall();
        if (err != ESP_OK) {
            goto cleanup;
        }
        s_usb_ready = false;
    }
    if (s_msc_ready) {
        err = tinyusb_msc_uninstall_driver();
        if (err != ESP_OK) {
            goto cleanup;
        }
        s_msc_ready = false;
    }
    /* Cho host thay ngat sach OTG truoc khi tra GPIO36 ve Serial-JTAG. */
    vTaskDelay(pdMS_TO_TICKS(100));

cleanup:
    s_dwc2_live = false;
    esp_err_t route_err = usb_route_to_serial();
    if (s_storage || s_usb_ready || s_msc_ready) {
        /* Con handle chua go xong -> giu s_active=true de khong mount lai
         * library trung lap; lan thoat/retry sau se don tiep. */
        s_active = true;
        ESP_LOGW(TAG, "USB MSC stop chua xong (err=%s, route=%s) — giu "
                      "trang thai cho thu lai",
                 esp_err_to_name(err), esp_err_to_name(route_err));
        return (err == ESP_OK) ? ESP_ERR_INVALID_STATE : err;
    }
    card_deinit_standalone();
    s_active = false;
    s_cleanup_pending = false;
    s_attached = false;
    s_ever_attached = false;
    s_ejected = false;
    s_ejected_seen = false;
    s_detached = false;
    s_error = false;
    diag_rec(MSC_EV_STOP_END, (uint32_t)route_err,
             gpio_get_level(USB_ROUTE_GPIO));
    ESP_LOGI(TAG, "USB MSC: phien da ket thuc (%s, read=%u, write=%u)",
             esp_err_to_name(route_err), (unsigned)s_read_ops,
             (unsigned)s_write_ops);
    usb_msc_diag_dump();
    if (route_err == ESP_OK && s_diag.magic == MSC_DIAG_MAGIC &&
        s_diag.total > 0) {
        s_post_dump_left = 15; /* lap lai moi 2 s trong 30 s */
        s_post_dump_next_us = esp_timer_get_time() + 2000000LL;
    }
    return route_err;
}

bool usb_msc_active(void) {
    return s_active;
}

bool usb_msc_host_attached(void) {
    return s_active && !s_cleanup_pending && (s_attached || tud_mounted());
}

bool usb_msc_take_ejected(void) {
    bool v = s_ejected;
    s_ejected = false;
    return v;
}

bool usb_msc_take_detached(void) {
    bool v = s_detached;
    s_detached = false;
    return v;
}

bool usb_msc_take_error(void) {
    s_diag.loop_beat++; /* main loop goi moi vong khi phien dang chay */
    bool v = s_error;
    s_error = false;
    return v;
}

bool usb_msc_take_no_host_timeout(void) {
    if (!s_active || s_cleanup_pending || s_no_host_fired) {
        return false;
    }
    if (s_ever_attached || s_attached || tud_mounted()) {
        return false;
    }
    int64_t elapsed_us = esp_timer_get_time() - s_start_us;
    if (elapsed_us >= (int64_t)USB_MSC_NO_HOST_TIMEOUT_MS * 1000LL) {
        s_no_host_fired = true;
        diag_rec(MSC_EV_NO_HOST_TIMEOUT, 0, -1);
        return true;
    }
    return false;
}

bool usb_msc_take_idle_timeout(void) {
    if (!s_active || s_cleanup_pending || s_idle_fired) {
        return false;
    }
    if (!s_ever_attached && !s_attached && !tud_mounted()) {
        return false;
    }
    int64_t now_us = esp_timer_get_time();
    /* Host da enumerate ma 30 s van chua READ sector nao = macOS coi la
     * "khong co dia" (vong 3: thay thiet bi, khong IOMedia) — thoat phien
     * de tra cong serial, khong treo o man USB. */
    if (s_read_ops == 0 &&
        now_us - s_start_us >= (int64_t)USB_MSC_NO_MEDIA_TIMEOUT_MS * 1000LL) {
        s_idle_fired = true;
        diag_rec(MSC_EV_IDLE_TIMEOUT, 1, -1);
        return true;
    }
    portENTER_CRITICAL(&s_io_mux);
    int64_t last_us = s_last_io_us;
    if (last_us == 0) {
        /* Truong hop tud_mounted() bat len truoc callback ATTACHED */
        s_last_io_us = now_us;
        last_us = now_us;
    }
    portEXIT_CRITICAL(&s_io_mux);
    if (now_us - last_us >= (int64_t)USB_MSC_IDLE_TIMEOUT_MS * 1000LL) {
        s_idle_fired = true;
        diag_rec(MSC_EV_IDLE_TIMEOUT, 0, -1);
        return true;
    }
    return false;
}
