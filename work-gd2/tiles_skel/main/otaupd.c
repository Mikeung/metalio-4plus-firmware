// otaupd.c — xem otaupd.h.
#include "otaupd.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "fonts.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "fw_version.h"
#include "psa/crypto.h" /* IDF v6: SHA-256 qua PSA Crypto (mbedtls
                         * legacy da bo); PSA duoc IDF tu init o boot */
#include "text.h"
#include "ui.h"
#include "wifi_manager.h"

static const char *TAG = "otaupd";

#define OTA_DEFAULT_MANIFEST_URL \
    "https://metalio.special-equip.com/fw/manifest.json"
#define OTA_MANIFEST_MAX 2048
#define OTA_IO_BUF 4096
#define OTA_FLASH_CHUNK 1024 /* stage RAM noi cho esp_ota_write */
#define OTA_HTTP_TIMEOUT_MS 20000

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static ota_status_t s_status = {
    .phase = OTA_PHASE_IDLE,
    .progress_pct = -1,
    .manifest_url = OTA_DEFAULT_MANIFEST_URL,
    .message = "Chưa kiểm tra cập nhật",
};
static TaskHandle_t s_task;
static char s_bin_url[256];
static char s_bin_sha[65];

static void set_phase(ota_phase_t ph, const char *msg) {
    portENTER_CRITICAL(&s_mux);
    s_status.phase = ph;
    if (msg) {
        snprintf(s_status.message, sizeof(s_status.message), "%s", msg);
    }
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "phase=%d: %s", (int)ph, msg ? msg : "");
}

void otaupd_status(ota_status_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_mux);
}

bool otaupd_busy(void) {
    ota_phase_t ph;
    portENTER_CRITICAL(&s_mux);
    ph = s_status.phase;
    portEXIT_CRITICAL(&s_mux);
    return ph == OTA_PHASE_CHECKING || ph == OTA_PHASE_DOWNLOADING;
}

/* --- URL manifest tu the ------------------------------------------- */
void otaupd_init(void) {
    char url[sizeof(s_status.manifest_url)] = "";
    FILE *f = fopen("/sdcard/fwupdate.txt", "r");
    if (f) {
        if (fgets(url, sizeof(url), f)) {
            url[strcspn(url, "\r\n")] = '\0';
        }
        fclose(f);
    }
    portENTER_CRITICAL(&s_mux);
    if (url[0]) {
        snprintf(s_status.manifest_url, sizeof(s_status.manifest_url),
                 "%s", url);
    } else {
        snprintf(s_status.manifest_url, sizeof(s_status.manifest_url),
                 "%s", OTA_DEFAULT_MANIFEST_URL);
    }
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "manifest URL: %s%s", s_status.manifest_url,
             url[0] ? " (tu /sdcard/fwupdate.txt)" : " (mac dinh)");
}

/* --- So phien ban x.y.z (bo hau to sau dau '-') --------------------- */
static bool parse_ver(const char *s, int v[3]) {
    while (*s && (*s < '0' || *s > '9')) s++;
    v[0] = v[1] = v[2] = 0;
    int n = 0;
    for (int i = 0; i < 3 && *s; i++) {
        if (*s < '0' || *s > '9') break;
        int val = 0;
        while (*s >= '0' && *s <= '9') {
            val = val * 10 + (*s - '0');
            s++;
        }
        v[i] = val;
        n++;
        if (*s == '.') s++;
        else break;
    }
    return n > 0;
}

static int cmp_ver(const char *a, const char *b) {
    int va[3], vb[3];
    parse_ver(a, va);
    parse_ver(b, vb);
    for (int i = 0; i < 3; i++) {
        if (va[i] != vb[i]) return va[i] > vb[i] ? 1 : -1;
    }
    return 0;
}

