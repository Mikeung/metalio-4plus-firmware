/*
 * tts_dl.h — Tai goi giong vtts qua WiFi (HTTPS Range + giai nen ZIP).
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT):
 *   src/tts/OfflineVoiceDownloader.cpp
 * Dung chung URL phat hanh cua eFlower/EchoPoint, ghi qua storage task
 * (library.h) de tranh loi DMA SDMMC khi WiFi dang bat, giai nen bang
 * tinfl ROM (rom/miniz.h).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "tts_voices.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TTS_DL_IDLE = 0,
    TTS_DL_RUNNING,
    TTS_DL_DONE,
    TTS_DL_ERROR,
    TTS_DL_CANCELLED,
} tts_dl_phase_t;

typedef struct {
    tts_dl_phase_t phase;
    int progress_pct;      /* 0..100, -1 neu chua biet */
    char message[128];
} tts_dl_status_t;

/* Bat dau task nen tai file giong (+ lex_en.bin neu voice->needs_lex)
 * ve /sdcard/tts/. Can WiFi dang CONNECTED. */
esp_err_t tts_dl_start(const tts_voice_info_t *voice);

void tts_dl_cancel(void);
bool tts_dl_busy(void);
void tts_dl_get_status(tts_dl_status_t *out);

#ifdef __cplusplus
}
#endif
