/*
 * ft6336u.c — xem ft6336u.h. Ban do thanh ghi FT6x36 (datasheet
 * FocalTech FT6336U):
 *   0x01 GEST_ID      0x02 TD_STATUS (so diem = nibble thap)
 *   0x03..0x06 diem 1 (XH, XL, YH, YL)   0x09..0x0C diem 2
 *   XH: bit 7:6 = event flag, bit 3:0 = X[11:8]
 *   YH: bit 7:4 = touch id,  bit 3:0 = Y[11:8]
 *   0xA3 chip id (FT6336U = 0x64)   0xA6 firmware id
 *   0xA4 G_MODE: 0 = polling, 1 = interrupt trigger
 */
#include "ft6336u.h"

#include <stdatomic.h>

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "metalio_4plus.h"

static const char *TAG = "ft6336u";

#define FT_REG_GEST_ID  0x01
#define FT_REG_TD_STATUS 0x02
#define FT_REG_G_MODE   0xA4
#define FT_REG_CHIP_ID  0xA3
#define FT_REG_FW_ID    0xA6
#define FT_G_MODE_TRIGGER 0x01

#define FT_BURST_START FT_REG_GEST_ID
#define FT_BURST_LEN   12 /* 0x01..0x0C: GEST, TD, diem1(4)+trong so/misc, diem2(4) */

#define I2C_TIMEOUT_MS    100
#define FT_POLL_IDLE_MS     30
#define FT_POLL_ACTIVE_MS   10
#define FT_REPRESS_MIN_MS   20
#define FT_STALE_RELEASE_MS 100 /* hoc tu FreeInk InputManager (MIT): nha cham neu doc I2C loi keo dai */
#define FT_EVT_QUEUE_LEN    32
#define FT_TASK_STACK     3072
#define FT_TASK_PRIO      5

static i2c_master_dev_handle_t s_dev;
static SemaphoreHandle_t s_irq_sem;
static TaskHandle_t s_poll_task;
static QueueHandle_t s_evt_queue;
static volatile uint32_t s_irq_seq;
static portMUX_TYPE s_live_spin = portMUX_INITIALIZER_UNLOCKED;
static bool s_live_active;
static uint16_t s_live_x;
static uint16_t s_live_y;
static atomic_bool s_pause_req = false;
static atomic_bool s_paused_ack = false;

static esp_err_t reg_read(uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len,
                                       I2C_TIMEOUT_MS);
}

static esp_err_t reg_write(uint8_t reg, uint8_t val)
{
    const uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), I2C_TIMEOUT_MS);
}

static void touch_isr(void *arg)
{
    (void)arg;
    __atomic_fetch_add(&s_irq_seq, 1, __ATOMIC_RELAXED);
    BaseType_t higher_woken = pdFALSE;
    if (s_irq_sem != NULL) {
        xSemaphoreGiveFromISR(s_irq_sem, &higher_woken);
    }
    if (s_poll_task != NULL) {
        vTaskNotifyGiveFromISR(s_poll_task, &higher_woken);
    }
    if (higher_woken == pdTRUE) {
        portYIELD_FROM_ISR();
    }
}

static void set_live_state(bool active, uint16_t x, uint16_t y)
{
    portENTER_CRITICAL(&s_live_spin);
    s_live_active = active;
    if (active) {
        s_live_x = x;
        s_live_y = y;
    }
    portEXIT_CRITICAL(&s_live_spin);
}

static void push_touch_event(ft6336u_touch_type_t type, uint16_t x, uint16_t y,
                             uint8_t id, uint32_t time_ms)
{
    if (s_evt_queue == NULL) {
        return;
    }
    ft6336u_touch_event_t ev = {
        .type = type,
        .x = x,
        .y = y,
        .id = id,
        .time_ms = time_ms,
    };
    if (xQueueSend(s_evt_queue, &ev, 0) != pdTRUE) {
        ESP_LOGW(TAG, "hang doi cham day — bo su kien %s",
                 type == FT6336U_TOUCH_DOWN ? "DOWN" : "UP");
    }
}

/* Task doc cam ung doc lap (stack PSRAM): khong bi chan khi e-ink dang
 * refresh ~0,9 s, va kiem tra ca EVT_UP / canh EVT_DOWN moi de 2 cham
 * nhanh khong bi gop thanh 1. */
