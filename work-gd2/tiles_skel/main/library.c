// library.c — xem library.h.
#include "library.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>

#include <errno.h>

#include "driver/sdmmc_host.h"
#include "docmd5.h"
#include "epub.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fonts.h"
#include "metalio_4plus.h"
#include "reader.h"
#include "sdmmc_cmd.h"
#include "store.h"
#include "text.h"
#include "ui.h"

static const char *TAG = "library";

/* Bo cuc luoi bia kieu LeafHome (3 cot x 2 hang = 6 cuon/trang, cung
 * he voi ui.c: le 24, nut Back ui_back_rect(), chan trang co nut rieng). */
#define L_MARGIN 24
#define L_DIVIDER_Y 120
#define L_GRID_TOP 140
#define L_ROW_BOTTOM (FB_H - 110)
#define L_GRID_COLS 3
#define L_GRID_ROWS 2
#define L_BOOKS_PER_PAGE (L_GRID_COLS * L_GRID_ROWS)
#define L_COL_GAP 18
#define L_ROW_GAP 24
#define L_CELL_W \
    ((FB_W - 2 * L_MARGIN - (L_GRID_COLS - 1) * L_COL_GAP) / L_GRID_COLS)
#define L_CELL_H 440
#define L_THUMB_PAD 10
#define L_THUMB_W (L_CELL_W - 2 * L_THUMB_PAD) /* 180 */
#define L_THUMB_H 270                          /* ti le 2:3 */
#define L_THUMB_BYTES ((L_THUMB_W / 2) * L_THUMB_H)
#define L_COVER_SLOTS 10
#define L_CACHE_DIR LIB_MOUNT_POINT "/.cache"
#define L_CACHE_MAGIC 0x32564F43u /* 'COV2' (vo hieu cache am cu truoc progressive) */
#define L_TITLE_CACHE_MAGIC 0x314C544Du /* 'MTL1' cache ten OPF theo md5 */
#define L_COLD_TITLE_PROBE_BUDGET 24
/* Nae 30/11 (BAN-GIAO 5.3.7 "lệch hit-test"): trước đây hai dải cạnh
 * 64 px lật trang nằm ĐÈ lên đầu/cuối mỗi hàng sách — chạm vào tên
 * sách (bắt đầu x=42) thành lật trang. Nay lật trang bằng hai nút
 * riêng ở chân trang, o sach nhan cham tron vung cell_rect(). */
#define L_PG_BTN_W 200
#define L_PG_BTN_H 56
#define L_PG_BTN_Y (L_ROW_BOTTOM + 6)

static bool s_mounted;
static bool s_scanned;
static volatile bool s_lib_dirty;
static int64_t s_mtime_root = -1;
static int64_t s_mtime_books = -1;
static int64_t s_mtime_synced = -1;
static sdmmc_card_t *s_card;
static book_entry_t *s_entries; /* PSRAM */
static int s_count;
static int s_list_page;
static int s_highlight = -1;
static int s_action_index = -1;
static uint32_t s_card_mb;
static uint32_t s_free_mb;
static bool s_free_valid;

typedef struct {
    uint32_t magic;
    uint16_t w;
    uint16_t h;
    uint8_t has_cover;
    uint8_t bpp;
    uint16_t reserved;
    char title[LIB_TITLE_MAX];
} cover_cache_hdr_t;

typedef struct {
    char md5[33];
    bool valid;
    bool has_cover;
    char title[LIB_TITLE_MAX];
    uint8_t *pixels; /* L_THUMB_BYTES trong PSRAM */
    uint32_t stamp;
} cover_slot_t;

static cover_slot_t s_cov_slots[L_COVER_SLOTS];
static uint32_t s_cov_clock;

static void cover_cache_invalidate(void) {
    for (int i = 0; i < L_COVER_SLOTS; i++) {
        s_cov_slots[i].valid = false;
    }
}

/* ------------------------------------------------------------------ */
/* Tu kiem tra ghi the (chan doan 27/11)                               */
/* ------------------------------------------------------------------ */
bool library_write_test_run(void) {
    static const char *wt_path = LIB_MOUNT_POINT "/.wtest";
    uint8_t wbuf[512];
    uint8_t rbuf[512];
    for (size_t i = 0; i < sizeof(wbuf); i++) {
        wbuf[i] = (uint8_t)(i * 3 + 1);
    }
    bool ok = false;
    FILE *wf = fopen(wt_path, "wb");
    if (wf) {
        size_t put = fwrite(wbuf, 1, sizeof(wbuf), wf);
        int cerr = fclose(wf);
        if (put == sizeof(wbuf) && cerr == 0) {
            FILE *rf = fopen(wt_path, "rb");
            if (rf) {
                size_t got = fread(rbuf, 1, sizeof(rbuf), rf);
                fclose(rf);
                ok = got == sizeof(rbuf) &&
                     memcmp(wbuf, rbuf, sizeof(wbuf)) == 0;
            }
        }
        remove(wt_path);
    }
    return ok;
}

/* ------------------------------------------------------------------ */
/* Mount                                                               */
/* ------------------------------------------------------------------ */

/* Unmount + mount lai tu dau (ke ca khoi tao lai host SDMMC va
 * the). Chan doan 27/11: sau khi ghi the chet timeout CMD24 trong
 * phien co WiFi, trang thai host/the co ve bi ket — remount la
 * cach duy nhat con lai de dua duong ghi ve trang thai sach ma
 * khong can khoi dong lai may. */
esp_err_t library_remount(void) {
    if (s_mounted) {
        esp_err_t uerr = esp_vfs_fat_sdcard_unmount(LIB_MOUNT_POINT,
                                                    s_card);
        ESP_LOGI(TAG, "remount: unmount -> %s",
                 esp_err_to_name(uerr));
        s_mounted = false;
        s_scanned = false;
        s_card = NULL;
    }
    return library_ensure_mounted();
}

/* Hoi phuc cung (workaround hang 3): khac library_remount() o
 * buoc sdmmc_host_deinit() — ban FORCE huy ca controller SDMMC
 * (remount thuong chi deinit_slot, controller con song nen trang
 * thai ket cua no song sot qua remount: bai hoc 27/11 + sd-idf.md
 * muc 2.2e). Goi thua khi controller da chet la an toan (IDF tra
 * ESP_ERR_INVALID_ARG, khong crash) nen cu goi va log ket qua. */
esp_err_t library_hard_recover(void) {
    ESP_LOGW(TAG, "SD RECOVERY: bat dau hoi phuc cung (unmount + "
                  "sdmmc_host_deinit + mount lai)");
    if (s_mounted) {
        esp_err_t uerr = esp_vfs_fat_sdcard_unmount(LIB_MOUNT_POINT,
                                                    s_card);
        ESP_LOGI(TAG, "SD RECOVERY: unmount -> %s",
                 esp_err_to_name(uerr));
        s_mounted = false;
        s_scanned = false;
        s_card = NULL;
        s_count = 0;
        s_highlight = -1;
        s_card_mb = 0;
        s_free_mb = 0;
        s_free_valid = false;
        cover_cache_invalidate();
    }
    esp_err_t derr = sdmmc_host_deinit();
    ESP_LOGI(TAG, "SD RECOVERY: sdmmc_host_deinit -> %s",
             esp_err_to_name(derr));
    /* Cho the tha trang thai lenh ghi do dang truoc khi init lai. */
    vTaskDelay(pdMS_TO_TICKS(100));
    esp_err_t merr = library_ensure_mounted();
    ESP_LOGW(TAG, "SD RECOVERY: mount lai -> %s",
             esp_err_to_name(merr));
    return merr;
}

/* ------------------------------------------------------------------ */
/* Task luu tru chuyen trach (workaround hang 1 — sd-idf.md 5.1)      */
/* ------------------------------------------------------------------ */
#define STOR_CHUNK 4096 /* = SDMMC_DMA_MAX_BUF_LEN: 1 descriptor */

typedef enum { STOR_OP_BEGIN, STOR_OP_WRITE, STOR_OP_END } stor_op_t;

typedef struct {
    stor_op_t op;
    char path[LIB_PATH_MAX]; /* BEGIN */
    const uint8_t *data;     /* WRITE — mượn của caller (caller chờ) */
    int len;                 /* WRITE */
    bool commit;             /* END */
    bool result;
} stor_req_t;

