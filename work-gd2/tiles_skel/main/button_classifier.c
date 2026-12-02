/*
 * button_classifier.c — xem button_classifier.h ve ngu nghia su kien.
 *
 * Mot task duy nhat so huu state machine cua moi nut. Cac deadline
 * (nguong giu, het cua so dup) duoc thuc thi bang timeout cua
 * xQueueReceive tren queue raw: moi vong lap tinh deadline som nhat
 * trong cac nut dang cho, ngu toi deadline do roi danh gia lai.
 */
#include "button_classifier.h"

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/task.h"

static const char *TAG = "btn_class";

#define RAW_QUEUE_LEN 32
#define EVT_QUEUE_LEN 16
#define CLASSIFIER_STACK 3072
#define CLASSIFIER_PRIO 6

typedef enum {
    ST_IDLE = 0, /* khong co gi dang dien ra */
    ST_DOWN1,    /* dang giu lan nhan thu nhat */
    ST_WAIT2,    /* da tha lan 1, dang cho cua so dup */
    ST_DOWN2,    /* dang giu lan nhan thu hai */
    ST_HELD      /* da phat NHAN_GIU, cho tha */
} btn_state_id_t;

typedef struct {
    btn_state_id_t state;
    uint32_t t_down_ms;    /* moc nhan xuong cua lan nhan hien tai */
    uint32_t t_up_ms;      /* moc tha cua lan nhan thu nhat (ST_WAIT2) */
    uint32_t first_dur_ms; /* thoi gian giu lan 1 (dung cho NHAN_NGAN) */
} btn_ctx_t;

typedef struct {
    input_button_t btn;
    bool pressed;
} raw_evt_t;

static QueueHandle_t s_raw_queue;
static QueueHandle_t s_evt_queue;
static btn_ctx_t s_ctx[INPUT_BTN_COUNT];

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

const char *input_button_name(input_button_t btn)
{
    switch (btn) {
    case INPUT_BTN_VOL_UP:  return "VOL+";
    case INPUT_BTN_VOL_DN:  return "VOL-";
    case INPUT_BTN_POWER:   return "POWER";
    case INPUT_BTN_AI:      return "AI";
    case INPUT_BTN_FRONT_L: return "FRONT-L";
    case INPUT_BTN_FRONT_M: return "FRONT-M";
    case INPUT_BTN_FRONT_R: return "FRONT-R";
    default:                return "?";
    }
}

const char *input_event_name(input_event_type_t type)
{
    switch (type) {
    case INPUT_EVT_NHAN_NGAN: return "NHAN_NGAN";
    case INPUT_EVT_NHAN_DUP:  return "NHAN_DUP";
    case INPUT_EVT_NHAN_GIU:  return "NHAN_GIU";
    default:                  return "?";
    }
}

static void emit(input_button_t btn, input_event_type_t type, uint32_t held_ms)
{
    input_event_t evt = {
        .button = btn,
        .type = type,
        .held_ms = held_ms,
        .time_ms = now_ms(),
    };
    if (xQueueSend(s_evt_queue, &evt, 0) != pdTRUE) {
        ESP_LOGW(TAG, "event queue day — bo su kien %s cua %s",
                 input_event_name(type), input_button_name(btn));
    }
}

/* Danh gia cac deadline cua mot nut tai thoi diem now. */
static void eval_timers(input_button_t btn, uint32_t now)
{
    btn_ctx_t *c = &s_ctx[btn];
    switch (c->state) {
    case ST_DOWN1:
    case ST_DOWN2:
        if (now - c->t_down_ms >= (uint32_t)BTN_HOLD_MS) {
            emit(btn, INPUT_EVT_NHAN_GIU, now - c->t_down_ms);
            c->state = ST_HELD;
        }
        break;
    case ST_WAIT2:
        if (now - c->t_up_ms >= (uint32_t)BTN_DOUBLE_MS) {
            emit(btn, INPUT_EVT_NHAN_NGAN, c->first_dur_ms);
            c->state = ST_IDLE;
        }
        break;
    default:
        break;
    }
}

