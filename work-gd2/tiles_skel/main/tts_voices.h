/*
 * tts_voices.h — Bang giong doc offline vtts cho Metalio E-Ink 4 Plus.
 *
 * Port sang C tu trungtypo-png/eFlower (MIT): src/tts/TtsVoices.h
 * Copyright (c) trungtypo-png / EchoPoint Contributors (MIT License)
 * Model giong .vtts: Apache-2.0 (tuanpmt/vtts v0.11 / v0.13).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TTS_SD_DIR      "/sdcard/tts"
#define TTS_ALT_SD_DIR  "/sdcard/voices"
#define TTS_LEX_NAME    "lex_en.bin"
#define TTS_LEX_ZIP_SZ  954819u

#define TTS_DEFAULT_VOICE_ID  "vtts:vi-s"
#define TTS_SPEED_MIN_X100    80
#define TTS_SPEED_MAX_X100    150
#define TTS_SPEED_DEFAULT     100
#define TTS_VOLUME_DEFAULT    80

typedef struct {
    const char *id;
    const char *label;
    const char *filename;
    float calibration;
    float gain_db;
    const char *mode;
    bool needs_lex;
    uint32_t approx_zip_bytes;
} tts_voice_info_t;

static const tts_voice_info_t TTS_VOICES[] = {
    {
        "vtts:vi-s",
        "Tiếng Việt · Nữ (Nhẹ)",
        "vtts-vien-nu10-s-v0.11.q8.vtts",
        1.00f, 4.8f, "vi", false, 1104356u,
    },
    {
        "vtts:vi-m",
        "Tiếng Việt · Nữ (Chuẩn)",
        "vtts-vien-nu10-m-v0.11.q8.vtts",
        1.00f, 4.0f, "vi", false, 2368118u,
    },
    {
        "vtts:vien-s",
        "Việt-Anh · Tự động (Nhẹ)",
        "vtts-vien-nuen-s-v0.13.q8.vtts",
        1.00f, -4.0f, "auto", true, 1104810u,
    },
    {
        "vtts:vien-m",
        "Việt-Anh · Tự động (Chuẩn)",
        "vtts-vien-nuen-m-v0.13.q8.vtts",
        1.00f, -4.0f, "auto", true, 2368820u,
    },
    {
        "vtts:en-s",
        "English · Nữ (Nhẹ)",
        "vtts-en-nuen-s-v0.11.q8.vtts",
        1.49f, 12.5f, "en", true, 1103743u,
    },
    {
        "vtts:en-m",
        "English · Nữ (Chuẩn)",
        "vtts-en-nuen-m-v0.11.q8.vtts",
        1.47f, 11.0f, "en", true, 2365660u,
    },
};

#define TTS_VOICE_COUNT (sizeof(TTS_VOICES) / sizeof(TTS_VOICES[0]))

static inline const tts_voice_info_t *tts_find_voice(const char *id) {
    if (id && id[0]) {
        for (size_t i = 0; i < TTS_VOICE_COUNT; i++) {
            if (strcmp(TTS_VOICES[i].id, id) == 0) {
                return &TTS_VOICES[i];
            }
        }
    }
    return &TTS_VOICES[0];
}

#ifdef __cplusplus
}
#endif