static void ft6336u_poll_task(void *arg)
{
    (void)arg;
    bool touching = false;
    uint8_t last_id = 0;
    uint16_t last_x = 0;
    uint16_t last_y = 0;
    uint32_t last_down_ms = 0;
    uint32_t last_active_ms = 0;
    uint32_t last_down_irq = 0;
    uint32_t last_irq_seen = 0;
    uint32_t err_streak = 0;

    while (true) {
        if (atomic_load(&s_pause_req)) {
            atomic_store(&s_paused_ack, true);
            vTaskDelay(pdMS_TO_TICKS(FT_POLL_IDLE_MS));
            continue;
        }
        atomic_store(&s_paused_ack, false);
        TickType_t wait_ticks = pdMS_TO_TICKS(touching ? FT_POLL_ACTIVE_MS
                                                      : FT_POLL_IDLE_MS);
        (void)ulTaskNotifyTake(pdTRUE, wait_ticks);
        if (atomic_load(&s_pause_req)) {
            atomic_store(&s_paused_ack, true);
            continue;
        }

        uint32_t irq_before = __atomic_load_n(&s_irq_seq, __ATOMIC_RELAXED);
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000);
        ft6336u_report_t rep;
        esp_err_t err = ft6336u_read_report(&rep);
        if (err != ESP_OK) {
            err_streak++;
            if (err_streak == 1 || err_streak % 100 == 0) {
                ESP_LOGW(TAG, "touch doc loi %s (lien tiep %lu lan)",
                         esp_err_to_name(err), (unsigned long)err_streak);
            }
            /* Nha cham treo khi loi I2C keo dai (hoc tu FreeInk InputManager, MIT). */
            if (touching && (now_ms - last_active_ms) >= FT_STALE_RELEASE_MS) {
                touching = false;
                set_live_state(false, 0, 0);
                push_touch_event(FT6336U_TOUCH_UP, last_x, last_y, last_id,
                                 now_ms);
            }
            continue;
        }
        err_streak = 0;

        bool active = ft6336u_point_active(&rep);
        const ft6336u_point_t *p = &rep.points[0];

        if (!touching && active) {
            touching = true;
            last_id = p->id;
            last_x = p->x;
            last_y = p->y;
            last_down_ms = now_ms;
            last_active_ms = now_ms;
            last_down_irq = irq_before;
            set_live_state(true, p->x, p->y);
            push_touch_event(FT6336U_TOUCH_DOWN, p->x, p->y, p->id, now_ms);
        } else if (!touching && !active && irq_before != last_irq_seen &&
                   rep.count > 0 && p->event == FT6336U_EVT_UP &&
                   p->x < 2000 && p->y < 2000) {
            /* Cham rat nhanh da kip nha truoc luc poll doc: phat du DOWN+UP. */
            push_touch_event(FT6336U_TOUCH_DOWN, p->x, p->y, p->id, now_ms);
            push_touch_event(FT6336U_TOUCH_UP, p->x, p->y, p->id, now_ms);
        } else if (touching && !active) {
            touching = false;
            set_live_state(false, 0, 0);
            push_touch_event(FT6336U_TOUCH_UP, last_x, last_y, last_id, now_ms);
        } else if (touching && active) {
            last_active_ms = now_ms;
            /* Neu ngon tay nha va cham lai nhanh hon chu ky poll (bo qua
             * frame count=0/EVT_UP), FT6336U van phat canh INT moi +
             * EVT_DOWN (hoac doi touch id) -> tach thanh UP + DOWN moi. */
            bool new_press = (p->id != last_id) ||
                             (p->event == FT6336U_EVT_DOWN &&
                              irq_before != last_down_irq &&
                              (now_ms - last_down_ms) >= FT_REPRESS_MIN_MS);
            if (new_press) {
                push_touch_event(FT6336U_TOUCH_UP, last_x, last_y, last_id,
                                 now_ms);
                last_id = p->id;
                last_x = p->x;
                last_y = p->y;
                last_down_ms = now_ms;
                last_down_irq = irq_before;
                set_live_state(true, p->x, p->y);
                push_touch_event(FT6336U_TOUCH_DOWN, p->x, p->y, p->id, now_ms);
            } else {
                last_x = p->x;
                last_y = p->y;
                set_live_state(true, p->x, p->y);
            }
        }
        last_irq_seen = irq_before;
    }
}

