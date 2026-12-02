/*
 * tts_dl.c — Tai goi giong vtts qua WiFi bang HTTP Range + ZIP Central Directory.
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT):
 *   Copyright (c) trungtypo-png / EchoPoint Contributors (MIT License)
 *   Tham chieu: src/tts/OfflineVoiceDownloader.cpp.
 */
#include "tts_dl.h"

#include <ctype.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_rom_crc.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "library.h"
#include "miniz.h" /* S31: header o esp_rom/include, khong co rom/ */
#include "tts_runner.h"
#include "wifi_manager.h"

static const char *TAG = "tts_dl";

/* URL phat hanh giong cua eFlower / EchoPoint (OfflineVoiceDownloader.cpp:28). */
static const char *const VOICES_ZIP_URLS[] = {
    "https://trungtypo.com/releases/echopoint-voices-2.1.0-echo.1.zip",
    "https://github.com/hva-org/echopoint/releases/download/2.1.0-echo.1/"
    "echopoint-voices-2.1.0-echo.1.zip",
};

#define DL_HTTP_TIMEOUT_MS 30000
#define DL_ZIP_TAIL_BYTES  4096
#define DL_SD_CHUNK_BYTES  4096
#define DL_MAX_TARGETS     2

typedef struct {
    const char *filename;
    const char *label;
    char dest_path[128];
} dl_target_t;

typedef struct {
    uint16_t method;
    uint32_t crc32;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_off;
    bool found;
} zip_meta_t;

typedef struct {
    uint8_t *buf;
    size_t len;
    size_t cap;
    size_t total_from_range;
    bool total_known;
    bool oom;
    bool aborted;
    size_t prog_done;
    size_t prog_total;
    const char *prog_label;
} http_buf_ctx_t;

static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static tts_dl_status_t s_status = {
    .phase = TTS_DL_IDLE,
    .progress_pct = -1,
    .message = "",
};
static atomic_bool s_cancel = false;
static atomic_bool s_busy = false;
static const tts_voice_info_t *s_req_voice;

static void set_status(tts_dl_phase_t ph, int pct, const char *msg) {
    portENTER_CRITICAL(&s_mux);
    s_status.phase = ph;
    s_status.progress_pct = pct;
    if (msg) {
        snprintf(s_status.message, sizeof(s_status.message), "%s", msg);
    }
    portEXIT_CRITICAL(&s_mux);
}

static uint16_t rd16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static const char *base_name(const char *path) {
    const char *s = strrchr(path, '/');
    return s ? (s + 1) : path;
}

static void parse_content_range(const char *val, http_buf_ctx_t *ctx) {
    if (!val) return;
    const char *slash = strchr(val, '/');
    if (!slash) return;
    slash++;
    if (*slash >= '0' && *slash <= '9') {
        unsigned long long tot = strtoull(slash, NULL, 10);
        if (tot > 0) {
            ctx->total_from_range = (size_t)tot;
            ctx->total_known = true;
        }
    }
}

static esp_err_t http_evt_cb(esp_http_client_event_t *evt) {
    http_buf_ctx_t *ctx = (http_buf_ctx_t *)evt->user_data;
    if (!ctx) return ESP_OK;
    if (atomic_load(&s_cancel)) {
        ctx->aborted = true;
        return ESP_FAIL;
    }
    switch (evt->event_id) {
        case HTTP_EVENT_ON_HEADER:
            if (evt->header_key &&
                strcasecmp(evt->header_key, "Content-Range") == 0) {
                parse_content_range(evt->header_value, ctx);
            }
            break;
        case HTTP_EVENT_ON_DATA:
            if (evt->data_len <= 0) break;
            wifi_manager_notify_interaction();
            if (ctx->len + (size_t)evt->data_len > ctx->cap) {
                size_t new_cap = ctx->cap ? ctx->cap * 2 : 4096;
                while (new_cap < ctx->len + (size_t)evt->data_len) {
                    new_cap *= 2;
                }
                uint8_t *nb = (uint8_t *)heap_caps_realloc(
                    ctx->buf, new_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!nb) {
                    ctx->oom = true;
                    return ESP_FAIL;
                }
                ctx->buf = nb;
                ctx->cap = new_cap;
            }
            memcpy(ctx->buf + ctx->len, evt->data, (size_t)evt->data_len);
            ctx->len += (size_t)evt->data_len;
            if (ctx->prog_total > 0 && ctx->prog_label) {
                int pct = (int)((uint64_t)ctx->len * 100ULL /
                                (uint64_t)ctx->prog_total);
                if (pct > 100) pct = 100;
                char msg[128];
                snprintf(msg, sizeof(msg), "Đang tải %s (%d%%)",
                         ctx->prog_label, pct);
                set_status(TTS_DL_RUNNING, pct, msg);
            }
            break;
        default:
            break;
    }
    return ESP_OK;
}