static void handle_raw(const raw_evt_t *raw, uint32_t now)
{
    if (raw->btn >= INPUT_BTN_COUNT) {
        return;
    }
    btn_ctx_t *c = &s_ctx[raw->btn];
    if (raw->pressed) {
        switch (c->state) {
        case ST_IDLE:
            c->state = ST_DOWN1;
            c->t_down_ms = now;
            break;
        case ST_WAIT2:
            c->state = ST_DOWN2;
            c->t_down_ms = now;
            break;
        default:
            /* Nhan trung khi dang DOWN/HELD: bo qua (driver da khang rung
             * nen day chi la phong thu). */
            break;
        }
    } else {
        switch (c->state) {
        case ST_DOWN1:
            c->first_dur_ms = now - c->t_down_ms;
            c->t_up_ms = now;
            c->state = ST_WAIT2;
            break;
        case ST_DOWN2:
            emit(raw->btn, INPUT_EVT_NHAN_DUP, now - c->t_down_ms);
            c->state = ST_IDLE;
            break;
        case ST_HELD:
            c->state = ST_IDLE;
            break;
        default:
            break;
        }
    }
}

/* Deadline som nhat (ms tuyet doi) trong cac nut dang cho; UINT32_MAX
 * neu khong nut nao dang cho. */
static uint32_t next_deadline(uint32_t now)
{
    uint32_t best = UINT32_MAX;
    for (int i = 0; i < INPUT_BTN_COUNT; i++) {
        const btn_ctx_t *c = &s_ctx[i];
        uint32_t d = UINT32_MAX;
        if (c->state == ST_DOWN1 || c->state == ST_DOWN2) {
            d = c->t_down_ms + (uint32_t)BTN_HOLD_MS;
        } else if (c->state == ST_WAIT2) {
            d = c->t_up_ms + (uint32_t)BTN_DOUBLE_MS;
        }
        if (d != UINT32_MAX) {
            /* Deadline da qua thi danh gia ngay, khong cho. */
            if ((int32_t)(d - now) <= 0) {
                return now;
            }
            if (d < best) {
                best = d;
            }
        }
    }
    return best;
}

static void classifier_task(void *arg)
{
    (void)arg;
    raw_evt_t raw;
    while (true) {
        uint32_t now = now_ms();
        uint32_t dl = next_deadline(now);
        TickType_t wait = portMAX_DELAY;
        if (dl != UINT32_MAX) {
            uint32_t remain = dl - now;
            wait = pdMS_TO_TICKS(remain);
            if (wait == 0) {
                wait = 1;
            }
        }
        if (xQueueReceive(s_raw_queue, &raw, wait) == pdTRUE) {
            handle_raw(&raw, now_ms());
        }
        uint32_t after = now_ms();
        for (int i = 0; i < INPUT_BTN_COUNT; i++) {
            eval_timers((input_button_t)i, after);
        }
    }
}

esp_err_t button_classifier_init(void)
{
    s_raw_queue = xQueueCreate(RAW_QUEUE_LEN, sizeof(raw_evt_t));
    s_evt_queue = xQueueCreate(EVT_QUEUE_LEN, sizeof(input_event_t));
    if (s_raw_queue == NULL || s_evt_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    /* Stack o PSRAM (lan RAM 30/11): task chi nhan raw event qua
     * queue va phan loai — khong DMA tu stack, khong ngu canh ngat;
     * cung tien le task "storage" cua library.c. Giai phong
     * CLASSIFIER_STACK byte RAM noi thuong truc. */
    BaseType_t ok = xTaskCreateWithCaps(classifier_task, "btn_class",
                                        CLASSIFIER_STACK, NULL,
                                        CLASSIFIER_PRIO, NULL,
                                        MALLOC_CAP_SPIRAM |
                                            MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "san sang: nguong giu %d ms, cua so dup %d ms",
             BTN_HOLD_MS, BTN_DOUBLE_MS);
    return ESP_OK;
}

QueueHandle_t button_classifier_event_queue(void)
{
    return s_evt_queue;
}

void button_classifier_push_raw(input_button_t btn, bool pressed)
{
    if (s_raw_queue == NULL || btn >= INPUT_BTN_COUNT) {
        return;
    }
    raw_evt_t raw = {.btn = btn, .pressed = pressed};
    /* Queue day thi bo qua — toc do tay nguoi khong the lam day 32 muc
     * neu task phan loai con song; day chi la phong thu. */
    (void)xQueueSend(s_raw_queue, &raw, 0);
}
