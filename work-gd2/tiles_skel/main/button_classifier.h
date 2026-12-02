/*
 * button_classifier.h — Lop phan loai nhan nut cho Metalio E-Ink 4 Plus.
 *
 * Nhan su kien tho (pressed/released da khang rung) tu driver nut
 * (tca9555_keys) va phan loai thanh 3 loai su kien qua FreeRTOS queue:
 *   - INPUT_EVT_NHAN_NGAN: nhan roi tha, khong co lan nhan thu hai
 *     trong cua so dup -> phat sau khi cua so dup het (tre ~BTN_DOUBLE_MS).
 *   - INPUT_EVT_NHAN_DUP:  hai lan nhan ngan lien tiep trong cua so dup
 *     -> phat ngay khi tha lan hai.
 *   - INPUT_EVT_NHAN_GIU:  giu nut >= BTN_HOLD_MS -> phat ngay khi cham
 *     nguong, lan tha sau do khong sinh su kien nua. Neu lan nhan thu
 *     hai (sau mot lan ngan) bi giu toi nguong thi cung phat NHAN_GIU
 *     (lan ngan truoc bi huy, khong phat NHAN_NGAN).
 *
 * Nguong la hang so bien dich, ghi de bang #define truoc khi include
 * hoac bang co -D khi build:
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

#ifndef BTN_HOLD_MS
#define BTN_HOLD_MS 600 /* giu >= 600 ms -> NHAN_GIU */
#endif
#ifndef BTN_DOUBLE_MS
#define BTN_DOUBLE_MS 350 /* cua so cho lan nhan thu hai -> NHAN_DUP */
#endif

typedef enum {
    INPUT_BTN_VOL_UP = 0, /* expander P10 */
    INPUT_BTN_VOL_DN,     /* expander P11 */
    INPUT_BTN_POWER,      /* expander P17 */
    INPUT_BTN_AI,         /* GPIO61 truc tiep — phim AI cung o mat
                             truoc (truoc day goi nham la BOOT/dev;
                             chan GPIO61 cua ESP32 trung chan BOOT
                             nhung tren may nay la phim AI) */
    INPUT_BTN_FRONT_L,    /* phim cam ung mat truoc TRAI — dai kinh
                             duoi man hinh qua FT6336U (khong phai nut
                             cung: main day canh nhan/tha vao day) */
    INPUT_BTN_FRONT_M,    /* phim cam ung mat truoc GIUA */
    INPUT_BTN_FRONT_R,    /* phim cam ung mat truoc PHAI */
    INPUT_BTN_COUNT
} input_button_t;

typedef enum {
    INPUT_EVT_NHAN_NGAN = 0,
    INPUT_EVT_NHAN_DUP,
    INPUT_EVT_NHAN_GIU
} input_event_type_t;

typedef struct {
    input_button_t button;
    input_event_type_t type;
    uint32_t held_ms; /* NHAN_GIU: thoi gian giu khi cham nguong;
                         NHAN_NGAN/NHAN_DUP: thoi gian giu cua lan nhan
                         (lan hai, voi NHAN_DUP) vua ket thuc */
    uint32_t time_ms; /* moc phat su kien, ms tu luc boot (esp_timer) */
} input_event_t;

/* Tao queue su kien + task phan loai. Goi 1 lan truoc khi push raw. */
esp_err_t button_classifier_init(void);

/* Queue nhan input_event_t (do classifier so huu, sau init moi doc). */
QueueHandle_t button_classifier_event_queue(void);

/*
 * Day mot chuyen trang thai tho. CHI goi tu ngu canh task (khong ISR).
 * pressed=true la canh nhan xuong da khang rung.
 */
void button_classifier_push_raw(input_button_t btn, bool pressed);

const char *input_button_name(input_button_t btn);
const char *input_event_name(input_event_type_t type);

#ifdef __cplusplus
}
#endif
