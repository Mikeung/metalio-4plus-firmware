/*
 * tts_runner.h — Bo tong hop giong doc offline vtts cho reader EPUB/TXT.
 *
 * Port sang C/ESP-IDF tu trungtypo-png/eFlower (MIT):
 *   - src/tts/OfflineVttsRunner.cpp / OfflineVttsRunner.h
 *   - src/tts/TtsEngine.cpp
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

/* Kiem tra file giong (+ lex_en.bin neu can) da co tren SD chua
 * (tim trong /sdcard/tts/, du phong /sdcard/voices/).
 * Neu path_out != NULL va cap > 0, dien duong dan file giong tim duoc. */
bool tts_voice_is_installed(const tts_voice_info_t *voice,
                            char *path_out, size_t path_cap);

/* Tim duong dan lex_en.bin neu da co tren SD. */
bool tts_lex_is_installed(char *path_out, size_t path_cap);

/* Bat dau doc to tu trang `start_page` trong bo dem van ban PSRAM cua reader.
 * `text` va `page_offsets` thuoc quyen so huu cua reader — caller PHAI goi
 * tts_stop() truoc khi dong sach hoac phan trang lai.
 * `speed_x100`: 80..150 (0.8x..1.5x). `volume`: 0..100. */
esp_err_t tts_start_reader(const char *text, size_t len,
                           const uint32_t *page_offsets, int total_pages,
                           int start_page, const char *voice_id,
                           uint16_t speed_x100, uint8_t volume,
                           char *err_out, size_t err_cap);

/* Doc thu 1 cau ngan (trang cai dat TTS). */
esp_err_t tts_start_sample(const char *voice_id, uint16_t speed_x100,
                           uint8_t volume, char *err_out, size_t err_cap);

/* Dung tong hop + dung phat loa + giai phong tai nguyen PSRAM/vtts. */
void tts_stop(void);

bool tts_is_active(void);

/* Tra true neu trang dang phat vua sang trang moi (khac lan truoc). */
bool tts_poll_page(int *page_out);

/* Tra true neu cau hoac trang dang phat ra loa vua doi; dien trang
 * va khoang byte [start_out, end_out) trong text cua cau dang phat. */
bool tts_poll_span(int *page_out, uint32_t *start_out, uint32_t *end_out);

/* Tra true 1 lan khi doc het sach / cau mau va audio da phat xong. */
bool tts_take_finished(void);

/* Cap nhat am luong ngay khi dang doc. */
void tts_set_volume(uint8_t volume);

#ifdef __cplusplus
}
#endif