/* --- HTTP GET nho (manifest) ---------------------------------------- */
static esp_err_t http_get_small(const char *url, char *out, size_t out_sz,
                                int *http_status) {
    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 15000,
        .buffer_size = 1024,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) return ESP_ERR_NO_MEM;
    esp_err_t err = esp_http_client_open(cl, 0);
    if (err == ESP_OK) {
        esp_http_client_fetch_headers(cl);
        *http_status = esp_http_client_get_status_code(cl);
        int total = 0;
        while (total < (int)out_sz - 1) {
            int r = esp_http_client_read(cl, out + total,
                                         (int)out_sz - 1 - total);
            if (r < 0) { err = ESP_FAIL; break; }
            if (r == 0) break;
            total += r;
        }
        out[total] = '\0';
        if (err == ESP_OK && total >= (int)out_sz - 1) {
            /* con du lieu chua doc -> manifest qua lon */
            char junk[64];
            if (esp_http_client_read(cl, junk, sizeof(junk)) > 0) {
                err = ESP_ERR_NO_MEM;
            }
        }
    }
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    return err;
}

/* --- Task nen: kiem tra / tai ban moi ------------------------------- */
typedef enum { JOB_CHECK = 0, JOB_UPDATE } job_t;
static job_t s_job;

static void job_fail(const char *fmt, ...) {
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    set_phase(OTA_PHASE_ERROR, msg);
}

static void do_check(void) {
    otaupd_init(); /* doc lai URL (the co the moi doi) */
    char url[sizeof(s_status.manifest_url)];
    portENTER_CRITICAL(&s_mux);
    snprintf(url, sizeof(url), "%s", s_status.manifest_url);
    portEXIT_CRITICAL(&s_mux);
    ESP_LOGI(TAG, "kiem tra cap nhat: GET %s (dang chay %s)", url,
             FW_VERSION_STR);
    char *body = heap_caps_malloc(OTA_MANIFEST_MAX,
                                  MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!body) { job_fail("Hết bộ nhớ khi kiểm tra"); return; }
    int status = 0;
    esp_err_t err = http_get_small(url, body, OTA_MANIFEST_MAX, &status);
    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "tai manifest loi: %s, HTTP %d",
                 esp_err_to_name(err), status);
        job_fail("Không tải được manifest (HTTP %d)", status);
        heap_caps_free(body);
        return;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    if (!root) { job_fail("Manifest không phải JSON hợp lệ"); return; }
    const cJSON *jver = cJSON_GetObjectItem(root, "version");
    const cJSON *jurl = cJSON_GetObjectItem(root, "url");
    const cJSON *jsha = cJSON_GetObjectItem(root, "sha256");
    const cJSON *jsize = cJSON_GetObjectItem(root, "size");
    bool valid = cJSON_IsString(jver) && cJSON_IsString(jurl) &&
                 strlen(jurl->valuestring) < sizeof(s_bin_url) &&
                 cJSON_IsString(jsha) &&
                 strlen(jsha->valuestring) == 64;
    if (!valid) {
        cJSON_Delete(root);
        job_fail("Manifest thiếu version/url/sha256");
        return;
    }
    char ver[24];
    snprintf(ver, sizeof(ver), "%s", jver->valuestring);
    snprintf(s_bin_url, sizeof(s_bin_url), "%s", jurl->valuestring);
    snprintf(s_bin_sha, sizeof(s_bin_sha), "%s", jsha->valuestring);
    uint32_t size = cJSON_IsNumber(jsize) ? (uint32_t)jsize->valuedouble
                                          : 0;
    cJSON_Delete(root);
    ESP_LOGI(TAG, "manifest: version=%s size=%lu url=%s", ver,
             (unsigned long)size, s_bin_url);
    portENTER_CRITICAL(&s_mux);
    snprintf(s_status.new_version, sizeof(s_status.new_version), "%s",
             ver);
    s_status.new_size = size;
    portEXIT_CRITICAL(&s_mux);
    if (cmp_ver(ver, FW_VERSION_STR) > 0) {
        char msg[160];
        snprintf(msg, sizeof(msg), "Có bản mới %s (%lu byte)", ver,
                 (unsigned long)size);
        set_phase(OTA_PHASE_AVAILABLE, msg);
    } else {
        char msg[160];
        snprintf(msg, sizeof(msg), "Đã là bản mới nhất (%s)",
                 FW_VERSION_STR);
        set_phase(OTA_PHASE_UPTODATE, msg);
    }
}