const char *ft6336u_event_name(ft6336u_event_t evt)
{
    switch (evt) {
    case FT6336U_EVT_DOWN:    return "DOWN";
    case FT6336U_EVT_UP:      return "UP";
    case FT6336U_EVT_CONTACT: return "CONTACT";
    default:                  return "RSVD";
    }
}

esp_err_t ft6336u_init(i2c_master_bus_handle_t bus)
{
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BOARD_TOUCH_I2C_ADDR,
        .scl_speed_hz = BOARD_I2C_FREQ_HZ,
    };
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device 0x%02X loi %s", BOARD_TOUCH_I2C_ADDR,
                 esp_err_to_name(err));
        return err;
    }

    /* Nhan dang chip — doi chieu gia tri stock da chot o board header. */
    uint8_t chip = 0, fw = 0;
    err = reg_read(FT_REG_CHIP_ID, &chip, 1);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "doc chip id loi %s — touch khong phan hoi?",
                 esp_err_to_name(err));
        return err;
    }
    if (chip == BOARD_TOUCH_CHIP_ID_EXP) {
        ESP_LOGI(TAG, "chip id = 0x%02X — KHOP FT6336U ky vong", chip);
    } else {
        ESP_LOGW(TAG, "chip id = 0x%02X — LECH ky vong 0x%02X, van chay tiep",
                 chip, BOARD_TOUCH_CHIP_ID_EXP);
    }
    if (reg_read(FT_REG_FW_ID, &fw, 1) == ESP_OK) {
        ESP_LOGI(TAG, "firmware id = 0x%02X (stock ghi 0x%02X)", fw,
                 BOARD_TOUCH_FW_EXP);
    } else {
        ESP_LOGW(TAG, "doc firmware id loi — bo qua");
    }

    /* G_MODE: chuyen sang interrupt-trigger (stock: irq+feed). */
    uint8_t gmode = 0xFF;
    if (reg_read(FT_REG_G_MODE, &gmode, 1) == ESP_OK) {
        ESP_LOGI(TAG, "G_MODE hien tai = 0x%02X (0=polling, 1=trigger)",
                 gmode);
    }
    err = reg_write(FT_REG_G_MODE, FT_G_MODE_TRIGGER);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "ghi G_MODE loi %s — van chay o che do cu",
                 esp_err_to_name(err));
    } else if (reg_read(FT_REG_G_MODE, &gmode, 1) == ESP_OK) {
        ESP_LOGI(TAG, "G_MODE sau ghi = 0x%02X", gmode);
    }

    /* INT = GPIO5: input, pull-up, ngat canh xuong (datasheet:
     * active-low). Muc tinh luc khoi dong duoc log de vong flash dau
     * doi chieu voi ghi chu "level=1" cua stock. */
    s_irq_sem = xSemaphoreCreateBinary();
    s_evt_queue = xQueueCreate(FT_EVT_QUEUE_LEN, sizeof(ft6336u_touch_event_t));
    if (s_irq_sem == NULL || s_evt_queue == NULL) {
        return ESP_ERR_NO_MEM;
    }
    gpio_config_t io_cfg = {
        .pin_bit_mask = 1ULL << BOARD_TOUCH_INT_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    err = gpio_config(&io_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_config INT loi %s", esp_err_to_name(err));
        return err;
    }
    /* Stack o PSRAM (nhu tca9555_keys) de khong an RAM noi; tao task
     * truoc khi dang ky ISR de s_poll_task san sang ngay. */
    BaseType_t ok = xTaskCreateWithCaps(ft6336u_poll_task, "ft6336u",
                                        FT_TASK_STACK, NULL, FT_TASK_PRIO,
                                        &s_poll_task,
                                        MALLOC_CAP_SPIRAM |
                                            MALLOC_CAP_8BIT);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    err = gpio_isr_handler_add(BOARD_TOUCH_INT_GPIO, touch_isr, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gpio_isr_handler_add INT loi %s (app da goi "
                      "gpio_install_isr_service chua?)",
                 esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "INT GPIO%d san sang, muc tinh hien tai = %d (task poll %d/%d ms)",
             BOARD_TOUCH_INT_GPIO, gpio_get_level(BOARD_TOUCH_INT_GPIO),
             FT_POLL_ACTIVE_MS, FT_POLL_IDLE_MS);
    return ESP_OK;
}

esp_err_t ft6336u_read_report(ft6336u_report_t *out)
{
    uint8_t buf[FT_BURST_LEN];
    esp_err_t err = reg_read(FT_BURST_START, buf, sizeof(buf));
    if (err != ESP_OK) {
        return err;
    }
    out->gesture = buf[0];
    uint8_t count = (uint8_t)(buf[1] & 0x0F);
    if (count > FT6336U_MAX_POINTS) {
        /* TD_STATUS > 2 la khung rac/reset — khong kep thanh cham gia. */
        out->count = 0;
        return ESP_OK;
    }
    out->count = count;
    for (int i = 0; i < FT6336U_MAX_POINTS; i++) {
        /* Diem 1 o offset 2, diem 2 o offset 8 (cach nhau boi 2 thanh
         * ghi trong so/misc 0x07/0x08). */
        const uint8_t *p = &buf[2 + i * 6];
        ft6336u_point_t *pt = &out->points[i];
        pt->event = (ft6336u_event_t)((p[0] >> 6) & 0x03);
        pt->x = (uint16_t)(((p[0] & 0x0F) << 8) | p[1]);
        pt->id = (uint8_t)((p[2] >> 4) & 0x0F);
        pt->y = (uint16_t)(((p[2] & 0x0F) << 8) | p[3]);
    }
    return ESP_OK;
}

bool ft6336u_point_active(const ft6336u_report_t *rep)
{
    if (rep == NULL || rep->count == 0) {
        return false;
    }
    const ft6336u_point_t *pt = &rep->points[0];
    return pt->event == FT6336U_EVT_DOWN || pt->event == FT6336U_EVT_CONTACT;
}

bool ft6336u_pop_event(ft6336u_touch_event_t *out, TickType_t timeout)
{
    if (s_evt_queue == NULL || out == NULL) {
        return false;
    }
    return xQueueReceive(s_evt_queue, out, timeout) == pdTRUE;
}

void ft6336u_flush_events(void)
{
    if (s_evt_queue != NULL) {
        xQueueReset(s_evt_queue);
    }
}

void ft6336u_flush_events_before(uint32_t cutoff_ms)
{
    if (s_evt_queue == NULL) {
        return;
    }
    ft6336u_touch_event_t ev;
    while (xQueuePeek(s_evt_queue, &ev, 0) == pdTRUE) {
        if ((int32_t)(ev.time_ms - cutoff_ms) > 0) {
            break;
        }
        if (xQueueReceive(s_evt_queue, &ev, 0) != pdTRUE) {
            break;
        }
    }
}

void ft6336u_current_point(bool *active, uint16_t *x, uint16_t *y)
{
    portENTER_CRITICAL(&s_live_spin);
    if (active != NULL) {
        *active = s_live_active;
    }
    if (x != NULL) {
        *x = s_live_x;
    }
    if (y != NULL) {
        *y = s_live_y;
    }
    portEXIT_CRITICAL(&s_live_spin);
}

bool ft6336u_wait_irq(TickType_t timeout)
{
    if (s_irq_sem == NULL) {
        return false;
    }
    return xSemaphoreTake(s_irq_sem, timeout) == pdTRUE;
}

int ft6336u_int_level(void)
{
    return gpio_get_level(BOARD_TOUCH_INT_GPIO);
}

void ft6336u_suspend_for_sleep(void)
{
    if (s_poll_task == NULL) {
        return;
    }
    (void)gpio_intr_disable(BOARD_TOUCH_INT_GPIO);
    atomic_store(&s_paused_ack, false);
    atomic_store(&s_pause_req, true);
    xTaskNotifyGive(s_poll_task);
    for (int i = 0; i < 50 && !atomic_load(&s_paused_ack); i++) {
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    if (!atomic_load(&s_paused_ack)) {
        ESP_LOGW(TAG, "suspend_for_sleep: het thoi gian cho poll_task dung");
    }
}

void ft6336u_resume_from_sleep(void)
{
    if (s_poll_task == NULL) {
        return;
    }
    (void)gpio_intr_enable(BOARD_TOUCH_INT_GPIO);
    atomic_store(&s_paused_ack, false);
    atomic_store(&s_pause_req, false);
    xTaskNotifyGive(s_poll_task);
}