static bool fetch_range(const char *url, size_t first, size_t last,
                        size_t prealloc_cap, const char *prog_label,
                        http_buf_ctx_t *out, int *http_status_out,
                        char *final_url, size_t final_url_cap) {
    memset(out, 0, sizeof(*out));
    out->prog_total = (last >= first) ? (last - first + 1) : 0;
    out->prog_label = prog_label;
    if (prealloc_cap > 0) {
        out->buf = (uint8_t *)heap_caps_malloc(
            prealloc_cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!out->buf) {
            out->oom = true;
            return false;
        }
        out->cap = prealloc_cap;
    }

    esp_http_client_config_t cfg = {
        .url = url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = DL_HTTP_TIMEOUT_MS,
        .buffer_size = 4096,
        .buffer_size_tx = 1024,
        .max_redirection_count = 5,
        .user_agent = "MetalioEInk4Plus-VTTS/1.0",
        .event_handler = http_evt_cb,
        .user_data = out,
    };
    esp_http_client_handle_t cl = esp_http_client_init(&cfg);
    if (!cl) {
        heap_caps_free(out->buf);
        out->buf = NULL;
        return false;
    }
    char rhdr[48];
    snprintf(rhdr, sizeof(rhdr), "bytes=%u-%u", (unsigned)first, (unsigned)last);
    esp_http_client_set_header(cl, "Range", rhdr);

    esp_err_t err = esp_http_client_perform(cl);
    int st = esp_http_client_get_status_code(cl);
    if (http_status_out) {
        *http_status_out = st;
    }
    if (err == ESP_OK && final_url && final_url_cap > 0) {
        if (esp_http_client_get_url(cl, final_url, (int)final_url_cap) !=
            ESP_OK) {
            snprintf(final_url, final_url_cap, "%s", url);
        }
    }
    esp_http_client_cleanup(cl);

    if (err != ESP_OK || out->oom || out->aborted || (st != 206 && st != 200)) {
        heap_caps_free(out->buf);
        out->buf = NULL;
        out->len = 0;
        return false;
    }
    return true;
}

static bool write_sd_atomic(const uint8_t *data, size_t len,
                            const char *dest_path) {
    char tmp_path[144];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp", dest_path);
    remove(tmp_path);

    if (!storage_begin(tmp_path)) {
        ESP_LOGE(TAG, "storage_begin(%s) loi errno=%d", tmp_path,
                 storage_last_errno());
        return false;
    }
    size_t off = 0;
    bool ok = true;
    while (off < len) {
        size_t n = len - off;
        if (n > DL_SD_CHUNK_BYTES) n = DL_SD_CHUNK_BYTES;
        if (!storage_write(data + off, (int)n)) {
            ok = false;
            break;
        }
        off += n;
    }
    if (!storage_end(ok)) {
        remove(tmp_path);
        return false;
    }
    remove(dest_path);
    if (rename(tmp_path, dest_path) != 0) {
        remove(tmp_path);
        return false;
    }
    return true;
}