static QueueHandle_t s_stor_queue;
static SemaphoreHandle_t s_stor_done;
static SemaphoreHandle_t s_stor_lock; /* giữ suốt 1 phiên begin->end */
static stor_req_t s_stor_req;
static volatile int s_stor_errno;

/* Trang thai chi storage task dung (khong task nao khac cham). */
static FILE *st_file;
static uint8_t *st_stage; /* STOR_CHUNK byte, INTERNAL|DMA (bat buoc
                           * DMA-capable — xem storage_task) */
static int st_stage_len;
static char st_path[LIB_PATH_MAX];
static bool st_recovered;  /* file nay da hoi phuc cung 1 lan chua */
static uint32_t st_written; /* byte da fflush xuong the thanh cong */

/* Xuat staging xuong the: fwrite <= 4096 + fflush. That bai thi
 * hoi phuc cung 1 lan/file roi ghi lai dung doan nay 1 lan. */
static bool stor_flush_stage(void) {
    if (!st_file || st_stage_len == 0) return st_file != NULL;
    int n = st_stage_len;
    size_t w = fwrite(st_stage, 1, (size_t)n, st_file);
    if (w == (size_t)n && fflush(st_file) == 0) {
        st_written += (uint32_t)n;
        st_stage_len = 0;
        return true;
    }
    s_stor_errno = errno;
    ESP_LOGE(TAG, "storage: ghi doan %d byte LOI (fwrite %u, errno "
                  "%d: %s) tai offset %lu cua \"%s\"",
             n, (unsigned)w, errno, strerror(errno),
             (unsigned long)st_written, st_path);
    if (st_recovered) {
        ESP_LOGE(TAG, "storage: file nay DA hoi phuc 1 lan — bo cuoc");
        return false;
    }
    st_recovered = true;
    ESP_LOGW(TAG, "SD RECOVERY: ghi chet -> hoi phuc cung va ghi "
                  "lai doan (file \"%s\", da xuong %lu byte)",
             st_path, (unsigned long)st_written);
    /* staging giu nguyen du lieu doan loi — chi dong file cu, hoi
     * phuc, mo lai noi tiep roi ghi lai chinh no. */
    fclose(st_file);
    st_file = NULL;
    if (library_hard_recover() != ESP_OK) {
        ESP_LOGE(TAG, "SD RECOVERY: mount lai that bai — bo cuoc");
        return false;
    }
    st_file = fopen(st_path, "ab");
    if (!st_file) {
        s_stor_errno = errno;
        ESP_LOGE(TAG, "SD RECOVERY: mo lai \"%s\" loi (errno %d: %s)",
                 st_path, errno, strerror(errno));
        return false;
    }
    struct stat st;
    long long fsize = (stat(st_path, &st) == 0) ? (long long)st.st_size
                                                : -1;
    if (fsize < 0 || (uint32_t)fsize != st_written) {
        ESP_LOGE(TAG, "SD RECOVERY: kich thuoc file sau hoi phuc "
                      "%lld != %lu byte da ghi — khong khop, bo cuoc",
                 fsize, (unsigned long)st_written);
        return false;
    }
    w = fwrite(st_stage, 1, (size_t)n, st_file);
    if (w != (size_t)n || fflush(st_file) != 0) {
        s_stor_errno = errno;
        ESP_LOGE(TAG, "SD RECOVERY: ghi lai doan van LOI (fwrite %u, "
                      "errno %d: %s)",
                 (unsigned)w, errno, strerror(errno));
        return false;
    }
    ESP_LOGW(TAG, "SD RECOVERY: ghi lai doan OK — tong %lu byte",
             (unsigned long)(st_written + (uint32_t)n));
    st_written += (uint32_t)n;
    st_stage_len = 0;
    return true;
}

