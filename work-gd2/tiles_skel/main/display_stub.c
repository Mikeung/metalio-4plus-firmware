// display_stub.c — xem display_stub.h. Chỉ biên dịch cho target ESP32.
#include "display_stub.h"

#include <stddef.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

static const char *TAG = "disp_stub";
static fb_t s_fb;
static uint8_t *s_buf;

fb_t *display_stub_init(void) {
    size_t size = (size_t)FB_W * FB_H / 2;
    s_buf = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_buf) {
        ESP_LOGE(TAG, "Khong cap phat duoc framebuffer %u byte trong PSRAM", (unsigned)size);
        return NULL;
    }
    fb_init(&s_fb, s_buf);
    ESP_LOGI(TAG, "Framebuffer stub san sang: %dx%d 4bpp, %u byte (PSRAM)", FB_W, FB_H, (unsigned)size);
    return &s_fb;
}

uint32_t display_stub_flush(const fb_t *fb, const char *tag) {
    uint32_t hash = 2166136261u;  // FNV-1a
    uint32_t n = fb_buffer_size(fb);
    for (uint32_t i = 0; i < n; i++) {
        hash ^= fb->data[i];
        hash *= 16777619u;
    }
    ESP_LOGI(TAG, "flush[%s]: checksum=%08x (stub — chua goi epd)", tag, (unsigned)hash);
    return hash;
}