static void do_update(void) {
    const esp_partition_t *next = esp_ota_get_next_update_partition(NULL);
    const esp_partition_t *run = esp_ota_get_running_partition();
    if (!next) {
        job_fail("Không tìm thấy phân vùng OTA trống");
        return;
    }
    ESP_LOGI(TAG, "OTA: dang chay tu %s @0x%lx, se ghi vao %s @0x%lx "
                  "(%lu byte)",
             run ? run->label : "?", run ? (unsigned long)run->address : 0,
             next->label, (unsigned long)next->address,
             (unsigned long)next->size);
    uint32_t expect_size;
    portENTER_CRITICAL(&s_mux);
    expect_size = s_status.new_size;
    s_status.progress_pct = 0;
    portEXIT_CRITICAL(&s_mux);

    esp_http_client_config_t cfg = {
        .url = s_bin_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = OTA_HTTP_TIMEOUT_MS,
        .buffer_size = OTA_IO_BUF,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) { job_fail("Hết bộ nhớ khi tạo HTTP client"); return; }
    esp_err_t err = esp_http_client_open(cl, 0);
    if (err != ESP_OK) {
        job_fail("Không mở được URL bản mới (%s)", esp_err_to_name(err));
        esp_http_client_cleanup(cl);
        return;
    }
    esp_http_client_fetch_headers(cl);
    int status = esp_http_client_get_status_code(cl);
    int64_t clen = esp_http_client_get_content_length(cl);
    if (status != 200) {
        job_fail("Tải bản mới: HTTP %d", status);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }
    if (expect_size > 0 && clen > 0 && (uint32_t)clen != expect_size) {
        job_fail("Kích thước lệch manifest: server %lld, manifest %lu",
                 (long long)clen, (unsigned long)expect_size);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }
    uint32_t total = expect_size ? expect_size
                                  : (clen > 0 ? (uint32_t)clen : 0);
    if (total > next->size) {
        job_fail("Bản mới (%lu) lớn hơn phân vùng OTA (%lu)",
                 (unsigned long)total, (unsigned long)next->size);
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }

    /* Buffer doc mang 4096 B o PSRAM; stage 1024 B o RAM noi de
     * esp_ota_write khong doc PSRAM khi cache tat luc ghi flash. */
    uint8_t *buf = heap_caps_malloc(OTA_IO_BUF,
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint8_t *stage = heap_caps_malloc(OTA_FLASH_CHUNK,
                                      MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!buf || !stage) {
        heap_caps_free(buf);
        heap_caps_free(stage);
        job_fail("Hết bộ nhớ khi tải");
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }
    esp_ota_handle_t ota = 0;
    err = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &ota);
    if (err != ESP_OK) {
        heap_caps_free(buf);
        heap_caps_free(stage);
        job_fail("esp_ota_begin lỗi %s", esp_err_to_name(err));
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }
    psa_hash_operation_t sha = PSA_HASH_OPERATION_INIT;
    if (psa_hash_setup(&sha, PSA_ALG_SHA_256) != PSA_SUCCESS) {
        esp_ota_abort(ota);
        heap_caps_free(buf);
        heap_caps_free(stage);
        job_fail("Không khởi tạo được SHA-256");
        esp_http_client_close(cl);
        esp_http_client_cleanup(cl);
        return;
    }
    uint32_t written = 0;
    int last_log_pct = -10;
    err = ESP_OK;
    while (true) {
        int r = esp_http_client_read(cl, (char *)buf, OTA_IO_BUF);
        if (r < 0) { err = ESP_FAIL; break; }
        if (r == 0) break;
        if (psa_hash_update(&sha, buf, r) != PSA_SUCCESS) {
            err = ESP_FAIL;
            break;
        }
        int off = 0;
        while (off < r) {
            int chunk = r - off;
            if (chunk > OTA_FLASH_CHUNK) chunk = OTA_FLASH_CHUNK;
            memcpy(stage, buf + off, (size_t)chunk);
            err = esp_ota_write(ota, stage, (size_t)chunk);
            if (err != ESP_OK) break;
            off += chunk;
        }
        if (err != ESP_OK) break;
        written += (uint32_t)r;
        if (total > 0) {
            int pct = (int)(written * 100u / total);
            if (pct > 100) pct = 100;
            portENTER_CRITICAL(&s_mux);
            s_status.progress_pct = pct;
            portEXIT_CRITICAL(&s_mux);
            if (pct >= last_log_pct + 10) {
                last_log_pct = pct;
                ESP_LOGI(TAG, "OTA: da tai %d%% (%lu/%lu byte)", pct,
                         (unsigned long)written, (unsigned long)total);
            }
        }
        wifi_manager_notify_interaction(); /* dang tai: giu WiFi song */
    }
    heap_caps_free(buf);
    heap_caps_free(stage);
    esp_http_client_close(cl);
    esp_http_client_cleanup(cl);
    if (err != ESP_OK) {
        esp_ota_abort(ota);
        psa_hash_abort(&sha);
        job_fail("Tải/ghi OTA lỗi %s sau %lu byte", esp_err_to_name(err),
                 (unsigned long)written);
        return;
    }
    if (total > 0 && written != total) {
        esp_ota_abort(ota);
        psa_hash_abort(&sha);
        job_fail("Tải thiếu: %lu/%lu byte", (unsigned long)written,
                 (unsigned long)total);
        return;
    }
    uint8_t digest[32];
    size_t digest_len = 0;
    if (psa_hash_finish(&sha, digest, sizeof(digest), &digest_len) !=
            PSA_SUCCESS ||
        digest_len != sizeof(digest)) {
        esp_ota_abort(ota);
        job_fail("Tính SHA-256 lỗi ở bước cuối");
        return;
    }
    char hex[65];
    for (int i = 0; i < 32; i++) {
        snprintf(hex + i * 2, 3, "%02x", digest[i]);
    }
    if (strcasecmp(hex, s_bin_sha) != 0) {
        esp_ota_abort(ota);
        ESP_LOGE(TAG, "OTA: SHA-256 KHONG KHOP — manifest %s, tai ve %s",
                 s_bin_sha, hex);
        job_fail("SHA-256 không khớp — huỷ, giữ bản cũ");
        return;
    }
    ESP_LOGI(TAG, "OTA: SHA-256 khop (%s...), %lu byte",
             hex, (unsigned long)written);
    err = esp_ota_end(ota); /* IDF tu kiem tra anh app (checksum/signature) */
    if (err != ESP_OK) {
        job_fail("esp_ota_end lỗi %s — ảnh không hợp lệ",
                 esp_err_to_name(err));
        return;
    }
    err = esp_ota_set_boot_partition(next);
    if (err != ESP_OK) {
        job_fail("set_boot_partition lỗi %s", esp_err_to_name(err));
        return;
    }
    esp_app_desc_t desc;
    if (esp_ota_get_partition_description(next, &desc) == ESP_OK) {
        ESP_LOGI(TAG, "OTA: ban moi o %s — version app %s, project %s",
                 next->label, desc.version, desc.project_name);
    }
    portENTER_CRITICAL(&s_mux);
    s_status.progress_pct = 100;
    portEXIT_CRITICAL(&s_mux);
    set_phase(OTA_PHASE_DONE,
              "Đã cập nhật xong — máy sẽ khởi động lại vào bản mới");
}