static void storage_task(void *arg) {
    (void)arg;
    /* Staging PHAI o RAM noi DMA-capable: neu buffer nguon khong
     * DMA-capable, driver SDMMC tu cap bounce buffer theo dung
     * kich thuoc ghi (allocate_dma_buf) — sau khi WiFi chay, DMA
     * heap khong con du 4096 byte lien tuc -> NO_MEM -> EIO o byte
     * 0 (bang chung log 28/11: "sdmmc_cmd: allocate_dma_buf: not
     * enough mem, err=0x101"). Buffer DMA-capable thi driver ghi
     * thang, khong bounce. 4096 byte cap luc boot (task khoi dong
     * kem mount) — heap con nguyen nen an toan. */
    st_stage = heap_caps_malloc(STOR_CHUNK,
                                MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);
    if (!st_stage) {
        ESP_LOGE(TAG, "storage: khong cap duoc staging DMA — task "
                      "chet");
        vTaskDelete(NULL);
    }
    ESP_LOGI(TAG, "storage: task san sang (doan <= %d byte, staging "
                  "DMA noi, stack PSRAM)", STOR_CHUNK);
    stor_req_t req;
    while (true) {
        if (xQueueReceive(s_stor_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        bool ok = false;
        switch (req.op) {
            case STOR_OP_BEGIN: {
                if (st_file) { /* phien truoc bo do — dong sach */
                    fclose(st_file);
                    st_file = NULL;
                }
                st_stage_len = 0;
                st_written = 0;
                st_recovered = false;
                s_stor_errno = 0;
                strlcpy(st_path, req.path, sizeof(st_path));
                if (library_ensure_mounted() == ESP_OK) {
                    st_file = fopen(st_path, "wb");
                    if (!st_file) s_stor_errno = errno;
                }
                ok = st_file != NULL;
                ESP_LOGI(TAG, "storage: BEGIN \"%s\" -> %s", st_path,
                         ok ? "OK" : strerror(s_stor_errno));
                break;
            }
            case STOR_OP_WRITE: {
                ok = st_file != NULL;
                const uint8_t *p = req.data;
                int left = req.len;
                while (ok && left > 0) {
                    int room = STOR_CHUNK - st_stage_len;
                    int take = left < room ? left : room;
                    memcpy(st_stage + st_stage_len, p, (size_t)take);
                    st_stage_len += take;
                    p += take;
                    left -= take;
                    if (st_stage_len == STOR_CHUNK) {
                        ok = stor_flush_stage();
                    }
                }
                break;
            }
            case STOR_OP_END: {
                ok = st_file != NULL;
                if (st_file) {
                    if (req.commit) {
                        if (ok) ok = stor_flush_stage();
                        if (ok && fflush(st_file) != 0) {
                            s_stor_errno = errno;
                            ok = false;
                        }
                    }
                    if (fclose(st_file) != 0 && req.commit) {
                        s_stor_errno = errno;
                        ok = false;
                    }
                    st_file = NULL;
                }
                if (!req.commit) {
                    remove(st_path);
                    ok = true; /* don do dang: luon coi nhu xong */
                }
                ESP_LOGI(TAG, "storage: END \"%s\" commit=%d -> %s "
                              "(%lu byte)",
                         st_path, (int)req.commit, ok ? "OK" : "LOI",
                         (unsigned long)st_written);
                break;
            }
        }
        s_stor_req.result = ok;
        xSemaphoreGive(s_stor_done);
    }
}

static bool storage_ensure_started(void) {
    if (s_stor_queue) return true;
    s_stor_queue = xQueueCreate(2, sizeof(stor_req_t));
    s_stor_done = xSemaphoreCreateBinary();
    s_stor_lock = xSemaphoreCreateMutex();
    if (!s_stor_queue || !s_stor_done || !s_stor_lock) {
        ESP_LOGE(TAG, "storage: tao queue/sem loi (q=%p done=%p "
                      "lock=%p, heap internal free=%u largest=%u)",
                 (void *)s_stor_queue, (void *)s_stor_done,
                 (void *)s_stor_lock,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL));
        return false;
    }
    /* Stack o PSRAM (CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM=y):
     * heap internal cua may rat chat (WiFi + httpd + reader tranh
     * nhau tung KB — do 28/11: tao task stack internal 10240 luc
     * upload thi that bai vi largest block chi con 8704; de stack
     * internal o boot thi WiFi init lai NO_MEM). Task nay chi chay
     * fopen/fwrite/FatFS thuan — khong dung stack lam DMA, khong
     * chay trong ngu canh ngat, de PSRAM an toan. */
    BaseType_t r = xTaskCreateWithCaps(
        storage_task, "storage", 8192, NULL, 8, NULL,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (r != pdPASS) {
        ESP_LOGE(TAG, "storage: xTaskCreateWithCaps loi (heap "
                      "internal free=%u largest=%u, PSRAM free=%u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(
                     MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
        s_stor_queue = NULL;
        return false;
    }
    return true;
}

/* Gui 1 yeu cau va cho ket qua. s_stor_lock do caller quan ly:
 * begin lay khoa, end tra khoa (xem storage_begin/end). */
static bool stor_call_locked(void) {
    s_stor_req.result = false;
    if (xQueueSend(s_stor_queue, &s_stor_req, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    xSemaphoreTake(s_stor_done, portMAX_DELAY);
    return s_stor_req.result;
}

bool storage_begin(const char *path) {
    if (!path || !storage_ensure_started()) return false;
    xSemaphoreTake(s_stor_lock, portMAX_DELAY);
    memset(&s_stor_req, 0, sizeof(s_stor_req));
    s_stor_req.op = STOR_OP_BEGIN;
    strlcpy(s_stor_req.path, path, sizeof(s_stor_req.path));
    bool ok = stor_call_locked();
    if (!ok) xSemaphoreGive(s_stor_lock);
    return ok;
}

bool storage_write(const uint8_t *data, int len) {
    if (!data || len < 0 || !s_stor_queue) return false;
    if (len == 0) return true;
    memset(&s_stor_req, 0, sizeof(s_stor_req));
    s_stor_req.op = STOR_OP_WRITE;
    s_stor_req.data = data;
    s_stor_req.len = len;
    return stor_call_locked();
}

static bool path_is_internal_file(const char *path) {
    if (!path || !path[0]) return true;
    const size_t cdir_len = sizeof(L_CACHE_DIR) - 1;
    if (strncmp(path, L_CACHE_DIR, cdir_len) == 0 &&
        (path[cdir_len] == '/' || path[cdir_len] == '\0')) {
        return true;
    }
    if (strcmp(path, LIB_MOUNT_POINT "/.hashcache.bin") == 0 ||
        strcmp(path, LIB_MOUNT_POINT "/msc-diag.txt") == 0 ||
        strcmp(path, LIB_MOUNT_POINT "/.recv.part") == 0 ||
        strcmp(path, LIB_MOUNT_POINT "/.mirror.part") == 0) {
        return true;
    }
    return false;
}

void library_mark_dirty(void) {
    __atomic_store_n(&s_lib_dirty, true, __ATOMIC_RELEASE);
}

bool storage_end(bool commit) {
    if (!s_stor_queue) return false;
    memset(&s_stor_req, 0, sizeof(s_stor_req));
    s_stor_req.op = STOR_OP_END;
    s_stor_req.commit = commit;
    bool mark_dirty = commit && !path_is_internal_file(st_path);
    bool ok = stor_call_locked();
    xSemaphoreGive(s_stor_lock);
    if (ok && mark_dirty) {
        library_mark_dirty();
    }
    return ok;
}

int storage_last_errno(void) { return s_stor_errno; }

esp_err_t library_ensure_mounted(void) {
    if (s_mounted) {
        /* San sang thi dam bao storage task da ton tai (idempotent,
         * gan nhu mien phi sau lan dau). */
        storage_ensure_started();
        return ESP_OK;
    }
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; /* 20 MHz */
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.clk = (gpio_num_t)BOARD_SD_CLK_GPIO;
    slot.cmd = (gpio_num_t)BOARD_SD_CMD_GPIO;
    slot.d0 = (gpio_num_t)BOARD_SD_D0_GPIO;
    slot.d1 = GPIO_NUM_NC; /* 1-bit: D1..D7 không nối, tránh đụng GPIO khác */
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

    esp_vfs_fat_sdmmc_mount_config_t mcfg = {
        .format_if_mount_failed = false,
        .max_files = 5,
        .allocation_unit_size = 16 * 1024,
    };
    ESP_LOGI(TAG, "mount SD: SDMMC 1-bit CLK=GPIO%d CMD=GPIO%d D0=GPIO%d "
                  "-> %s",
             BOARD_SD_CLK_GPIO, BOARD_SD_CMD_GPIO, BOARD_SD_D0_GPIO,
             LIB_MOUNT_POINT);
    esp_err_t err = esp_vfs_fat_sdmmc_mount(LIB_MOUNT_POINT, &host, &slot,
                                            &mcfg, &s_card);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "mount SD THAT BAI: %s — thu vien se rong, firmware "
                      "van chay binh thuong",
                 esp_err_to_name(err));
        s_card = NULL;
        return err;
    }
    s_mounted = true;
    /* Khoi dong storage task NGAY khi mount xong (boot, heap con
     * nguyen): tao task luc upload dau tien thi tre — WiFi + httpd
     * da phan manh heap internal (do duoc 28/11: free=14379,
     * largest=8704 < stack 10240 -> xTaskCreate that bai, upload
     * chet o storage_begin). */
    storage_ensure_started();
    /* Tu kiem tra GHI the ngay sau mount (27/11): log "LIB WTEST"
     * la bang chung trang thai ghi the o thoi diem boot (WiFi chua
     * bat) de doi chieu voi loi ghi khi WiFi dang chay. */
    ESP_LOGI(TAG, "LIB WTEST: ghi the sau mount %s",
             library_write_test_run() ? "OK" : "LOI");
    uint64_t bytes = (uint64_t)s_card->csd.capacity * s_card->csd.sector_size;
    s_card_mb = (uint32_t)(bytes / (1024 * 1024));
    /* Dung lượng trống: dùng esp_vfs_fat_info (bên trong gọi
     * f_getfree đúng đường của IDF) thay cho statvfs — bản GĐ3-B2
     * đọc statvfs ra 0 MB trên thẻ 15 GB vẫn đọc sách/font bình
     * thường. f_getfree báo 0 byte trống trong khi thẻ rõ ràng còn
     * dữ liệu đọc được = số liệu không tin được -> đánh dấu invalid,
     * log WARN kèm cả hai đường đọc để đối chiếu từ xa, UI hiện "—"
     * (không hiện 0 gây hiểu nhầm thẻ đầy). */
    s_free_mb = 0;
    s_free_valid = false;
    uint64_t fat_total = 0, fat_free = 0;
    esp_err_t ferr = esp_vfs_fat_info(LIB_MOUNT_POINT, &fat_total,
                                      &fat_free);
    struct statvfs sv;
    uint64_t sv_free = 0;
    bool sv_ok = statvfs(LIB_MOUNT_POINT, &sv) == 0;
    if (sv_ok) {
        sv_free = (uint64_t)sv.f_bavail * sv.f_frsize;
    }
    if (ferr == ESP_OK && fat_free > 0) {
        s_free_mb = (uint32_t)(fat_free / (1024 * 1024));
        s_free_valid = true;
    } else if (sv_ok && sv_free > 0) {
        s_free_mb = (uint32_t)(sv_free / (1024 * 1024));
        s_free_valid = true;
    }
    if (!s_free_valid) {
        ESP_LOGW(TAG, "dung luong trong: esp_vfs_fat_info tra %s "
                      "(total=%llu free=%llu), statvfs free=%llu — ca "
                      "hai deu 0/khong doc duoc tren the %lu MB van "
                      "doc duoc du lieu: coi nhu KHONG RO, hien \"—\"",
                 esp_err_to_name(ferr),
                 (unsigned long long)fat_total,
                 (unsigned long long)fat_free,
                 (unsigned long long)sv_free,
                 (unsigned long)s_card_mb);
    }
    char free_str[20];
    if (s_free_valid) {
        snprintf(free_str, sizeof(free_str), "%lu MB",
                 (unsigned long)s_free_mb);
    } else {
        snprintf(free_str, sizeof(free_str), "—");
    }
    ESP_LOGI(TAG, "mount SD OK: the %lu MB, con trong %s, OCR=0x%lx",
             (unsigned long)s_card_mb, free_str,
             (unsigned long)s_card->ocr);
    return ESP_OK;
}

uint32_t library_card_total_mb(void) {
    return s_card_mb;
}

uint32_t library_card_free_mb(void) {
    return s_free_mb;
}

bool library_card_free_valid(void) {
    return s_free_valid;
}

bool library_is_mounted(void) {
    return s_mounted;
}

esp_err_t library_unmount(void) {
    if (!s_mounted) {
        return ESP_OK;
    }
    /* esp_vfs_fat_sdcard_unmount: f_mount(0) + unregister diskio +
     * deinit host + free(card) (volume duy nhat) — sau loi goi nay
     * s_card khong con dung duoc trong moi truong hop. */
    esp_err_t err = esp_vfs_fat_sdcard_unmount(LIB_MOUNT_POINT, s_card);
    s_mounted = false;
    s_scanned = false;
    s_card = NULL;
    s_count = 0;
    s_highlight = -1;
    s_card_mb = 0;
    s_free_mb = 0;
    s_free_valid = false;
    cover_cache_invalidate();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "unmount SD loi %s — coi nhu da go (card/host "
                      "da giai phong boi IDF)",
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "unmount SD OK — the nhuong cho USB MSC");
    return ESP_OK;
}

/* ------------------------------------------------------------------ */
/* Quét sách                                                           */
/* ------------------------------------------------------------------ */
static bool has_book_ext(const char *name, bool *is_epub) {
    const char *dot = strrchr(name, '.');
    if (!dot) {
        return false;
    }
    if (strcasecmp(dot, ".txt") == 0) {
        *is_epub = false;
        return true;
    }
    if (strcasecmp(dot, ".epub") == 0) {
        *is_epub = true;
        return true;
    }
    return false;
}

static void add_entry(const char *dir, const char *name, bool is_epub,
                      uint32_t size) {
    if (s_count >= LIB_MAX_BOOKS) {
        ESP_LOGW(TAG, "da dat tran %d sach — bo qua %s/%s", LIB_MAX_BOOKS,
                 dir, name);
        return;
    }
    book_entry_t *e = &s_entries[s_count];
    snprintf(e->path, sizeof(e->path), "%s/%s", dir, name);
    /* title = tên file bỏ đuôi mở rộng */
    size_t n = 0;
    const char *dot = strrchr(name, '.');
    size_t tlen = dot ? (size_t)(dot - name) : strlen(name);
    if (tlen >= sizeof(e->title)) {
        tlen = sizeof(e->title) - 1;
    }
    for (n = 0; n < tlen; n++) {
        e->title[n] = name[n];
    }
    e->title[n] = '\0';
    text_utf8_compose_nfc_in_place(e->title);
    e->is_epub = is_epub;
    e->size = size;
    e->md5[0] = '\0';
    s_count++;
}

static int scan_dir(const char *dir) {
    DIR *d = opendir(dir);
    if (!d) {
        ESP_LOGI(TAG, "quet %s: khong mo duoc (bo qua)", dir);
        return 0;
    }
    int found = 0;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        bool is_epub;
        if (!has_book_ext(de->d_name, &is_epub)) {
            continue;
        }
        char full[LIB_PATH_MAX];
        size_t dl = strlen(dir), nl = strlen(de->d_name);
        if (dl + 1 + nl >= sizeof(full)) {
            ESP_LOGW(TAG, "quet %s: ten file qua dai, bo qua: %s", dir,
                     de->d_name);
            continue;
        }
        memcpy(full, dir, dl);
        full[dl] = '/';
        memcpy(full + dl + 1, de->d_name, nl + 1);
        struct stat st;
        if (stat(full, &st) != 0 || !S_ISREG(st.st_mode)) {
            continue;
        }
        add_entry(dir, de->d_name, is_epub, (uint32_t)st.st_size);
        found++;
    }
    closedir(d);
    ESP_LOGI(TAG, "quet %s: %d sach", dir, found);
    return found;
}

static int cmp_entries(const void *a, const void *b) {
    const book_entry_t *ea = a, *eb = b;
    int c = strcasecmp(ea->title, eb->title);
    if (c != 0) {
        return c;
    }
    return strcmp(ea->path, eb->path);
}

static bool resolve_epub_title(const char *path, char md5[33], char *out,
                               size_t cap, int *probe_budget);

static int64_t dir_mtime_of(const char *path) {
    struct stat st;
    if (stat(path, &st) != 0) {
        return -1;
    }
    return (int64_t)st.st_mtime;
}

static int64_t books_dir_mtime(void) {
    char books_dir[LIB_PATH_MAX];
    snprintf(books_dir, sizeof(books_dir), "%s/Books", LIB_MOUNT_POINT);
    int64_t m = dir_mtime_of(books_dir);
    if (m >= 0) {
        return m;
    }
    snprintf(books_dir, sizeof(books_dir), "%s/books", LIB_MOUNT_POINT);
    return dir_mtime_of(books_dir);
}

static bool dir_mtimes_changed(void) {
    char synced[LIB_PATH_MAX];
    snprintf(synced, sizeof(synced), "%s/Books/Synced", LIB_MOUNT_POINT);
    return dir_mtime_of(LIB_MOUNT_POINT) != s_mtime_root ||
           books_dir_mtime() != s_mtime_books ||
           dir_mtime_of(synced) != s_mtime_synced;
}

void library_enter(void) {
    s_list_page = 0;
    s_highlight = -1;
    s_action_index = -1;
    s_count = 0;
    if (!s_entries) {
        s_entries = heap_caps_calloc(LIB_MAX_BOOKS, sizeof(book_entry_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s_entries) {
            ESP_LOGE(TAG, "khong cap phat duoc bang sach (PSRAM) — thu "
                          "vien rong");
            return;
        }
    }
    /* Nae 30/11 (BAN-GIAO 5.3.7): rút/cắm lại thẻ thì s_mounted vẫn
     * true, quét lại chạy trên mount cũ chết → thư viện rỗng tới khi
     * khởi động lại. Hỏi thẻ một lệnh CMD13; thẻ không trả lời (đã rút
     * hoặc thẻ mới chưa khởi tạo) thì mount lại. */
    if (s_mounted && s_card && sdmmc_get_status(s_card) != ESP_OK) {
        ESP_LOGW(TAG, "the khong tra loi CMD13 (rut/cam lai?) — mount lai");
        (void)library_remount();
    }
    if (library_ensure_mounted() != ESP_OK) {
        s_scanned = false;
        return; /* s_count = 0: trang danh sách hiển thị trạng thái rỗng */
    }
    __atomic_store_n(&s_lib_dirty, false, __ATOMIC_RELEASE);
    scan_dir(LIB_MOUNT_POINT);
    /* /Books và /books là MỘT thư mục trên FAT (không phân biệt hoa
     * thường): quét /Books trước, chỉ khi không mở được mới thử /books
     * để tránh liệt kê trùng. */
    char books_dir[LIB_PATH_MAX];
    snprintf(books_dir, sizeof(books_dir), "%s/Books", LIB_MOUNT_POINT);
    DIR *probe = opendir(books_dir);
    if (probe) {
        closedir(probe);
        scan_dir(books_dir);
    } else {
        snprintf(books_dir, sizeof(books_dir), "%s/books", LIB_MOUNT_POINT);
        scan_dir(books_dir);
    }
    /* GĐ5-E (6.16): cây /Books/Synced của mirror OneDrive — quét
     * giới hạn đúng phạm vi mirror: chính thư mục Synced + thư mục
     * con cấp 1 + cấp 2 (đệ quy tối đa 2 cấp như phía cloud). File
     * .mirror-state / .mirror.part không có đuôi sách nên tự bị
     * scan_dir lọc. */
    {
        char synced[LIB_PATH_MAX];
        snprintf(synced, sizeof(synced), "%s/Books/Synced",
                 LIB_MOUNT_POINT);
        DIR *sd = opendir(synced);
        if (sd) {
            closedir(sd);
            scan_dir(synced);
            /* Mang duong dan cap 1 cap PSRAM (khong de tren stack:
             * task su kien stack nho). */
            char (*l1)[LIB_PATH_MAX] = heap_caps_calloc(
                24, LIB_PATH_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (l1) {
                int n_l1 = 0;
                DIR *d1 = opendir(synced);
                if (d1) {
                    struct dirent *de;
                    while ((de = readdir(d1)) != NULL && n_l1 < 24) {
                        if (de->d_name[0] == '.') continue;
                        char full[LIB_PATH_MAX];
                        if (snprintf(full, sizeof(full), "%s/%s", synced,
                                     de->d_name) >= (int)sizeof(full)) {
                            continue;
                        }
                        struct stat st;
                        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                            snprintf(l1[n_l1], sizeof(l1[0]), "%s", full);
                            n_l1++;
                        }
                    }
                    closedir(d1);
                }
                for (int i = 0; i < n_l1; i++) {
                    scan_dir(l1[i]);
                    DIR *d2 = opendir(l1[i]);
                    if (!d2) continue;
                    struct dirent *de;
                    while ((de = readdir(d2)) != NULL) {
                        if (de->d_name[0] == '.') continue;
                        char full[LIB_PATH_MAX];
                        if (snprintf(full, sizeof(full), "%s/%s", l1[i],
                                     de->d_name) >= (int)sizeof(full)) {
                            continue;
                        }
                        struct stat st;
                        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) {
                            scan_dir(full);
                        }
                    }
                    closedir(d2);
                }
                free(l1);
            }
        }
        s_mtime_synced = dir_mtime_of(synced);
    }
    s_mtime_root = dir_mtime_of(LIB_MOUNT_POINT);
    s_mtime_books = books_dir_mtime();

    int probe_budget = L_COLD_TITLE_PROBE_BUDGET;
    for (int i = 0; i < s_count; i++) {
        book_entry_t *e = &s_entries[i];
        if (!e->is_epub) continue;
        char real_title[LIB_TITLE_MAX];
        if (resolve_epub_title(e->path, e->md5, real_title, sizeof(real_title),
                               &probe_budget) &&
            real_title[0]) {
            snprintf(e->title, sizeof(e->title), "%s", real_title);
        }
    }
    if (s_count > 1) {
        qsort(s_entries, (size_t)s_count, sizeof(book_entry_t), cmp_entries);
    }
    s_scanned = true;
    ESP_LOGI(TAG, "thu vien: tong %d sach (trang danh sach %d)", s_count,
             library_list_pages());
}

void library_ensure_scanned(void) {
    bool card_dead = s_mounted && s_card &&
                     sdmmc_get_status(s_card) != ESP_OK;
    if (!s_scanned || __atomic_load_n(&s_lib_dirty, __ATOMIC_ACQUIRE) ||
        card_dead || dir_mtimes_changed()) {
        library_enter();
    }
}

int library_count(void) {
    return s_count;
}

const book_entry_t *library_book(int idx) {
    if (idx < 0 || idx >= s_count) {
        return NULL;
    }
    return &s_entries[idx];
}

const book_entry_t *library_find_by_path(const char *path) {
    if (!path || !path[0] || !s_entries) {
        return NULL;
    }
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_entries[i].path, path) == 0) {
            return &s_entries[i];
        }
    }
    return NULL;
}

