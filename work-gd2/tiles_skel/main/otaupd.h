// otaupd.h — Cap nhat firmware qua WiFi (GĐ5-B), muc trong trang
// Thong tin may (Cai dat) theo quyet dinh 6.1/6.4 (bo tile OTA).
//
// Nguon manifest: URL doc tu dong 1 cua /sdcard/fwupdate.txt, mac
// dinh https://metalio.special-equip.com/fw/manifest.json.
// Manifest JSON: {"version":"x.y.z","url":"<https .bin>",
//                 "sha256":"<64 hex>","size":N}
//
// Luong (chay trong TASK NEN, UI khong treo; main poll trang thai
// de ve lai trang PAGE_OTA):
//   otaupd_start_check(): tai manifest (cert bundle, timeout 15 s)
//     -> so phien ban x.y.z voi FW_VERSION_STR -> AVAILABLE /
//     UPTODATE / ERROR (kem thong diep).
//   otaupd_start_update() (chi tu AVAILABLE, nguoi dung bam nut
//     xac nhan o trang PAGE_OTA): tai .bin theo luong vao phan vung
//     OTA nhan roi (esp_ota_begin/write), DONG THOI tinh SHA-256
//     (PSA Crypto cua IDF v6) tren dung cac byte da tai; tai xong:
//       - sai kich thuoc / sai SHA-256 -> esp_ota_abort, GIU NGUYEN
//         firmware cu, bao loi — khong bao gio set boot sang ban loi;
//       - esp_ota_end (IDF tu kiem tra tinh hop le cua anh app) ->
//         esp_ota_set_boot_partition -> DONE; main hien thong bao
//         roi esp_restart() vao ban moi.
// Tien do tai tinh theo % (theo size trong manifest, thieu thi theo
// Content-Length) va log moi 10%.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    OTA_PHASE_IDLE = 0,   /* chua kiem tra (hoac vua khoi dong) */
    OTA_PHASE_CHECKING,   /* dang tai manifest */
    OTA_PHASE_UPTODATE,   /* da la ban moi nhat */
    OTA_PHASE_AVAILABLE,  /* co ban moi — cho nguoi dung xac nhan */
    OTA_PHASE_DOWNLOADING,/* dang tai + ghi phan vung OTA */
    OTA_PHASE_DONE,       /* xong, da set boot — main se restart */
    OTA_PHASE_ERROR,      /* loi (message giai thich), firmware cu nguyen */
} ota_phase_t;

typedef struct {
    ota_phase_t phase;
    int progress_pct;          /* DOWNLOADING: 0..100, -1 = chua biet */
    char new_version[24];
    uint32_t new_size;         /* byte, 0 = manifest khong ghi */
    char manifest_url[160];
    char message[160];         /* thong diep trang thai / loi */
} ota_status_t;

/* Doc lai URL manifest tu /sdcard/fwupdate.txt (goi luc boot va
 * truoc moi lan kiem tra — the co the moi cam). */
void otaupd_init(void);

/* Bat dau kiem tra (task nen). ESP_ERR_INVALID_STATE neu dang ban
 * hoac WiFi chua CONNECTED (khi do phase = ERROR kem thong diep). */
esp_err_t otaupd_start_check(void);

/* Bat dau tai ban moi (chi hop le o phase AVAILABLE). */
esp_err_t otaupd_start_update(void);

bool otaupd_busy(void);
void otaupd_status(ota_status_t *out);

/* Trang PAGE_OTA: trang thai + nut hanh dong theo phase. */
void otaupd_render(fb_t *fb);

/* Nap OTA cuc bo theo luong (tu trang web webfile POST /ota):
 * chay ben trong task co stack o RAM noi (tranh assertion
 * esp_task_stack_is_sane_cache_disabled khi httpd dung stack PSRAM). */
esp_err_t otaupd_local_begin(char *err_msg, size_t err_sz);
esp_err_t otaupd_local_write(const uint8_t *data, size_t len,
                             char *err_msg, size_t err_sz);
esp_err_t otaupd_local_end(bool commit, char *out_ver, size_t out_ver_sz,
                           char *err_msg, size_t err_sz);
void otaupd_local_trigger_reboot(void);

typedef enum {
    OTA_ACT_NONE = 0,
    OTA_ACT_BACK,    /* ve Cai dat (trang Thong tin may) */
    OTA_ACT_CHECK,   /* bam nut Kiem tra / Thu lai */
    OTA_ACT_UPDATE,  /* bam nut Cap nhat ngay (xac nhan) */
} ota_action_t;

ota_action_t otaupd_handle_tap(int x, int y);

#ifdef __cplusplus
}
#endif
