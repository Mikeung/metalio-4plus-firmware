/*
 * tts_runner.c — Bo tong hop giong doc offline vtts cho Metalio E-Ink 4 Plus.
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT):
 *   Copyright (c) trungtypo-png / EchoPoint Contributors (MIT License)
 *   Tham chieu: src/tts/OfflineVttsRunner.cpp, src/tts/TtsEngine.cpp.
 *
 * Dac diem tren ESP32-S31:
 *   - Toan bo model, lexicon, runtime block (40 KB), stream arena (1.3-1.7 MB)
 *     va ring buffer 6 s (192 KB) cap phat trong PSRAM, can le 16 byte.
 *   - Nap file tu SD qua staging buffer 4 KB DMA noi de tranh loi SDMMC.
 *   - Task tong hop (stack 20 KB PSRAM) ghim Core 0; worker PIE SIMD cua
 *     vtts_par_freertos ghim Core 1 (chi Core 1 cua S31 co PIE).
 *   - Tam dung vtts_par trong luc EPDiy day DMA/LCD (display_epd_set_busy_cb).
 */
#include "tts_runner.h"

#include <math.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "audio_out.h"
#include "display_epd.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "vtts.h"
#include "vtts_lex.h"
#include "vtts_par.h"
#include "vtts_runtime.h"
#include "vtts_text.h"

static const char *TAG = "tts_run";

#define VTTS_LOAD_IO_BYTES      4096
#define VTTS_RING_SAMPLES       96000u  /* 6 giay @ 16 kHz mono = 192 KB PSRAM */
#define VTTS_FAST_SCRATCH_BYTES (40 * 1024)
#define VTTS_MIN_INTERNAL_FREE  (48 * 1024)
#define VTTS_SYNTH_STACK_BYTES  (20 * 1024)
#define VTTS_CHUNK_FRAMES       128
#define VTTS_FIRST_CHUNK_FRAMES 12
#define VTTS_MARKER_CAP         128

#define SENT_MIN_CHUNK          70
#define SENT_MAX_CHUNK          240

typedef struct {
    vtts_model model;
    vtts_lex lex;
    vtts_text_opts options;
    vtts_text_ws workspace;
} tts_engine_state_t;

typedef struct {
    uint64_t sample_offset;
    int page;
    uint32_t sent_start;
    uint32_t sent_end;
} page_marker_t;

/* Con tro nguon van ban (reader giu song trong PSRAM hoac chuoi mau). */
static const char *s_text;
static size_t s_text_len;
static const uint32_t *s_page_offs;
static int s_total_pages;
static int s_start_page;
static bool s_is_sample;
static char *s_sample_copy;

/* Bo nho vtts (PSRAM 16-byte aligned, tru fast_scratch trong RAM noi). */
static tts_engine_state_t *s_eng;
static uint8_t *s_model_buf;
static size_t s_model_bytes;
static uint8_t *s_lex_buf;
static size_t s_lex_bytes;
static uint8_t *s_runtime_buf;
static size_t s_runtime_bytes;
static uint8_t *s_arena_buf;
static size_t s_arena_bytes;
static uint8_t *s_fast_scratch;
static int16_t *s_ring_buf;
static bool s_par_init;

/* Ring buffer + danh dau trang. */
static SemaphoreHandle_t s_ring_mux;
static size_t s_ring_head;
static size_t s_ring_tail;
static size_t s_ring_count;
static uint64_t s_produced_samples;
static uint64_t s_consumed_samples;
static page_marker_t s_markers[VTTS_MARKER_CAP];
static size_t s_mk_head;
static size_t s_mk_tail;
static size_t s_mk_count;

/* Bo lay mau lai model_sr (22050 Hz) -> 16000 Hz. */
static double s_res_pos;
static double s_res_step;
static float s_prev_sample;
static bool s_have_prev;
static float s_gain_linear;
static float s_length_scale;
static bool s_first_chunk_pending;
static int s_chunk_in_utt;

/* Trang thai dong bo giua synth task, audio task va vong chinh. */
static TaskHandle_t s_synth_task;
static atomic_bool s_active = false;
static atomic_bool s_synth_alive = false;
static atomic_bool s_synth_done = false;
static atomic_bool s_synth_failed = false;
static atomic_bool s_stop_req = false;
static atomic_bool s_finished = false;
static int s_playing_page = -1;
static uint32_t s_playing_start;
static uint32_t s_playing_end;
static uint32_t s_playing_seq;
static int s_last_reported_page = -1;
static uint32_t s_last_reported_seq;