int library_list_pages(void) {
    if (s_count <= 0) {
        return 1;
    }
    return (s_count + L_BOOKS_PER_PAGE - 1) / L_BOOKS_PER_PAGE;
}

int library_list_page(void) {
    return s_list_page;
}

int library_highlight(void) {
    return s_highlight;
}

int library_action_index(void) {
    return s_action_index;
}

/* ------------------------------------------------------------------ */
/* Tương tác                                                           */
/* ------------------------------------------------------------------ */
static ui_rect_t cell_rect(int r, int c) {
    ui_rect_t box = {
        L_MARGIN + c * (L_CELL_W + L_COL_GAP),
        L_GRID_TOP + r * (L_CELL_H + L_ROW_GAP),
        L_CELL_W,
        L_CELL_H,
    };
    return box;
}

library_action_t library_turn_list_page(int dir) {
    int pages = library_list_pages();
    int np = s_list_page + dir;
    if (np < 0) np = 0;
    if (np > pages - 1) np = pages - 1;
    if (np == s_list_page) {
        ESP_LOGI(TAG, "danh sach: da o trang %d/%d — khong lật nữa",
                 s_list_page + 1, pages);
        return LIB_ACT_NONE;
    }
    s_list_page = np;
    if (s_count > 0) {
        s_highlight = np * L_BOOKS_PER_PAGE;
        if (s_highlight >= s_count) {
            s_highlight = s_count - 1;
        }
    }
    ESP_LOGI(TAG, "danh sach: sang trang %d/%d (highlight=%d)", np + 1,
             pages, s_highlight);
    return LIB_ACT_PAGE_CHANGED;
}