static void ota_task(void *arg) {
    if (s_job == JOB_CHECK) {
        do_check();
    } else {
        do_update();
    }
    s_task = NULL;
    vTaskDelete(NULL);
}

static esp_err_t start_job(job_t job, ota_phase_t busy_phase) {
    if (s_task) return ESP_ERR_INVALID_STATE;
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        set_phase(OTA_PHASE_ERROR,
                  "Chưa có WiFi — bật WiFi ở tile WiFi trước");
        return ESP_ERR_INVALID_STATE;
    }
    s_job = job;
    set_phase(busy_phase,
              job == JOB_CHECK ? "Đang tải manifest…" : "Đang tải bản mới…");
    if (xTaskCreate(ota_task, "otaupd", 8192, NULL, 5, &s_task) != pdPASS) {
        set_phase(OTA_PHASE_ERROR, "Không tạo được task OTA");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t otaupd_start_check(void) {
    if (otaupd_busy()) return ESP_ERR_INVALID_STATE;
    return start_job(JOB_CHECK, OTA_PHASE_CHECKING);
}

esp_err_t otaupd_start_update(void) {
    ota_status_t st;
    otaupd_status(&st);
    if (st.phase != OTA_PHASE_AVAILABLE) return ESP_ERR_INVALID_STATE;
    return start_job(JOB_UPDATE, OTA_PHASE_DOWNLOADING);
}

/* --- Nap OTA cuc bo tu webfile (task stack RAM noi) ------------------ */
#define OTA_LOC_CHUNK 1024

typedef enum {
    LOC_OP_BEGIN = 0,
    LOC_OP_WRITE,
    LOC_OP_END,
} loc_op_t;

typedef struct {
    loc_op_t op;
    const uint8_t *data;
    size_t len;
    bool commit;
    char *err_msg;
    size_t err_sz;
    char *out_ver;
    size_t out_ver_sz;
    esp_err_t result;
} loc_req_t;

static QueueHandle_t s_loc_queue;
static SemaphoreHandle_t s_loc_done;
static loc_req_t s_loc_req;
static volatile bool s_loc_active;

static void loc_set_err(loc_req_t *r, const char *fmt, ...) {
    char msg[160];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    if (r->err_msg && r->err_sz > 0) {
        snprintf(r->err_msg, r->err_sz, "%s", msg);
    }
    set_phase(OTA_PHASE_ERROR, msg);
}

static void ota_local_task(void *arg) {
    (void)arg;
    const esp_partition_t *next = NULL;
    esp_ota_handle_t ota = 0;
    uint32_t written = 0;
    bool done = false;
    /* Bo dem staging tren stack RAM noi de esp_ota_write khong doc
     * PSRAM khi cache bi tat luc ghi flash. */
    uint8_t stage[OTA_LOC_CHUNK];

    while (!done) {
        loc_req_t req;
        if (xQueueReceive(s_loc_queue, &req, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        esp_err_t res = ESP_OK;
        switch (req.op) {
            case LOC_OP_BEGIN: {
                next = esp_ota_get_next_update_partition(NULL);
                const esp_partition_t *run = esp_ota_get_running_partition();
                if (!next) {
                    loc_set_err(&req, "Khong tim thay phan vung OTA trong");
                    res = ESP_ERR_NOT_FOUND;
                    done = true;
                    break;
                }
                res = esp_ota_begin(next, OTA_WITH_SEQUENTIAL_WRITES, &ota);
                if (res != ESP_OK) {
                    loc_set_err(&req, "esp_ota_begin loi %s",
                                esp_err_to_name(res));
                    ota = 0;
                    done = true;
                    break;
                }
                ESP_LOGI(TAG,
                         "OTA web: dang chay %s @0x%lx, ghi vao %s @0x%lx "
                         "(%lu byte)",
                         run ? run->label : "?",
                         run ? (unsigned long)run->address : 0,
                         next->label, (unsigned long)next->address,
                         (unsigned long)next->size);
                break;
            }
            case LOC_OP_WRITE: {
                if (!ota || !next) {
                    res = ESP_ERR_INVALID_STATE;
                    break;
                }
                if (written + (uint32_t)req.len > next->size) {
                    esp_ota_abort(ota);
                    ota = 0;
                    loc_set_err(&req,
                                "Firmware (%lu byte) vuot phan vung OTA (%lu)",
                                (unsigned long)(written + req.len),
                                (unsigned long)next->size);
                    res = ESP_ERR_INVALID_SIZE;
                    break;
                }
                memcpy(stage, req.data, req.len);
                res = esp_ota_write(ota, stage, req.len);
                if (res != ESP_OK) {
                    esp_ota_abort(ota);
                    ota = 0;
                    loc_set_err(&req, "esp_ota_write loi %s (offset %lu)",
                                esp_err_to_name(res), (unsigned long)written);
                    break;
                }
                written += (uint32_t)req.len;
                wifi_manager_notify_interaction();
                break;
            }
            case LOC_OP_END: {
                done = true;
                if (!req.commit) {
                    if (ota) {
                        esp_ota_abort(ota);
                        ota = 0;
                        set_phase(OTA_PHASE_ERROR,
                                  "Da huy cap nhat OTA qua web");
                    }
                    res = ESP_FAIL;
                    break;
                }
                if (!ota || written == 0) {
                    if (ota) {
                        esp_ota_abort(ota);
                        ota = 0;
                    }
                    loc_set_err(&req, "File firmware rong");
                    res = ESP_ERR_INVALID_ARG;
                    break;
                }
                res = esp_ota_end(ota);
                ota = 0;
                if (res != ESP_OK) {
                    loc_set_err(&req, "Anh firmware khong hop le (%s)",
                                esp_err_to_name(res));
                    break;
                }
                res = esp_ota_set_boot_partition(next);
                if (res != ESP_OK) {
                    loc_set_err(&req, "set_boot_partition loi %s",
                                esp_err_to_name(res));
                    break;
                }
                esp_app_desc_t desc;
                if (esp_ota_get_partition_description(next, &desc) == ESP_OK) {
                    portENTER_CRITICAL(&s_mux);
                    strlcpy(s_status.new_version, desc.version,
                            sizeof(s_status.new_version));
                    portEXIT_CRITICAL(&s_mux);
                    if (req.out_ver && req.out_ver_sz > 0) {
                        snprintf(req.out_ver, req.out_ver_sz, "%s",
                                 desc.version);
                    }
                    ESP_LOGI(TAG,
                             "OTA web: ban moi o %s — version %s, project %s "
                             "(%lu byte)",
                             next->label, desc.version, desc.project_name,
                             (unsigned long)written);
                }
                portENTER_CRITICAL(&s_mux);
                s_status.progress_pct = 100;
                portEXIT_CRITICAL(&s_mux);
                break;
            }
        }
        if (done) {
            s_loc_active = false;
        }
        s_loc_req.result = res;
        xSemaphoreGive(s_loc_done);
    }
    vTaskDelete(NULL);
}

static esp_err_t loc_call(void) {
    s_loc_req.result = ESP_FAIL;
    if (xQueueSend(s_loc_queue, &s_loc_req, portMAX_DELAY) != pdTRUE) {
        return ESP_FAIL;
    }
    xSemaphoreTake(s_loc_done, portMAX_DELAY);
    return s_loc_req.result;
}

esp_err_t otaupd_local_begin(char *err_msg, size_t err_sz) {
    if (err_msg && err_sz > 0) err_msg[0] = '\0';
    portENTER_CRITICAL(&s_mux);
    bool busy = s_task != NULL || s_loc_active ||
                s_status.phase == OTA_PHASE_CHECKING ||
                s_status.phase == OTA_PHASE_DOWNLOADING ||
                s_status.phase == OTA_PHASE_DONE;
    if (!busy) {
        s_loc_active = true;
        s_status.phase = OTA_PHASE_DOWNLOADING;
        s_status.progress_pct = -1;
        snprintf(s_status.new_version, sizeof(s_status.new_version), "web");
        s_status.new_size = 0;
        snprintf(s_status.message, sizeof(s_status.message),
                 "Đang nạp firmware qua web…");
    }
    portEXIT_CRITICAL(&s_mux);
    if (busy) {
        if (err_msg && err_sz > 0) {
            snprintf(err_msg, err_sz, "Dang co phien OTA khac");
        }
        return ESP_ERR_INVALID_STATE;
    }
    if (!s_loc_queue) s_loc_queue = xQueueCreate(1, sizeof(loc_req_t));
    if (!s_loc_done) s_loc_done = xSemaphoreCreateBinary();
    if (!s_loc_queue || !s_loc_done) {
        s_loc_active = false;
        set_phase(OTA_PHASE_ERROR, "Het bo nho khi tao hang doi OTA");
        return ESP_ERR_NO_MEM;
    }
    /* xTaskCreate dung stack RAM noi (bat buoc khi ghi SPI flash). */
    if (xTaskCreate(ota_local_task, "ota_local", 6144, NULL, 5, NULL) !=
        pdPASS) {
        s_loc_active = false;
        set_phase(OTA_PHASE_ERROR, "Khong tao duoc task OTA cuc bo");
        return ESP_ERR_NO_MEM;
    }
    memset(&s_loc_req, 0, sizeof(s_loc_req));
    s_loc_req.op = LOC_OP_BEGIN;
    s_loc_req.err_msg = err_msg;
    s_loc_req.err_sz = err_sz;
    return loc_call();
}

esp_err_t otaupd_local_write(const uint8_t *data, size_t len,
                             char *err_msg, size_t err_sz) {
    if (!s_loc_active) return ESP_ERR_INVALID_STATE;
    if (!data || len == 0) return ESP_OK;
    size_t off = 0;
    while (off < len) {
        size_t chunk = len - off;
        if (chunk > OTA_LOC_CHUNK) chunk = OTA_LOC_CHUNK;
        memset(&s_loc_req, 0, sizeof(s_loc_req));
        s_loc_req.op = LOC_OP_WRITE;
        s_loc_req.data = data + off;
        s_loc_req.len = chunk;
        s_loc_req.err_msg = err_msg;
        s_loc_req.err_sz = err_sz;
        esp_err_t err = loc_call();
        if (err != ESP_OK) return err;
        off += chunk;
    }
    return ESP_OK;
}

esp_err_t otaupd_local_end(bool commit, char *out_ver, size_t out_ver_sz,
                           char *err_msg, size_t err_sz) {
    if (out_ver && out_ver_sz > 0) out_ver[0] = '\0';
    if (!s_loc_active) return commit ? ESP_ERR_INVALID_STATE : ESP_OK;
    memset(&s_loc_req, 0, sizeof(s_loc_req));
    s_loc_req.op = LOC_OP_END;
    s_loc_req.commit = commit;
    s_loc_req.out_ver = out_ver;
    s_loc_req.out_ver_sz = out_ver_sz;
    s_loc_req.err_msg = err_msg;
    s_loc_req.err_sz = err_sz;
    return loc_call();
}

void otaupd_local_trigger_reboot(void) {
    set_phase(OTA_PHASE_DONE,
              "Đã cập nhật xong — máy sẽ khởi động lại vào bản mới");
}

/* --- Trang PAGE_OTA -------------------------------------------------- */
#define O_MARGIN UI_MARGIN
#define O_BTN_Y 900
#define O_BTN_H 96

static ui_rect_t action_btn_rect(void) {
    ui_rect_t r = {O_MARGIN, O_BTN_Y, FB_W - 2 * O_MARGIN, O_BTN_H};
    return r;
}

static bool phase_has_button(ota_phase_t ph) {
    return ph == OTA_PHASE_IDLE || ph == OTA_PHASE_UPTODATE ||
           ph == OTA_PHASE_AVAILABLE || ph == OTA_PHASE_ERROR;
}

static const char *phase_button_label(ota_phase_t ph) {
    switch (ph) {
        case OTA_PHASE_AVAILABLE: return "Cập nhật ngay";
        case OTA_PHASE_ERROR: return "Thử lại";
        case OTA_PHASE_UPTODATE: return "Kiểm tra lại";
        default: return "Kiểm tra cập nhật";
    }
}

void otaupd_render(fb_t *fb) {
    ota_status_t st;
    otaupd_status(&st);
    ui_draw_header(fb, "Cập nhật firmware", FW_VERSION_STR);

    ui_draw_section(fb, O_MARGIN, 128, UI_CONTENT_W, "PHIÊN BẢN & NGUỒN",
                    NULL);
    ui_rect_t ver_card = {O_MARGIN, 162, UI_CONTENT_W, 134};
    ui_draw_card_box(fb, ver_card, false, false);
    const int cx = ver_card.x + 20;
    const int cw = ver_card.w - 40;
    char line[192];
    snprintf(line, sizeof(line), "Bản đang chạy: %s", FW_VERSION_STR);
    text_draw_top(fb, &vi_bold_17, cx, ver_card.y + 16, line, FB_GRAY_BLACK,
                  FB_GRAY_WHITE, 0);
    text_draw_wrapped(fb, &vi_regular_14, cx, ver_card.y + 60, cw,
                      vi_regular_14.advance_y, 2, st.manifest_url,
                      FB_GRAY_BLACK, FB_GRAY_WHITE);

    ui_draw_section(fb, O_MARGIN, 316, UI_CONTENT_W, "TRẠNG THÁI CẬP NHẬT",
                    NULL);
    ui_rect_t st_card = {O_MARGIN, 350, UI_CONTENT_W, 250};
    ui_draw_card_box(fb, st_card, false, false);
    int y = st_card.y + 20;

    switch (st.phase) {
        case OTA_PHASE_CHECKING:
            text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                              vi_bold_17.advance_y, 2, "Đang kiểm tra…",
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
        case OTA_PHASE_AVAILABLE:
            snprintf(line, sizeof(line), "Có bản mới: %s",
                     st.new_version);
            y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                                  vi_bold_17.advance_y, 2, line,
                                  FB_GRAY_BLACK, FB_GRAY_WHITE);
            y += 10;
            if (st.new_size) {
                snprintf(line, sizeof(line), "Dung lượng: %lu byte",
                         (unsigned long)st.new_size);
                y = text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                                      vi_regular_14.advance_y, 2, line,
                                      FB_GRAY_BLACK, FB_GRAY_WHITE);
                y += 8;
            }
            text_draw_wrapped(
                fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 3,
                "Máy tự kiểm tra SHA-256 trước khi cài; bản cũ giữ nguyên "
                "nếu có lỗi.",
                FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
        case OTA_PHASE_DOWNLOADING:
            snprintf(line, sizeof(line), "Đang tải bản %s… %d%%",
                     st.new_version, st.progress_pct);
            y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                                  vi_bold_17.advance_y, 2, line,
                                  FB_GRAY_BLACK, FB_GRAY_WHITE);
            y += 14;
            ui_draw_progress_bar(fb, cx, y, cw, 24,
                                 st.progress_pct < 0 ? 0 : st.progress_pct);
            y += 44;
            text_draw_wrapped(
                fb, &vi_regular_14, cx, y, cw, vi_regular_14.advance_y, 2,
                "Đừng tắt máy / rút pin trong lúc cập nhật.",
                FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
        case OTA_PHASE_DONE:
            y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                                  vi_bold_17.advance_y, 2,
                                  "Đã cập nhật xong!", FB_GRAY_BLACK,
                                  FB_GRAY_WHITE);
            y += 10;
            text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                              vi_regular_14.advance_y, 2,
                              "Máy sẽ tự khởi động lại vào bản mới…",
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
        case OTA_PHASE_ERROR:
            y = text_draw_wrapped(fb, &vi_bold_17, cx, y, cw,
                                  vi_bold_17.advance_y, 2,
                                  "Có lỗi khi cập nhật", FB_GRAY_BLACK,
                                  FB_GRAY_WHITE);
            y += 10;
            text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                              vi_regular_14.advance_y, 4, st.message,
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
        default: /* IDLE / UPTODATE */
            text_draw_wrapped(fb, &vi_regular_14, cx, y, cw,
                              vi_regular_14.advance_y, 4, st.message,
                              FB_GRAY_BLACK, FB_GRAY_WHITE);
            break;
    }

    if (phase_has_button(st.phase)) {
        ui_draw_pill(fb, action_btn_rect(), phase_button_label(st.phase),
                     st.phase == OTA_PHASE_AVAILABLE, false);
    }
}

ota_action_t otaupd_handle_tap(int x, int y) {
    ota_status_t st;
    otaupd_status(&st);
    if (ui_rect_contains(ui_back_rect(), x, y)) {
        return OTA_ACT_BACK;
    }
    if (phase_has_button(st.phase) &&
        ui_rect_contains(action_btn_rect(), x, y)) {
        return st.phase == OTA_PHASE_AVAILABLE ? OTA_ACT_UPDATE
                                               : OTA_ACT_CHECK;
    }
    return OTA_ACT_NONE;
}
