/*
 * audio_out.h — Duong ra loa trong Metalio E-Ink 4 Plus (ESP32-S31).
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT) + FreeInk SDK (MIT):
 *   - freeink-sdk/libs/hardware/BoardConfig/include/BoardConfig.h (METALIO_EINK4_PLUS)
 *   - freeink-sdk/libs/hardware/BoardConfig/include/MetalioAudio.h
 *   - freeink-sdk/libs/hardware/BoardConfig/include/detail/MetalioPcm.h
 *   - freeink-sdk/libs/hardware/AudioManager/src/AudioManager.cpp
 *
 * Phan cung: module audio BH1098G noi qua UART1 (TX=GPIO39, RX=GPIO38, 115200)
 * + I2S0 slave 16 kHz stereo 32-bit slot (BCLK=GPIO42, WS=GPIO43, DOUT=GPIO44),
 * amplifier loa ngoai tren TCA9555 P0.4 (active-high), rail radio tren P1.4.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define AUDIO_SAMPLE_RATE 16000u

/* Callback keo PCM mono 16-bit @ 16 kHz tu nguon (vtts ring buffer).
 * Tra > 0: so mau da dien; 0: het du lieu binh thuong; < 0: loi. */
typedef int (*audio_pcm_pull_cb_t)(int16_t *samples, size_t max_samples,
                                   void *ctx);

/* Bat dau phat luong PCM 16 kHz mono ra loa trong (che do Speaker Mode 1
 * cua BH1098G). Neu dang phat thi dung luong cu truoc. */
esp_err_t audio_out_start(audio_pcm_pull_cb_t cb, void *ctx);

/* Dung phat va ha amp P0.4; cho task phat thoat han. */
void audio_out_stop(void);

/* Giai phong I2S + UART truoc khi ngu sau / tat may. */
void audio_out_deinit(void);

bool audio_out_is_playing(void);

void audio_out_set_volume(uint8_t percent);
uint8_t audio_out_get_volume(void);

#ifdef __cplusplus
}
#endif