library_action_t library_move_highlight(int dir) {
    if (s_count <= 0) {
        return LIB_ACT_NONE;
    }
    int nh = s_highlight;
    if (nh < 0) {
        nh = dir > 0 ? 0 : s_count - 1;
    } else {
        nh += dir;
        if (nh < 0) nh = 0;
        if (nh > s_count - 1) nh = s_count - 1;
    }
    if (nh == s_highlight) {
        return LIB_ACT_NONE;
    }
    s_highlight = nh;
    s_list_page = nh / L_BOOKS_PER_PAGE;
    ESP_LOGI(TAG, "danh sach: highlight -> %d (%s), trang %d/%d", nh,
             s_entries[nh].title, s_list_page + 1, library_list_pages());
    return LIB_ACT_PAGE_CHANGED;
}

library_action_t library_handle_tap(int x, int y) {
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        ESP_LOGI(TAG, "thu vien TAP (%d,%d) -> BACK", x, y);
        return LIB_ACT_BACK;
    }
    if (y >= L_ROW_BOTTOM) {
        if (x < FB_W / 2) {
            ESP_LOGI(TAG, "thu vien TAP (%d,%d) -> nut trang truoc", x, y);
            return library_turn_list_page(-1);
        }
        ESP_LOGI(TAG, "thu vien TAP (%d,%d) -> nut trang sau", x, y);
        return library_turn_list_page(1);
    }
    for (int r = 0; r < L_GRID_ROWS; r++) {
        for (int c = 0; c < L_GRID_COLS; c++) {
            int slot_idx = r * L_GRID_COLS + c;
            int idx = s_list_page * L_BOOKS_PER_PAGE + slot_idx;
            if (idx >= s_count) {
                continue;
            }
            if (ui_rect_contains(cell_rect(r, c), x, y)) {
                s_highlight = idx;
                s_action_index = idx;
                const book_entry_t *e = &s_entries[idx];
                ESP_LOGI(TAG, "thu vien TAP (%d,%d) -> o (%d,%d): mo \"%s\" "
                              "(%s, %lu byte)",
                         x, y, r, c, e->title, e->is_epub ? "EPUB" : "TXT",
                         (unsigned long)e->size);
                return e->is_epub ? LIB_ACT_OPEN_EPUB : LIB_ACT_OPEN_TXT;
            }
        }
    }
    ESP_LOGI(TAG, "thu vien TAP (%d,%d) -> (khong trung)", x, y);
    return LIB_ACT_NONE;
}

/* ------------------------------------------------------------------ */
/* Cache bia (PSRAM LRU + /sdcard/.cache/cover-<md5>.bin)              */
/* ------------------------------------------------------------------ */
typedef struct {
    uint32_t magic;
    char title[LIB_TITLE_MAX];
} title_cache_hdr_t;

static void cache_path_of(const char md5[33], char *out, size_t cap) {
    snprintf(out, cap, L_CACHE_DIR "/cover-%s.bin", md5);
}

static void title_cache_path_of(const char md5[33], char *out, size_t cap) {
    snprintf(out, cap, L_CACHE_DIR "/title-%s.bin", md5);
}

static bool read_sd_cover_hdr(const char *cpath, cover_cache_hdr_t *hdr) {
    FILE *f = fopen(cpath, "rb");
    if (!f) {
        return false;
    }
    bool ok = fread(hdr, 1, sizeof(*hdr), f) == sizeof(*hdr) &&
              hdr->magic == L_CACHE_MAGIC && hdr->w == L_THUMB_W &&
              hdr->h == L_THUMB_H && hdr->bpp == 4;
    fclose(f);
    if (ok) {
        hdr->title[LIB_TITLE_MAX - 1] = '\0';
    }
    return ok;
}