/* Thong ke hieu nang / RTF cho do tren may that. */
static int64_t s_stat_synth_us;
static uint64_t s_stat_audio_samples;

static void on_display_busy(bool busy) {
    vtts_par_set_paused(busy ? 1 : 0);
}

static uint8_t *alloc_psram16(size_t bytes) {
    return (uint8_t *)heap_caps_aligned_alloc(
        16, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

static uint8_t *alloc_internal16(size_t bytes) {
    return (uint8_t *)heap_caps_aligned_alloc(
        16, bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

static bool file_exists(const char *path) {
    struct stat st;
    return path && stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

static bool resolve_sd_file(const char *filename, char *out, size_t cap) {
    char p1[128];
    snprintf(p1, sizeof(p1), "%s/%s", TTS_SD_DIR, filename);
    if (file_exists(p1)) {
        if (out && cap > 0) {
            snprintf(out, cap, "%s", p1);
        }
        return true;
    }
    snprintf(p1, sizeof(p1), "%s/%s", TTS_ALT_SD_DIR, filename);
    if (file_exists(p1)) {
        if (out && cap > 0) {
            snprintf(out, cap, "%s", p1);
        }
        return true;
    }
    return false;
}

bool tts_lex_is_installed(char *path_out, size_t path_cap) {
    return resolve_sd_file(TTS_LEX_NAME, path_out, path_cap);
}

bool tts_voice_is_installed(const tts_voice_info_t *voice,
                            char *path_out, size_t path_cap) {
    if (!voice) {
        return false;
    }
    if (!resolve_sd_file(voice->filename, path_out, path_cap)) {
        return false;
    }
    if (voice->needs_lex && !tts_lex_is_installed(NULL, 0)) {
        return false;
    }
    return true;
}

/* Nap file tu SD vao PSRAM (can 16 byte), doc qua buffer DMA noi 4 KB. */
static bool load_sd_to_psram16(const char *path, uint8_t **out_buf,
                                size_t *out_bytes) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        ESP_LOGW(TAG, "khong mo duoc %s", path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) {
        fclose(f);
        return false;
    }
    uint8_t *buf = alloc_psram16((size_t)sz);
    if (!buf) {
        ESP_LOGE(TAG, "het PSRAM cho %s (%ld B)", path, sz);
        fclose(f);
        return false;
    }
    uint8_t *io = (uint8_t *)heap_caps_malloc(
        VTTS_LOAD_IO_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!io) {
        io = alloc_internal16(VTTS_LOAD_IO_BYTES);
    }
    if (!io) {
        heap_caps_free(buf);
        fclose(f);
        return false;
    }
    size_t done = 0;
    bool ok = true;
    while (done < (size_t)sz) {
        size_t want = (size_t)sz - done;
        if (want > VTTS_LOAD_IO_BYTES) {
            want = VTTS_LOAD_IO_BYTES;
        }
        size_t rd = fread(io, 1, want, f);
        if (rd == 0) {
            ok = false;
            break;
        }
        memcpy(buf + done, io, rd);
        done += rd;
    }
    heap_caps_free(io);
    fclose(f);
    if (!ok) {
        heap_caps_free(buf);
        return false;
    }
    *out_buf = buf;
    *out_bytes = (size_t)sz;
    return true;
}

static void release_resources(void) {
    display_epd_set_busy_cb(NULL);
    vtts_set_fast_scratch(NULL, 0);
    if (s_par_init) {
        vtts_par_deinit();
        s_par_init = false;
    }
    vtts_runtime_bind(NULL, 0);
    if (s_fast_scratch) {
        heap_caps_free(s_fast_scratch);
        s_fast_scratch = NULL;
    }
    if (s_arena_buf) {
        heap_caps_free(s_arena_buf);
        s_arena_buf = NULL;
    }
    s_arena_bytes = 0;
    if (s_runtime_buf) {
        heap_caps_free(s_runtime_buf);
        s_runtime_buf = NULL;
    }
    s_runtime_bytes = 0;
    if (s_lex_buf) {
        heap_caps_free(s_lex_buf);
        s_lex_buf = NULL;
    }
    s_lex_bytes = 0;
    if (s_model_buf) {
        heap_caps_free(s_model_buf);
        s_model_buf = NULL;
    }
    s_model_bytes = 0;
    if (s_ring_buf) {
        heap_caps_free(s_ring_buf);
        s_ring_buf = NULL;
    }
    if (s_eng) {
        heap_caps_free(s_eng);
        s_eng = NULL;
    }
    if (s_sample_copy) {
        heap_caps_free(s_sample_copy);
        s_sample_copy = NULL;
    }
    s_text = NULL;
    s_text_len = 0;
    s_page_offs = NULL;
    s_total_pages = 0;
}

static bool load_model_and_init(const tts_voice_info_t *voice,
                                uint16_t speed_x100, char *err_out,
                                size_t err_cap) {
    release_resources();
    if (s_ring_mux == NULL) {
        s_ring_mux = xSemaphoreCreateMutex();
        if (!s_ring_mux) {
            if (err_out) snprintf(err_out, err_cap, "Lỗi tạo mutex");
            return false;
        }
    }

    char model_path[128] = {0};
    if (!resolve_sd_file(voice->filename, model_path, sizeof(model_path))) {
        if (err_out) {
            snprintf(err_out, err_cap, "Chưa có file giọng %s",
                     voice->filename);
        }
        return false;
    }
    char lex_path[128] = {0};
    if (voice->needs_lex && !tts_lex_is_installed(lex_path, sizeof(lex_path))) {
        if (err_out) {
            snprintf(err_out, err_cap, "Thiếu từ điển tiếng Anh %s",
                     TTS_LEX_NAME);
        }
        return false;
    }

    s_eng = (tts_engine_state_t *)alloc_psram16(sizeof(tts_engine_state_t));
    s_ring_buf = (int16_t *)alloc_psram16(VTTS_RING_SAMPLES * sizeof(int16_t));
    if (!s_eng || !s_ring_buf) {
        if (err_out) snprintf(err_out, err_cap, "Thiếu PSRAM cho TTS");
        release_resources();
        return false;
    }
    memset(s_eng, 0, sizeof(*s_eng));

    if (!load_sd_to_psram16(model_path, &s_model_buf, &s_model_bytes)) {
        if (err_out) snprintf(err_out, err_cap, "Lỗi đọc file giọng từ SD");
        release_resources();
        return false;
    }

    if (voice->needs_lex) {
        if (!load_sd_to_psram16(lex_path, &s_lex_buf, &s_lex_bytes) ||
            vtts_lex_init(&s_eng->lex, s_lex_buf, s_lex_bytes) != 0) {
            if (err_out) snprintf(err_out, err_cap, "Lỗi nạp từ điển lex_en.bin");
            release_resources();
            return false;
        }
    }

    s_runtime_bytes = vtts_runtime_bytes();
    if (s_runtime_bytes == 0 ||
        (s_runtime_buf = alloc_psram16(s_runtime_bytes)) == NULL ||
        vtts_runtime_bind(s_runtime_buf, s_runtime_bytes) != 0) {
        if (err_out) snprintf(err_out, err_cap, "Lỗi cấp phát runtime vtts");
        release_resources();
        return false;
    }

    if (vtts_init(&s_eng->model, s_model_buf, s_model_bytes) != 0 ||
        s_eng->model.sample_rate <= 0) {
        if (err_out) snprintf(err_out, err_cap, "File giọng không hợp lệ");
        release_resources();
        return false;
    }

    vtts_lang lang = VTTS_LANG_VI;
    if (vtts_text_lang_for(vtts_token_set(&s_eng->model), voice->mode, &lang) !=
        0) {
        if (err_out) snprintf(err_out, err_cap, "Ngôn ngữ model không hỗ trợ");
        release_resources();
        return false;
    }
    s_eng->options.lang = lang;
    s_eng->options.lex = voice->needs_lex ? &s_eng->lex : NULL;

    s_arena_bytes = vtts_stream_arena_bytes(&s_eng->model, VTTS_TEXT_MAX_IDS,
                                            VTTS_CHUNK_FRAMES);
    if (s_arena_bytes == 0 ||
        (s_arena_buf = alloc_psram16(s_arena_bytes)) == NULL) {
        if (err_out) snprintf(err_out, err_cap, "Thiếu PSRAM cho arena vtts");
        release_resources();
        return false;
    }

    size_t largest_int = heap_caps_get_largest_free_block(
        MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (largest_int >= VTTS_FAST_SCRATCH_BYTES + VTTS_MIN_INTERNAL_FREE) {
        s_fast_scratch = alloc_internal16(VTTS_FAST_SCRATCH_BYTES);
        if (s_fast_scratch) {
            vtts_set_fast_scratch(s_fast_scratch, VTTS_FAST_SCRATCH_BYTES);
        }
    }

    s_par_init = (vtts_par_init() == 0);
    vtts_par_enable(s_par_init ? 1 : 0);
    display_epd_set_busy_cb(on_display_busy);

    if (speed_x100 < TTS_SPEED_MIN_X100) speed_x100 = TTS_SPEED_MIN_X100;
    if (speed_x100 > TTS_SPEED_MAX_X100) speed_x100 = TTS_SPEED_MAX_X100;
    s_gain_linear = powf(10.0f, voice->gain_db / 20.0f);
    s_length_scale = voice->calibration / ((float)speed_x100 / 100.0f);
    s_res_step = (double)s_eng->model.sample_rate / (double)AUDIO_SAMPLE_RATE;
    s_res_pos = 0.0;
    s_prev_sample = 0.0f;
    s_have_prev = false;

    s_ring_head = 0;
    s_ring_tail = 0;
    s_ring_count = 0;
    s_produced_samples = 0;
    s_consumed_samples = 0;
    s_mk_head = 0;
    s_mk_tail = 0;
    s_mk_count = 0;
    s_stat_synth_us = 0;
    s_stat_audio_samples = 0;

    ESP_LOGI(TAG, "Nap %s (%u B, sr=%d), arena=%u B, runtime=%u B, "
                  "kernels=%s par=%s(%d) fast=%d speed=%.2fx (ls=%.3f) "
                  "[int_free=%u int_max=%u psram_free=%u]",
             voice->id, (unsigned)s_model_bytes, s_eng->model.sample_rate,
             (unsigned)s_arena_bytes, (unsigned)s_runtime_bytes,
             vtts_port_name(), vtts_par_name(), s_par_init ? 1 : 0,
             s_fast_scratch ? 1 : 0, (double)speed_x100 / 100.0,
             (double)s_length_scale,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)largest_int,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    return true;
}

static bool push_ring_samples(const int16_t *samples, size_t count) {
    size_t offset = 0;
    while (offset < count && !atomic_load(&s_stop_req)) {
        size_t pushed = 0;
        xSemaphoreTake(s_ring_mux, portMAX_DELAY);
        size_t free_space = VTTS_RING_SAMPLES - s_ring_count;
        pushed = count - offset;
        if (pushed > free_space) {
            pushed = free_space;
        }
        for (size_t i = 0; i < pushed; i++) {
            s_ring_buf[s_ring_head] = samples[offset + i];
            s_ring_head = (s_ring_head + 1) % VTTS_RING_SAMPLES;
        }
        s_ring_count += pushed;
        s_produced_samples += pushed;
        xSemaphoreGive(s_ring_mux);
        offset += pushed;
        if (offset < count) {
            vTaskDelay(pdMS_TO_TICKS(15));
        }
    }
    return !atomic_load(&s_stop_req);
}

static bool push_silence_16k(size_t samples) {
    int16_t zeros[256];
    memset(zeros, 0, sizeof(zeros));
    while (samples > 0 && !atomic_load(&s_stop_req)) {
        size_t n = samples > 256 ? 256 : samples;
        if (!push_ring_samples(zeros, n)) {
            return false;
        }
        samples -= n;
    }
    return !atomic_load(&s_stop_req);
}

static bool push_resampled_pcm(const float *pcm, long n) {
    if (n <= 0 || !pcm) {
        return true;
    }
    int16_t out_buf[256];
    size_t out_count = 0;

    while (s_res_pos < (double)n) {
        long idx = (long)floor(s_res_pos);
        double frac = s_res_pos - (double)idx;
        float s0, s1;
        if (idx < 0) {
            s0 = s_have_prev ? s_prev_sample : pcm[0];
            s1 = pcm[0];
        } else {
            s0 = pcm[idx];
            s1 = (idx + 1 < n) ? pcm[idx + 1] : pcm[idx];
        }
        float interp = s0 + (float)frac * (s1 - s0);
        float scaled = interp * s_gain_linear * 32767.0f;
        long v = lroundf(scaled);
        if (v > 32767) v = 32767;
        if (v < -32768) v = -32768;
        out_buf[out_count++] = (int16_t)v;
        if (out_count == 256) {
            if (!push_ring_samples(out_buf, out_count)) {
                return false;
            }
            out_count = 0;
        }
        s_res_pos += s_res_step;
    }
    s_res_pos -= (double)n;
    s_prev_sample = pcm[n - 1];
    s_have_prev = true;
    if (out_count > 0 && !push_ring_samples(out_buf, out_count)) {
        return false;
    }
    return true;
}

static int on_pcm_cb(const float *pcm, long n, void *user) {
    (void)user;
    if (atomic_load(&s_stop_req)) {
        return 1;
    }
    if (!push_resampled_pcm(pcm, n)) {
        return 1;
    }
    vTaskDelay(1);
    return atomic_load(&s_stop_req) ? 1 : 0;
}

static int on_ids_cb(const int32_t *ids, int n, void *user) {
    (void)user;
    if (atomic_load(&s_stop_req)) {
        return 1;
    }
    if (s_chunk_in_utt++ > 0) {
        if (!push_silence_16k(AUDIO_SAMPLE_RATE * VTTS_CHUNK_GAP_MS / 1000)) {
            return 1;
        }
    }
    int first = s_first_chunk_pending ? VTTS_FIRST_CHUNK_FRAMES
                                      : VTTS_CHUNK_FRAMES;
    s_first_chunk_pending = false;
    int64_t t0 = esp_timer_get_time();
    long res = vtts_synthesize_stream_ex(&s_eng->model, ids, n, s_length_scale,
                                         first, VTTS_CHUNK_FRAMES, on_pcm_cb,
                                         NULL, s_arena_buf, s_arena_bytes);
    s_stat_synth_us += (esp_timer_get_time() - t0);
    if (res > 0) {
        s_stat_audio_samples += (uint64_t)res;
    }
    if (res < 0 && !atomic_load(&s_stop_req)) {
        ESP_LOGE(TAG, "vtts_synthesize_stream_ex loi %ld", res);
        return 1;
    }
    return atomic_load(&s_stop_req) ? 1 : 0;
}

static bool is_sent_end(char c) {
    return c == '.' || c == '!' || c == '?' || c == ';' || c == '\n';
}

static bool is_utf8_ellipsis(const char *s, size_t len, size_t i) {
    return i + 2 < len && (uint8_t)s[i] == 0xE2 &&
           (uint8_t)s[i + 1] == 0x80 && (uint8_t)s[i + 2] == 0xA6;
}

static int page_for_byte(size_t b, int hint_page) {
    if (!s_page_offs || s_total_pages <= 0) {
        return s_start_page;
    }
    int p = hint_page;
    if (p < 0) p = 0;
    if (p >= s_total_pages) p = s_total_pages - 1;
    while (p + 1 < s_total_pages && (size_t)s_page_offs[p + 1] <= b) {
        p++;
    }
    return p;
}

static void push_marker(uint64_t sample_off, int page,
                        uint32_t sent_start, uint32_t sent_end) {
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    if (s_mk_count < VTTS_MARKER_CAP) {
        s_markers[s_mk_head].sample_offset = sample_off;
        s_markers[s_mk_head].page = page;
        s_markers[s_mk_head].sent_start = sent_start;
        s_markers[s_mk_head].sent_end = sent_end;
        s_mk_head = (s_mk_head + 1) % VTTS_MARKER_CAP;
        s_mk_count++;
    }
    xSemaphoreGive(s_ring_mux);
}

static void synth_task_fn(void *arg) {
    (void)arg;
    size_t pos = 0;
    if (!s_is_sample && s_page_offs && s_start_page > 0 &&
        s_start_page < s_total_pages) {
        pos = (size_t)s_page_offs[s_start_page];
    }
    int page_hint = s_start_page;
    char sent[SENT_MAX_CHUNK + 4];
    int sentences_done = 0;

    while (pos < s_text_len && !atomic_load(&s_stop_req)) {
        while (pos < s_text_len &&
               (s_text[pos] == ' ' || s_text[pos] == '\t' ||
                s_text[pos] == '\r' || s_text[pos] == '\n')) {
            pos++;
        }
        if (pos >= s_text_len) {
            break;
        }

        size_t limit = pos + SENT_MAX_CHUNK;
        if (limit > s_text_len) {
            limit = s_text_len;
        }
        size_t split = limit;
        size_t last_space = 0;
        for (size_t i = pos; i < limit; i++) {
            char c = s_text[i];
            if (c == ' ' || c == '\t') {
                last_space = i;
            }
            if (is_sent_end(c) && (i - pos >= SENT_MIN_CHUNK || c == '\n')) {
                split = i + 1;
                break;
            }
            if (is_utf8_ellipsis(s_text, s_text_len, i) &&
                i - pos >= SENT_MIN_CHUNK) {
                split = i + 3;
                break;
            }
        }
        if (split == limit && limit < s_text_len) {
            if (last_space > pos) {
                split = last_space;
            } else {
                while (split > pos &&
                       (((uint8_t)s_text[split] & 0xC0) == 0x80)) {
                    split--;
                }
            }
        }
        if (split <= pos) {
            split = (pos + 1 <= s_text_len) ? (pos + 1) : s_text_len;
        }

        size_t end_trim = split;
        while (end_trim > pos &&
               (s_text[end_trim - 1] == ' ' || s_text[end_trim - 1] == '\t' ||
                s_text[end_trim - 1] == '\r' || s_text[end_trim - 1] == '\n')) {
            end_trim--;
        }

        if (end_trim > pos) {
            size_t slen = end_trim - pos;
            if (slen > SENT_MAX_CHUNK) {
                slen = SENT_MAX_CHUNK;
            }
            memcpy(sent, s_text + pos, slen);
            sent[slen] = '\0';

            uint32_t sent_start = (uint32_t)pos;
            uint32_t sent_end = (uint32_t)(pos + slen);
            uint64_t s0 = s_produced_samples;
            if (!s_is_sample) {
                page_hint = page_for_byte(pos, page_hint);
                push_marker(s0, page_hint, sent_start, sent_end);
            }

            s_chunk_in_utt = 0;
            s_first_chunk_pending = true;
            int rc = vtts_text_to_ids_ex(sent, &s_eng->workspace,
                                         &s_eng->options, on_ids_cb, NULL);
            if (rc < 0 && !atomic_load(&s_stop_req)) {
                ESP_LOGE(TAG, "vtts_text_to_ids_ex loi %d", rc);
                atomic_store(&s_synth_failed, true);
                break;
            }
            /* Cau vat sang trang sau: uoc luong moc sample khi giong buoc
             * qua ranh trang de lat trang + to tiep phan con lai cua cau. */
            if (!s_is_sample && !atomic_load(&s_stop_req) &&
                s_page_offs && s_total_pages > 0) {
                uint64_t s1 = s_produced_samples;
                if (s1 > s0 && slen > 0) {
                    int p = page_hint;
                    while (p + 1 < s_total_pages &&
                           (size_t)s_page_offs[p + 1] < (size_t)sent_end) {
                        p++;
                        size_t b = (size_t)s_page_offs[p];
                        if (b > (size_t)sent_start) {
                            uint64_t mid =
                                s0 + ((s1 - s0) * (uint64_t)(b - sent_start)) /
                                         (uint64_t)slen;
                            push_marker(mid, p, sent_start, sent_end);
                        }
                    }
                    page_hint = p;
                }
            }
            sentences_done++;
            if (sentences_done == 1 && s_stat_audio_samples > 0 &&
                s_eng->model.sample_rate > 0) {
                double audio_s = (double)s_stat_audio_samples /
                                 (double)s_eng->model.sample_rate;
                double synth_s = (double)s_stat_synth_us / 1000000.0;
                ESP_LOGI(TAG, "bench cau 1: audio=%.2fs synth=%.2fs RTF=%.3f",
                         audio_s, synth_s,
                         audio_s > 0.0 ? synth_s / audio_s : 0.0);
            }
            if (!atomic_load(&s_stop_req) && split < s_text_len) {
                push_silence_16k(AUDIO_SAMPLE_RATE * 180 / 1000);
            }
        }
        pos = split;
    }

    if (s_stat_audio_samples > 0 && s_eng->model.sample_rate > 0) {
        double audio_s = (double)s_stat_audio_samples /
                         (double)s_eng->model.sample_rate;
        double synth_s = (double)s_stat_synth_us / 1000000.0;
        ESP_LOGI(TAG, "tong ket %d cau: audio=%.2fs synth=%.2fs RTF=%.3f",
                 sentences_done, audio_s, synth_s,
                 audio_s > 0.0 ? synth_s / audio_s : 0.0);
    }

    atomic_store(&s_synth_done, true);
    atomic_store(&s_synth_alive, false);
    vTaskDelete(NULL);
}

static int pull_audio_cb(int16_t *dst, size_t max_samples, void *ctx) {
    (void)ctx;
    if (atomic_load(&s_stop_req) || max_samples == 0) {
        return 0;
    }
    for (int wait = 0; wait < 40; wait++) {
        if (atomic_load(&s_stop_req)) {
            return 0;
        }
        xSemaphoreTake(s_ring_mux, portMAX_DELAY);
        size_t popped = max_samples < s_ring_count ? max_samples : s_ring_count;
        for (size_t i = 0; i < popped; i++) {
            dst[i] = s_ring_buf[s_ring_tail];
            s_ring_tail = (s_ring_tail + 1) % VTTS_RING_SAMPLES;
        }
        s_ring_count -= popped;
        s_consumed_samples += popped;
        uint64_t new_consumed = s_consumed_samples;
        if (popped > 0) {
            bool matched = false;
            int matched_page = -1;
            uint32_t matched_start = 0;
            uint32_t matched_end = 0;
            while (s_mk_count > 0 &&
                   s_markers[s_mk_tail].sample_offset <= new_consumed) {
                matched = true;
                matched_page = s_markers[s_mk_tail].page;
                matched_start = s_markers[s_mk_tail].sent_start;
                matched_end = s_markers[s_mk_tail].sent_end;
                s_mk_tail = (s_mk_tail + 1) % VTTS_MARKER_CAP;
                s_mk_count--;
            }
            if (matched) {
                s_playing_page = matched_page;
                s_playing_start = matched_start;
                s_playing_end = matched_end;
                s_playing_seq++;
            }
        }
        bool done = atomic_load(&s_synth_done) && s_ring_count == 0;
        xSemaphoreGive(s_ring_mux);

        if (popped > 0) {
            return (int)popped;
        }
        if (done) {
            atomic_store(&s_active, false);
            if (!atomic_load(&s_synth_failed)) {
                atomic_store(&s_finished, true);
            }
            return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
    /* Underrun guard: phat im lang ngan trong luc synth_task duoi kip. */
    size_t pad = max_samples < 128 ? max_samples : 128;
    memset(dst, 0, pad * sizeof(int16_t));
    return (int)pad;
}

static esp_err_t start_internal(const char *text, size_t len,
                                const uint32_t *page_offsets, int total_pages,
                                int start_page, bool is_sample,
                                const char *voice_id, uint16_t speed_x100,
                                uint8_t volume, char *err_out, size_t err_cap) {
    tts_stop();
    if (!text || len == 0) {
        if (err_out) snprintf(err_out, err_cap, "Không có nội dung để đọc");
        return ESP_ERR_INVALID_ARG;
    }

    const tts_voice_info_t *voice = tts_find_voice(voice_id);
    if (!load_model_and_init(voice, speed_x100, err_out, err_cap)) {
        return ESP_FAIL;
    }

    s_text = text;
    s_text_len = len;
    s_page_offs = page_offsets;
    s_total_pages = total_pages;
    s_start_page = start_page;
    s_is_sample = is_sample;

    atomic_store(&s_stop_req, false);
    atomic_store(&s_synth_done, false);
    atomic_store(&s_synth_failed, false);
    atomic_store(&s_finished, false);
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    s_playing_page = is_sample ? -1 : start_page;
    s_playing_start = 0;
    s_playing_end = 0;
    s_playing_seq = 0;
    xSemaphoreGive(s_ring_mux);
    s_last_reported_page = is_sample ? -1 : start_page;
    s_last_reported_seq = 0;
    atomic_store(&s_active, true);
    atomic_store(&s_synth_alive, true);

    /* Core 0 cho synth_task de worker PIE cua vtts_par_freertos chay Core 1.
     * Stack nam trong PSRAM (20 KB), khong ton RAM noi.
     * Uu tien 4 (cao hon main_task=1, thap hon input=5..6 va audio_play=10):
     * vtts_par_run nhuong 1 tick moi 200 ms va wait_if_paused da ep >= 1 tick
     * o FREERTOS_HZ=100 (truoc day pdMS_TO_TICKS(5)==0 gay treo doi cho
     * main_task + IDLE0 -> task_wdt sau 5 s). Giu duoc RTF ~0.55 va van nhuong
     * cho IDLE0 + main_task. */
    if (xTaskCreatePinnedToCoreWithCaps(
            synth_task_fn, "vtts_syn", VTTS_SYNTH_STACK_BYTES, NULL,
            4,
            &s_synth_task, 0,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        atomic_store(&s_synth_alive, false);
        atomic_store(&s_active, false);
        release_resources();
        if (err_out) snprintf(err_out, err_cap, "Lỗi tạo task tổng hợp");
        return ESP_ERR_NO_MEM;
    }

    audio_out_set_volume(volume);
    esp_err_t aerr = audio_out_start(pull_audio_cb, NULL);
    if (aerr != ESP_OK) {
        tts_stop();
        if (err_out) snprintf(err_out, err_cap, "Lỗi mở loa I2S/BH1098G");
        return aerr;
    }
    return ESP_OK;
}

esp_err_t tts_start_reader(const char *text, size_t len,
                           const uint32_t *page_offsets, int total_pages,
                           int start_page, const char *voice_id,
                           uint16_t speed_x100, uint8_t volume,
                           char *err_out, size_t err_cap) {
    return start_internal(text, len, page_offsets, total_pages, start_page,
                          false, voice_id, speed_x100, volume,
                          err_out, err_cap);
}

esp_err_t tts_start_sample(const char *voice_id, uint16_t speed_x100,
                           uint8_t volume, char *err_out, size_t err_cap) {
    tts_stop();
    const tts_voice_info_t *v = tts_find_voice(voice_id);
    const char *sample = strcmp(v->mode, "en") == 0
        ? "This is an offline voice test on Metalio E-Ink 4 Plus."
        : "Xin chào, đây là giọng đọc tiếng Việt chạy trực tiếp trên máy đọc sách.";
    size_t slen = strlen(sample);
    char *copy = (char *)heap_caps_malloc(slen + 1, MALLOC_CAP_SPIRAM);
    if (!copy) {
        if (err_out) snprintf(err_out, err_cap, "Thiếu PSRAM");
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, sample, slen + 1);
    esp_err_t err = start_internal(copy, slen, NULL, 0, 0, true,
                                   voice_id, speed_x100, volume,
                                   err_out, err_cap);
    if (err == ESP_OK) {
        s_sample_copy = copy;
    } else {
        heap_caps_free(copy);
    }
    return err;
}

void tts_stop(void) {
    atomic_store(&s_stop_req, true);
    atomic_store(&s_active, false);
    audio_out_stop();
    for (int i = 0; i < 300 && atomic_load(&s_synth_alive); i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    s_synth_task = NULL;
    release_resources();
}

bool tts_is_active(void) {
    return atomic_load(&s_active);
}

bool tts_poll_page(int *page_out) {
    if (!s_ring_mux) {
        return false;
    }
    bool changed = false;
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    if (s_playing_page >= 0 && s_playing_page != s_last_reported_page) {
        s_last_reported_page = s_playing_page;
        if (page_out) {
            *page_out = s_playing_page;
        }
        changed = true;
    }
    xSemaphoreGive(s_ring_mux);
    return changed;
}

bool tts_poll_span(int *page_out, uint32_t *start_out, uint32_t *end_out) {
    if (!s_ring_mux) {
        return false;
    }
    bool changed = false;
    xSemaphoreTake(s_ring_mux, portMAX_DELAY);
    if (s_playing_seq != s_last_reported_seq && s_playing_page >= 0) {
        s_last_reported_seq = s_playing_seq;
        s_last_reported_page = s_playing_page;
        if (page_out) *page_out = s_playing_page;
        if (start_out) *start_out = s_playing_start;
        if (end_out) *end_out = s_playing_end;
        changed = true;
    }
    xSemaphoreGive(s_ring_mux);
    return changed;
}

bool tts_take_finished(void) {
    return atomic_exchange(&s_finished, false);
}

void tts_set_volume(uint8_t volume) {
    audio_out_set_volume(volume);
}
