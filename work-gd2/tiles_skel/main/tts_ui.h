/*
 * tts_ui.h — Trang cai dat & tai goi giong doc to offline (PAGE_TTS).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "fb.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    char voice_id[24];
    uint16_t speed_x100; /* 80..150 */
    uint8_t volume;      /* 0..100 */
    bool highlight;      /* to sang cau dang doc (mac dinh bat) */
} tts_prefs_t;

typedef enum {
    TTS_UI_NONE = 0,
    TTS_UI_BACK,
    TTS_UI_CHANGED,
    TTS_UI_START_READ,
    TTS_UI_TOGGLE_SAMPLE,
    TTS_UI_DOWNLOAD,
    TTS_UI_OPEN_WIFI,
} tts_ui_action_t;

void tts_ui_bind(tts_prefs_t *live, void (*on_changed)(void));
void tts_ui_enter(bool from_reader, const char *err_hint);
bool tts_ui_from_reader(void);
void tts_ui_set_note(const char *msg);
void tts_ui_render(fb_t *fb);
tts_ui_action_t tts_ui_handle_tap(int x, int y);

#ifdef __cplusplus
}
#endif