static bool read_sd_title_cache(const char *tpath, char *out, size_t cap) {
    FILE *f = fopen(tpath, "rb");
    if (!f) {
        return false;
    }
    title_cache_hdr_t hdr;
    bool ok = fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
              hdr.magic == L_TITLE_CACHE_MAGIC;
    fclose(f);
    if (!ok) {
        return false;
    }
    hdr.title[LIB_TITLE_MAX - 1] = '\0';
    if (out && cap > 0) {
        snprintf(out, cap, "%.*s", (int)(cap - 1), hdr.title);
    }
    return true;
}

static void write_sd_title_cache(const char *tpath, const char *title) {
    if (mkdir(L_CACHE_DIR, 0775) != 0 && errno != EEXIST) {
        return;
    }
    title_cache_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = L_TITLE_CACHE_MAGIC;
    if (title && title[0]) {
        snprintf(hdr.title, sizeof(hdr.title), "%s", title);
    }
    if (!storage_begin(tpath)) {
        return;
    }
    bool ok = storage_write((const uint8_t *)&hdr, (int)sizeof(hdr));
    (void)storage_end(ok);
}

static bool resolve_epub_title(const char *path, char md5[33], char *out,
                               size_t cap, int *probe_budget) {
    if (!out || cap == 0) return false;
    out[0] = '\0';
    if (!path || !path[0]) return false;

    if (md5[0] == '\0') {
        if (!doc_partial_md5_file(path, md5)) {
            return false;
        }
    }
    for (int i = 0; i < L_COVER_SLOTS; i++) {
        if (s_cov_slots[i].valid && strcmp(s_cov_slots[i].md5, md5) == 0) {
            if (s_cov_slots[i].title[0]) {
                snprintf(out, cap, "%.*s", (int)(cap - 1),
                         s_cov_slots[i].title);
                return true;
            }
            return false;
        }
    }
    char cpath[LIB_PATH_MAX];
    cache_path_of(md5, cpath, sizeof(cpath));
    cover_cache_hdr_t chdr;
    if (read_sd_cover_hdr(cpath, &chdr)) {
        if (chdr.title[0]) {
            snprintf(out, cap, "%.*s", (int)(cap - 1), chdr.title);
            return true;
        }
        return false;
    }
    char tpath[LIB_PATH_MAX];
    title_cache_path_of(md5, tpath, sizeof(tpath));
    if (read_sd_title_cache(tpath, out, cap)) {
        return out[0] != '\0';
    }
    if (probe_budget && *probe_budget <= 0) {
        return false;
    }
    if (probe_budget) {
        (*probe_budget)--;
    }
    char tbuf[LIB_TITLE_MAX];
    if (epub_probe_title(path, tbuf, sizeof(tbuf)) == ESP_OK) {
        write_sd_title_cache(tpath, tbuf);
        if (tbuf[0]) {
            snprintf(out, cap, "%.*s", (int)(cap - 1), tbuf);
            return true;
        }
    }
    return false;
}

static cover_slot_t *alloc_lru_slot(void) {
    cover_slot_t *best = &s_cov_slots[0];
    for (int i = 0; i < L_COVER_SLOTS; i++) {
        if (!s_cov_slots[i].valid) {
            best = &s_cov_slots[i];
            break;
        }
        if (s_cov_slots[i].stamp < best->stamp) {
            best = &s_cov_slots[i];
        }
    }
    if (!best->pixels) {
        best->pixels = heap_caps_malloc(L_THUMB_BYTES,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!best->pixels) {
            ESP_LOGW(TAG, "bia cache: het PSRAM (%d byte)", L_THUMB_BYTES);
            return NULL;
        }
    }
    best->valid = false;
    best->has_cover = false;
    best->title[0] = '\0';
    return best;
}

static bool read_sd_cover_cache(const char *cpath, cover_slot_t *slot) {
    FILE *f = fopen(cpath, "rb");
    if (!f) {
        return false;
    }
    cover_cache_hdr_t hdr;
    if (fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        hdr.magic != L_CACHE_MAGIC || hdr.w != L_THUMB_W ||
        hdr.h != L_THUMB_H || hdr.bpp != 4) {
        fclose(f);
        return false;
    }
    hdr.title[LIB_TITLE_MAX - 1] = '\0';
    if (hdr.has_cover) {
        /* Doc qua buffer stack nho de tranh driver SDMMC cap bounce DMA
         * lon trong RAM noi (bai hoc WebFile/WiFi 28/11). */
        uint8_t io[1024];
        size_t off = 0;
        while (off < L_THUMB_BYTES) {
            size_t want = L_THUMB_BYTES - off;
            if (want > sizeof(io)) want = sizeof(io);
            size_t got = fread(io, 1, want, f);
            if (got == 0) {
                fclose(f);
                return false;
            }
            memcpy(slot->pixels + off, io, got);
            off += got;
        }
    }
    fclose(f);
    snprintf(slot->title, sizeof(slot->title), "%s", hdr.title);
    slot->has_cover = hdr.has_cover != 0;
    slot->valid = true;
    return true;
}

static void write_sd_cover_cache(const char *cpath, const cover_slot_t *slot) {
    if (mkdir(L_CACHE_DIR, 0775) != 0 && errno != EEXIST) {
        ESP_LOGW(TAG, "tao %s loi errno=%d", L_CACHE_DIR, errno);
        return;
    }
    cover_cache_hdr_t hdr;
    memset(&hdr, 0, sizeof(hdr));
    hdr.magic = L_CACHE_MAGIC;
    hdr.w = L_THUMB_W;
    hdr.h = L_THUMB_H;
    hdr.has_cover = slot->has_cover ? 1 : 0;
    hdr.bpp = 4;
    snprintf(hdr.title, sizeof(hdr.title), "%s", slot->title);

    if (!storage_begin(cpath)) {
        ESP_LOGW(TAG, "cache bia: storage_begin(%s) loi", cpath);
        return;
    }
    bool ok = storage_write((const uint8_t *)&hdr, (int)sizeof(hdr));
    if (ok && slot->has_cover) {
        ok = storage_write(slot->pixels, L_THUMB_BYTES);
    }
    if (!storage_end(ok) || !ok) {
        ESP_LOGW(TAG, "cache bia: ghi %s loi (errno=%d)", cpath,
                 storage_last_errno());
    } else {
        ESP_LOGI(TAG, "cache bia: da luu %s (bia=%d)", cpath,
                 (int)slot->has_cover);
    }
}

static const cover_slot_t *load_book_thumb(book_entry_t *e) {
    if (!e || !e->is_epub) {
        return NULL;
    }
    if (e->md5[0] == '\0') {
        if (!doc_partial_md5_file(e->path, e->md5)) {
            return NULL;
        }
    }
    for (int i = 0; i < L_COVER_SLOTS; i++) {
        if (s_cov_slots[i].valid && strcmp(s_cov_slots[i].md5, e->md5) == 0) {
            s_cov_slots[i].stamp = ++s_cov_clock;
            return &s_cov_slots[i];
        }
    }
    cover_slot_t *slot = alloc_lru_slot();
    if (!slot) {
        return NULL;
    }
    snprintf(slot->md5, sizeof(slot->md5), "%s", e->md5);

    char cpath[LIB_PATH_MAX];
    cache_path_of(e->md5, cpath, sizeof(cpath));
    if (read_sd_cover_cache(cpath, slot)) {
        slot->stamp = ++s_cov_clock;
        if (slot->title[0]) {
            snprintf(e->title, sizeof(e->title), "%s", slot->title);
        }
        return slot;
    }

    bool has_cov = false;
    esp_err_t err = epub_probe_cover_thumb(e->path, L_THUMB_W, L_THUMB_H,
                                           slot->pixels, slot->title,
                                           sizeof(slot->title), &has_cov);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "probe bia \"%s\" loi %s", e->title,
                 esp_err_to_name(err));
        return NULL;
    }
    slot->has_cover = has_cov;
    slot->valid = true;
    slot->stamp = ++s_cov_clock;
    write_sd_cover_cache(cpath, slot);
    if (slot->title[0]) {
        snprintf(e->title, sizeof(e->title), "%s", slot->title);
    }
    return slot;
}