static bool inflate_and_save(const uint8_t *comp, size_t comp_len,
                             const zip_meta_t *meta, const char *dest_path,
                             const char *label) {
    if (meta->method == 0) {
        if (comp_len != meta->uncomp_size) {
            return false;
        }
        uint32_t crc = esp_rom_crc32_le(0, comp, (uint32_t)comp_len);
        if (crc != meta->crc32) {
            ESP_LOGE(TAG, "%s CRC loi 0x%08lx/0x%08lx", label,
                     (unsigned long)crc, (unsigned long)meta->crc32);
            return false;
        }
        return write_sd_atomic(comp, comp_len, dest_path);
    }

    if (meta->method != 8) {
        ESP_LOGE(TAG, "%s method ZIP khong ho tro: %u", label, meta->method);
        return false;
    }

    uint8_t *out_buf = (uint8_t *)heap_caps_malloc(
        meta->uncomp_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    tinfl_decompressor *dec = (tinfl_decompressor *)heap_caps_malloc(
        sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!out_buf || !dec) {
        heap_caps_free(out_buf);
        heap_caps_free(dec);
        ESP_LOGE(TAG, "%s het PSRAM giai nen (%lu B)", label,
                 (unsigned long)meta->uncomp_size);
        return false;
    }

    tinfl_init(dec);
    size_t in_sz = comp_len;
    size_t out_sz = meta->uncomp_size;
    tinfl_status st = tinfl_decompress(
        dec, comp, &in_sz, out_buf, out_buf, &out_sz,
        TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF);
    heap_caps_free(dec);

    if (st != TINFL_STATUS_DONE || out_sz != meta->uncomp_size) {
        ESP_LOGE(TAG, "%s tinfl loi st=%d out=%u/%lu", label, (int)st,
                 (unsigned)out_sz, (unsigned long)meta->uncomp_size);
        heap_caps_free(out_buf);
        return false;
    }

    uint32_t crc = esp_rom_crc32_le(0, out_buf, (uint32_t)out_sz);
    if (crc != meta->crc32) {
        ESP_LOGE(TAG, "%s CRC loi 0x%08lx/0x%08lx", label,
                 (unsigned long)crc, (unsigned long)meta->crc32);
        heap_caps_free(out_buf);
        return false;
    }

    char msg[128];
    snprintf(msg, sizeof(msg), "Đang lưu %s...", label);
    set_status(TTS_DL_RUNNING, 100, msg);
    bool ok = write_sd_atomic(out_buf, out_sz, dest_path);
    heap_caps_free(out_buf);
    return ok;
}

static void dl_task_fn(void *arg) {
    (void)arg;
    const tts_voice_info_t *voice = s_req_voice;
    wifi_manager_set_idle_hold(true);
    esp_wifi_set_ps(WIFI_PS_NONE);

    if (library_ensure_mounted() != ESP_OK) {
        set_status(TTS_DL_ERROR, -1, "Không mount được thẻ SD");
        goto done;
    }
    mkdir(TTS_SD_DIR, 0755);

    dl_target_t targets[DL_MAX_TARGETS];
    int n_targets = 0;
    if (voice->needs_lex && !tts_lex_is_installed(NULL, 0)) {
        targets[n_targets].filename = TTS_LEX_NAME;
        targets[n_targets].label = "lex_en.bin";
        snprintf(targets[n_targets].dest_path,
                 sizeof(targets[n_targets].dest_path), "%s/%s", TTS_SD_DIR,
                 TTS_LEX_NAME);
        n_targets++;
    }
    if (!tts_voice_is_installed(voice, NULL, 0)) {
        char dummy[128];
        /* Neu file giong chua co (co the chi thieu lex o tren), them file giong. */
        struct stat st;
        char p[128];
        snprintf(p, sizeof(p), "%s/%s", TTS_SD_DIR, voice->filename);
        snprintf(dummy, sizeof(dummy), "%s/%s", TTS_ALT_SD_DIR, voice->filename);
        if (stat(p, &st) != 0 && stat(dummy, &st) != 0) {
            targets[n_targets].filename = voice->filename;
            targets[n_targets].label = voice->label;
            snprintf(targets[n_targets].dest_path,
                     sizeof(targets[n_targets].dest_path), "%s/%s", TTS_SD_DIR,
                     voice->filename);
            n_targets++;
        }
    }
    if (n_targets == 0) {
        set_status(TTS_DL_DONE, 100, "Giọng đã có sẵn trên thẻ SD");
        goto done;
    }

    set_status(TTS_DL_RUNNING, 0, "Đang kết nối máy chủ giọng...");

    char resolved_url[1536] = {0};
    size_t total_size = 0;
    bool probed = false;
    int last_http = 0;
    for (size_t u = 0;
         u < sizeof(VOICES_ZIP_URLS) / sizeof(VOICES_ZIP_URLS[0]); u++) {
        if (atomic_load(&s_cancel)) {
            set_status(TTS_DL_CANCELLED, -1, "Đã huỷ tải");
            goto done;
        }
        http_buf_ctx_t r;
        if (fetch_range(VOICES_ZIP_URLS[u], 0, 0, 64, NULL, &r, &last_http,
                        resolved_url, sizeof(resolved_url))) {
            if (r.total_known && r.total_from_range > 64) {
                total_size = r.total_from_range;
                probed = true;
            }
            heap_caps_free(r.buf);
            if (probed) break;
        }
        ESP_LOGW(TAG, "probe mirror %u loi HTTP %d", (unsigned)u, last_http);
    }
    if (!probed) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Không kết nối được kho giọng (HTTP %d)",
                 last_http);
        set_status(TTS_DL_ERROR, -1, msg);
        goto done;
    }
    ESP_LOGI(TAG, "archive size=%u B url=%s", (unsigned)total_size,
             resolved_url);

    size_t tail_read =
        total_size < DL_ZIP_TAIL_BYTES ? total_size : DL_ZIP_TAIL_BYTES;
    size_t tail_start = total_size - tail_read;
    http_buf_ctx_t tail;
    if (!fetch_range(resolved_url, tail_start, total_size - 1, tail_read,
                     NULL, &tail, &last_http, NULL, 0)) {
        set_status(atomic_load(&s_cancel) ? TTS_DL_CANCELLED : TTS_DL_ERROR,
                   -1, atomic_load(&s_cancel) ? "Đã huỷ tải"
                                              : "Lỗi đọc mục lục ZIP");
        goto done;
    }
    size_t eocd_pos = SIZE_MAX;
    if (tail.len >= 22) {
        for (size_t i = tail.len - 22 + 1; i > 0; i--) {
            size_t idx = i - 1;
            if (tail.buf[idx] == 0x50 && tail.buf[idx + 1] == 0x4B &&
                tail.buf[idx + 2] == 0x05 && tail.buf[idx + 3] == 0x06) {
                eocd_pos = idx;
                break;
            }
        }
    }
    if (eocd_pos == SIZE_MAX) {
        heap_caps_free(tail.buf);
        set_status(TTS_DL_ERROR, -1, "ZIP không hợp lệ (thiếu EOCD)");
        goto done;
    }
    uint32_t cd_size = rd32(tail.buf + eocd_pos + 12);
    uint32_t cd_off = rd32(tail.buf + eocd_pos + 16);
    if (cd_size == 0 || (size_t)cd_off + cd_size > total_size) {
        heap_caps_free(tail.buf);
        set_status(TTS_DL_ERROR, -1, "ZIP CD vượt kích thước");
        goto done;
    }

    const uint8_t *cd_ptr = NULL;
    http_buf_ctx_t cd_fetch = {0};
    if (cd_off >= tail_start && (cd_off - tail_start) + cd_size <= tail.len) {
        cd_ptr = tail.buf + (cd_off - tail_start);
    } else {
        if (!fetch_range(resolved_url, cd_off, cd_off + cd_size - 1, cd_size,
                         NULL, &cd_fetch, &last_http, NULL, 0) ||
            cd_fetch.len < cd_size) {
            heap_caps_free(tail.buf);
            heap_caps_free(cd_fetch.buf);
            set_status(TTS_DL_ERROR, -1, "Lỗi tải ZIP Central Directory");
            goto done;
        }
        cd_ptr = cd_fetch.buf;
    }

    zip_meta_t metas[DL_MAX_TARGETS];
    memset(metas, 0, sizeof(metas));
    size_t pos = 0;
    while (pos + 46 <= cd_size) {
        if (cd_ptr[pos] != 0x50 || cd_ptr[pos + 1] != 0x4B ||
            cd_ptr[pos + 2] != 0x01 || cd_ptr[pos + 3] != 0x02) {
            break;
        }
        uint16_t method = rd16(cd_ptr + pos + 10);
        uint32_t crc32 = rd32(cd_ptr + pos + 16);
        uint32_t comp_sz = rd32(cd_ptr + pos + 20);
        uint32_t uncomp_sz = rd32(cd_ptr + pos + 24);
        uint16_t name_len = rd16(cd_ptr + pos + 28);
        uint16_t extra_len = rd16(cd_ptr + pos + 30);
        uint16_t cmt_len = rd16(cd_ptr + pos + 32);
        uint32_t lh_off = rd32(cd_ptr + pos + 42);
        if (pos + 46 + name_len > cd_size) break;

        char entry_name[128];
        size_t copy_n = name_len < sizeof(entry_name) - 1
                            ? name_len
                            : sizeof(entry_name) - 1;
        memcpy(entry_name, cd_ptr + pos + 46, copy_n);
        entry_name[copy_n] = '\0';
        const char *eb = base_name(entry_name);
        for (int t = 0; t < n_targets; t++) {
            if (!metas[t].found && strcmp(eb, targets[t].filename) == 0) {
                metas[t].method = method;
                metas[t].crc32 = crc32;
                metas[t].comp_size = comp_sz;
                metas[t].uncomp_size = uncomp_sz;
                metas[t].local_off = lh_off;
                metas[t].found = true;
            }
        }
        pos += 46 + name_len + extra_len + cmt_len;
    }
    heap_caps_free(tail.buf);
    heap_caps_free(cd_fetch.buf);

    for (int t = 0; t < n_targets; t++) {
        if (!metas[t].found) {
            set_status(TTS_DL_ERROR, -1, "Không thấy file trong kho ZIP");
            goto done;
        }
    }

    for (int t = 0; t < n_targets; t++) {
        if (atomic_load(&s_cancel)) {
            set_status(TTS_DL_CANCELLED, -1, "Đã huỷ tải");
            goto done;
        }
        http_buf_ctx_t lh;
        if (!fetch_range(resolved_url, metas[t].local_off,
                         metas[t].local_off + 29, 32, NULL, &lh, &last_http,
                         NULL, 0) ||
            lh.len < 30 || rd32(lh.buf) != 0x04034B50u) {
            heap_caps_free(lh.buf);
            set_status(TTS_DL_ERROR, -1, "Lỗi đọc header ZIP");
            goto done;
        }
        uint16_t fn_len = rd16(lh.buf + 26);
        uint16_t ex_len = rd16(lh.buf + 28);
        heap_caps_free(lh.buf);

        size_t data_start = (size_t)metas[t].local_off + 30 + fn_len + ex_len;
        size_t data_end = data_start + metas[t].comp_size - 1;
        http_buf_ctx_t payload;
        if (!fetch_range(resolved_url, data_start, data_end,
                         metas[t].comp_size, targets[t].label, &payload,
                         &last_http, NULL, 0) ||
            payload.len != metas[t].comp_size) {
            heap_caps_free(payload.buf);
            set_status(atomic_load(&s_cancel) ? TTS_DL_CANCELLED : TTS_DL_ERROR,
                       -1, atomic_load(&s_cancel) ? "Đã huỷ tải"
                                                  : "Lỗi tải dữ liệu giọng");
            goto done;
        }
        bool ok = inflate_and_save(payload.buf, payload.len, &metas[t],
                                   targets[t].dest_path, targets[t].label);
        heap_caps_free(payload.buf);
        if (!ok) {
            set_status(TTS_DL_ERROR, -1, "Lỗi giải nén hoặc ghi thẻ SD");
            goto done;
        }
    }

    set_status(TTS_DL_DONE, 100, "Tải giọng hoàn tất!");
    ESP_LOGI(TAG, "tai giong %s thanh cong", voice->id);