static void blit_thumb_4bpp(fb_t *fb, int ox, int oy, const uint8_t *src) {
    if ((ox & 1) == 0 && (L_THUMB_W & 1) == 0 && ox >= 0 &&
        ox + L_THUMB_W <= fb->w && oy >= 0 && oy + L_THUMB_H <= fb->h) {
        const size_t sstride = L_THUMB_W / 2;
        const size_t dstride = (size_t)fb->w / 2;
        for (int y = 0; y < L_THUMB_H; y++) {
            memcpy(fb->data + (size_t)(oy + y) * dstride + (size_t)ox / 2,
                   src + (size_t)y * sstride, sstride);
        }
        return;
    }
    for (int y = 0; y < L_THUMB_H; y++) {
        for (int x = 0; x < L_THUMB_W; x++) {
            uint8_t b = src[(size_t)y * (L_THUMB_W / 2) + (size_t)x / 2];
            uint8_t g = (x & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
            fb_set_pixel(fb, ox + x, oy + y, g);
        }
    }
}

static void blit_thumb_4bpp_scaled(fb_t *fb, ui_rect_t box, const uint8_t *src) {
    if (box.w <= 0 || box.h <= 0) {
        return;
    }
    if (box.w == L_THUMB_W && box.h == L_THUMB_H) {
        blit_thumb_4bpp(fb, box.x, box.y, src);
        return;
    }
    for (int y = 0; y < box.h; y++) {
        int sy = y * L_THUMB_H / box.h;
        if (sy >= L_THUMB_H) sy = L_THUMB_H - 1;
        const uint8_t *srow = src + (size_t)sy * (L_THUMB_W / 2);
        for (int x = 0; x < box.w; x++) {
            int sx = x * L_THUMB_W / box.w;
            if (sx >= L_THUMB_W) sx = L_THUMB_W - 1;
            uint8_t b = srow[(size_t)sx / 2];
            uint8_t g = (sx & 1) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0F);
            fb_set_pixel(fb, box.x + x, box.y + y, g);
        }
    }
}

bool library_draw_cover_for_path(fb_t *fb, const char *path, ui_rect_t box,
                                 char *title_out, size_t title_cap) {
    if (title_out && title_cap > 0) {
        title_out[0] = '\0';
    }
    if (!fb || !path || !path[0] || !s_mounted) {
        return false;
    }
    bool is_epub = false;
    if (!has_book_ext(path, &is_epub) || !is_epub) {
        return false;
    }
    book_entry_t *e = NULL;
    if (s_entries) {
        for (int i = 0; i < s_count; i++) {
            if (strcmp(s_entries[i].path, path) == 0) {
                e = &s_entries[i];
                break;
            }
        }
    }
    book_entry_t tmp;
    if (!e) {
        memset(&tmp, 0, sizeof(tmp));
        snprintf(tmp.path, sizeof(tmp.path), "%s", path);
        library_title_from_path(path, tmp.title, sizeof(tmp.title));
        tmp.is_epub = true;
        e = &tmp;
    }
    const cover_slot_t *slot = load_book_thumb(e);
    if (!slot || !slot->valid) {
        return false;
    }
    if (title_out && title_cap > 0 && slot->title[0]) {
        snprintf(title_out, title_cap, "%.*s", (int)(title_cap - 1),
                 slot->title);
    }
    if (!slot->has_cover) {
        return false;
    }
    blit_thumb_4bpp_scaled(fb, box, slot->pixels);
    fb_draw_rect(fb, box.x, box.y, box.w, box.h, 2, FB_GRAY_BLACK);
    return true;
}

bool library_get_book_title(const char *path, char *out, size_t cap) {
    if (!out || cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (!path || !path[0]) {
        return false;
    }
    bool is_epub = false;
    if (!has_book_ext(path, &is_epub) || !is_epub) {
        library_title_from_path(path, out, cap);
        return false;
    }
    book_entry_t *e = NULL;
    if (s_entries) {
        for (int i = 0; i < s_count; i++) {
            if (strcmp(s_entries[i].path, path) == 0) {
                e = &s_entries[i];
                break;
            }
        }
    }
    char md5_local[33] = "";
    char *md5p = e ? e->md5 : md5_local;
    if (s_mounted && resolve_epub_title(path, md5p, out, cap, NULL)) {
        if (e) {
            snprintf(e->title, sizeof(e->title), "%.*s",
                     (int)(sizeof(e->title) - 1), out);
        }
        return true;
    }
    if (e && e->title[0]) {
        snprintf(out, cap, "%.*s", (int)(cap - 1), e->title);
    } else {
        library_title_from_path(path, out, cap);
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* Vẽ                                                                  */
/* ------------------------------------------------------------------ */
static void fmt_size(char *out, size_t n, uint32_t bytes) {
    if (bytes >= 1024 * 1024) {
        snprintf(out, n, "%lu.%lu MB", (unsigned long)(bytes / (1024 * 1024)),
                 (unsigned long)((bytes % (1024 * 1024)) * 10 / (1024 * 1024)));
    } else if (bytes >= 1024) {
        snprintf(out, n, "%lu KB", (unsigned long)(bytes / 1024));
    } else {
        snprintf(out, n, "%lu B", (unsigned long)bytes);
    }
}

static int book_progress_pct(const book_entry_t *e, const store_position_t *pos,
                             bool have_pos) {
    if (reader_is_open() && strcmp(reader_path(), e->path) == 0) {
        return reader_percent();
    }
    if (have_pos && strcmp(pos->path, e->path) == 0) {
        if (pos->pct >= 0) {
            return pos->pct;
        }
        if (pos->total > 0) {
            int pct = pos->page * 100 / pos->total;
            if (pct < 0) pct = 0;
            if (pct > 100) pct = 100;
            return pct;
        }
    }
    store_recent_item_t rec;
    if (store_recent_find(e->path, &rec) && rec.pct >= 0) {
        return rec.pct;
    }
    return -1;
}

static void render_header(fb_t *fb, const char *title) {
    text_draw_top(fb, &vi_bold_21, L_MARGIN, 30, "←", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    char buf[LIB_TITLE_MAX + 8];
    text_truncate(&vi_bold_21, title, buf, sizeof(buf), FB_W - 96 - L_MARGIN);
    text_draw_top(fb, &vi_bold_21, 96, 30, buf, FB_GRAY_BLACK, FB_GRAY_WHITE,
                  0);
    fb_fill_rect(fb, L_MARGIN, L_DIVIDER_Y, FB_W - 2 * L_MARGIN, 2, 8);
}

static void render_grid_cell(fb_t *fb, int r, int c, book_entry_t *e,
                             bool highlighted, const store_position_t *pos,
                             bool have_pos) {
    ui_rect_t cell = cell_rect(r, c);
    fb_draw_round_rect(fb, cell.x, cell.y, cell.w, cell.h, 10, 2, 11);
    if (highlighted) {
        fb_draw_round_rect(fb, cell.x - 4, cell.y - 4, cell.w + 8, cell.h + 8,
                           12, 4, FB_GRAY_BLACK);
    }

    ui_rect_t cov = {cell.x + L_THUMB_PAD, cell.y + L_THUMB_PAD, L_THUMB_W,
                     L_THUMB_H};
    const cover_slot_t *slot = load_book_thumb(e);
    const char *disp_title =
        (slot && slot->valid && slot->title[0]) ? slot->title : e->title;

    if (slot && slot->valid && slot->has_cover) {
        blit_thumb_4bpp(fb, cov.x, cov.y, slot->pixels);
        fb_draw_rect(fb, cov.x, cov.y, cov.w, cov.h, 2, FB_GRAY_BLACK);
    } else {
        fb_fill_rect(fb, cov.x, cov.y, cov.w, cov.h, 14);
        fb_draw_rect(fb, cov.x, cov.y, cov.w, cov.h, 2, FB_GRAY_BLACK);
        const char *tag = e->is_epub ? "EPUB" : "TXT";
        int tw = text_width(&vi_regular_14, tag);
        fb_fill_rect(fb, cov.x + 8, cov.y + 8, tw + 14, 34, FB_GRAY_BLACK);
        text_draw_top(fb, &vi_regular_14, cov.x + 15, cov.y + 8, tag,
                      FB_GRAY_WHITE, FB_GRAY_BLACK, 0);
        text_draw_in_box(fb, cov.x + 6, cov.y + 52, cov.w - 12,
                         cov.h - 90, disp_title, FB_GRAY_BLACK, 14);
    }

    int pct = book_progress_pct(e, pos, have_pos);
    if (pct > 0) {
        char bstr[12];
        if (pct >= 100) {
            snprintf(bstr, sizeof(bstr), "Xong");
        } else {
            snprintf(bstr, sizeof(bstr), "%d%%", pct);
        }
        int bw = text_width(&vi_regular_14, bstr) + 12;
        int bh = 32;
        int bx = cov.x + cov.w - bw - 6;
        int by = cov.y + cov.h - bh - 6;
        fb_fill_rect(fb, bx, by, bw, bh, FB_GRAY_BLACK);
        text_draw_top(fb, &vi_regular_14, bx + 6, by - 1, bstr,
                      FB_GRAY_WHITE, FB_GRAY_BLACK, 0);
    }

    /* Thanh tien do ngay duoi bia (kieu LeafHome pbBook). */
    int bar_y = cov.y + cov.h + 10;
    fb_fill_rect(fb, cov.x, bar_y, cov.w, 8, 13);
    fb_draw_rect(fb, cov.x, bar_y, cov.w, 8, 1, 9);
    if (pct > 0) {
        int fw = cov.w * pct / 100;
        if (fw < 4) fw = 4;
        if (fw > cov.w) fw = cov.w;
        fb_fill_rect(fb, cov.x, bar_y, fw, 8, FB_GRAY_BLACK);
    }

    /* Ten sach toi da 2 dong, cat "…" o dong 2. */
    int title_y = bar_y + 16;
    int nl = text_draw_2lines(fb, &vi_regular_14, cov.x, title_y, cov.w,
                              disp_title, FB_GRAY_BLACK, FB_GRAY_WHITE);
    if (nl < 1) nl = 1;

    char sub[48];
    if (pct >= 0) {
        snprintf(sub, sizeof(sub), "%s · %d%%", e->is_epub ? "EPUB" : "TXT",
                 pct);
    } else {
        char sz[20];
        fmt_size(sz, sizeof(sz), e->size);
        snprintf(sub, sizeof(sub), "%s · %s", e->is_epub ? "EPUB" : "TXT", sz);
    }
    char sub_fit[48];
    text_truncate(&vi_regular_14, sub, sub_fit, sizeof(sub_fit), cov.w);
    text_draw_top(fb, &vi_regular_14, cov.x,
                  title_y + nl * (int)vi_regular_14.advance_y + 4, sub_fit,
                  FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

void library_render(fb_t *fb) {
    fb_clear(fb, FB_GRAY_WHITE);
    render_header(fb, "Thư viện");

    if (!s_mounted) {
        text_draw_top(fb, &vi_bold_17, L_MARGIN, 200,
                      "Chưa có thẻ SD.", FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        text_draw_wrapped(
            fb, &vi_regular_14, L_MARGIN, 256, FB_W - 2 * L_MARGIN,
            vi_regular_14.advance_y, 0,
            "Cắm thẻ nhớ có sách .txt / .epub ở thư mục gốc hoặc thư mục "
            "Books trên thẻ, rồi vào lại trang này.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        return;
    }
    if (s_count == 0) {
        text_draw_top(fb, &vi_bold_17, L_MARGIN, 200,
                      "Không tìm thấy sách nào.", FB_GRAY_BLACK,
                      FB_GRAY_WHITE, 0);
        int ny = text_draw_wrapped(
            fb, &vi_regular_14, L_MARGIN, 256, FB_W - 2 * L_MARGIN,
            vi_regular_14.advance_y, 0,
            "Đã quét: thư mục gốc thẻ, /Books, /books.",
            FB_GRAY_BLACK, FB_GRAY_WHITE);
        text_draw_wrapped(
            fb, &vi_regular_14, L_MARGIN, ny + 4, FB_W - 2 * L_MARGIN,
            vi_regular_14.advance_y, 0,
            "Nhận sách .txt và .epub.", FB_GRAY_BLACK, FB_GRAY_WHITE);
        return;
    }

    store_position_t pos;
    bool have_pos = store_load_position(&pos);

    int base = s_list_page * L_BOOKS_PER_PAGE;
    for (int r = 0; r < L_GRID_ROWS; r++) {
        for (int c = 0; c < L_GRID_COLS; c++) {
            int idx = base + r * L_GRID_COLS + c;
            if (idx >= s_count) {
                break;
            }
            render_grid_cell(fb, r, c, &s_entries[idx], idx == s_highlight,
                             &pos, have_pos);
        }
    }

    /* Chân trang: [Trang trước]  Trang x / y  [Trang sau]; dòng dưới
     * tổng số sách. Nút mờ khi không lật được về phía đó. */
    int pages = library_list_pages();
    bool can_prev = s_list_page > 0, can_next = s_list_page + 1 < pages;
    fb_draw_round_rect(fb, L_MARGIN, L_PG_BTN_Y, L_PG_BTN_W, L_PG_BTN_H, 12,
                       can_prev ? 3 : 1, can_prev ? FB_GRAY_BLACK : 10);
    text_draw_in_box(fb, L_MARGIN, L_PG_BTN_Y, L_PG_BTN_W, L_PG_BTN_H,
                     "Trang trước", can_prev ? FB_GRAY_BLACK : 9,
                     FB_GRAY_WHITE);
    fb_draw_round_rect(fb, FB_W - L_MARGIN - L_PG_BTN_W, L_PG_BTN_Y,
                       L_PG_BTN_W, L_PG_BTN_H, 12, can_next ? 3 : 1,
                       can_next ? FB_GRAY_BLACK : 10);
    text_draw_in_box(fb, FB_W - L_MARGIN - L_PG_BTN_W, L_PG_BTN_Y,
                     L_PG_BTN_W, L_PG_BTN_H, "Trang sau",
                     can_next ? FB_GRAY_BLACK : 9, FB_GRAY_WHITE);
    char mid[32];
    snprintf(mid, sizeof(mid), "%d / %d", s_list_page + 1, pages);
    text_draw_centered(fb, &vi_bold_17, FB_W / 2, L_PG_BTN_Y + 14, mid,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
    char cnt[48];
    snprintf(cnt, sizeof(cnt), "%d cuốn sách", s_count);
    text_draw_centered(fb, &vi_regular_14, FB_W / 2, FB_H - 44, cnt,
                       FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
}

void library_render_epub_note(fb_t *fb, const book_entry_t *book) {
    fb_clear(fb, FB_GRAY_WHITE);
    render_header(fb, book ? book->title : "EPUB");
    text_draw_top(fb, &vi_bold_17, L_MARGIN, 200,
                  "Không mở được sách EPUB này.", FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    int y = text_draw_wrapped(
        fb, &vi_regular_14, L_MARGIN, 256, FB_W - 2 * L_MARGIN,
        vi_regular_14.advance_y, 0,
        "File có thể bị lỗi, hoặc máy không đủ bộ nhớ. Hãy thử chép lại "
        "file, hoặc mở một sách khác.",
        FB_GRAY_BLACK, FB_GRAY_WHITE);
    if (book) {
        char line[LIB_PATH_MAX + 48];
        char sz[20];
        fmt_size(sz, sizeof(sz), book->size);
        snprintf(line, sizeof(line), "File: %s (%s)", book->path, sz);
        char tbuf[LIB_PATH_MAX + 48];
        text_truncate(&vi_regular_14, line, tbuf, sizeof(tbuf),
                      FB_W - 2 * L_MARGIN);
        y += 8;
        text_draw_top(fb, &vi_regular_14, L_MARGIN, y, tbuf, FB_GRAY_BLACK, FB_GRAY_WHITE, 0);
        y += vi_regular_14.advance_y;
    }
    text_draw_wrapped(
        fb, &vi_regular_14, L_MARGIN, y + 18, FB_W - 2 * L_MARGIN,
        vi_regular_14.advance_y, 2,
        "Chạm ← ở góc trên-trái để về Thư viện.", FB_GRAY_BLACK,
        FB_GRAY_WHITE);
}

void library_title_from_path(const char *path, char *out, size_t out_size) {
    if (!out || out_size == 0) {
        return;
    }
    out[0] = '\0';
    if (!path) {
        return;
    }
    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    const char *dot = strrchr(base, '.');
    size_t n = dot ? (size_t)(dot - base) : strlen(base);
    if (n >= out_size) {
        n = out_size - 1;
    }
    memcpy(out, base, n);
    out[n] = '\0';
    text_utf8_compose_nfc_in_place(out);
}