done:
    wifi_manager_set_idle_hold(false);
    atomic_store(&s_busy, false);
    vTaskDelete(NULL);
}

esp_err_t tts_dl_start(const tts_voice_info_t *voice) {
    if (!voice) {
        return ESP_ERR_INVALID_ARG;
    }
    if (atomic_load(&s_busy)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (wifi_manager_get_state() != WIFI_MGR_STATE_CONNECTED) {
        set_status(TTS_DL_ERROR, -1, "Chưa kết nối WiFi");
        return ESP_ERR_INVALID_STATE;
    }
    s_req_voice = voice;
    atomic_store(&s_cancel, false);
    atomic_store(&s_busy, true);
    set_status(TTS_DL_RUNNING, 0, "Đang chuẩn bị tải...");

    if (xTaskCreate(dl_task_fn, "tts_dl", 8192, NULL, 5, NULL) != pdPASS) {
        atomic_store(&s_busy, false);
        set_status(TTS_DL_ERROR, -1, "Lỗi tạo task tải");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void tts_dl_cancel(void) {
    atomic_store(&s_cancel, true);
}

bool tts_dl_busy(void) {
    return atomic_load(&s_busy);
}

void tts_dl_get_status(tts_dl_status_t *out) {
    if (!out) return;
    portENTER_CRITICAL(&s_mux);
    *out = s_status;
    portEXIT_CRITICAL(&s_mux);
}
