#pragma once

#include <driver/gpio.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#ifndef __DECLARE_RCC_ATOMIC_ENV
#define __DECLARE_RCC_ATOMIC_ENV (0)
#endif
/**
 * LCD bus configuration parameters.
 */
typedef struct {
    // GPIO numbers of the parallel bus pins.
    gpio_num_t data[16];

    // horizontal clock pin.
    gpio_num_t clock;
    // vertical clock pin
    gpio_num_t ckv;

    // horizontal "Start Pulse", enabling data input on the line shift register
    gpio_num_t start_pulse;
    // latch enable
    gpio_num_t leh;
    // vertical start pulse, resetting the vertical line shift register.
    gpio_num_t stv;
} lcd_bus_config_t;

/// Configuration structure for the LCD-based Epd driver.
typedef struct {
    // high time for CKV in 1/10us.
    size_t pixel_clock;    // = 12000000
    int ckv_high_time;     // = 70
    int line_front_porch;  // = 4
    int le_high_time;      // = 4
    int bus_width;         // = 16
    lcd_bus_config_t bus;
} LcdEpdConfig_t;

typedef bool (*line_cb_func_t)(void*, uint8_t*);
typedef void (*frame_done_func_t)(void*);

void epd_lcd_init(const LcdEpdConfig_t* config, int display_width, int display_height);
void epd_lcd_deinit();
void epd_lcd_frame_done_cb(frame_done_func_t, void* payload);
void epd_lcd_line_source_cb(line_cb_func_t, void* payload);
void epd_lcd_start_frame();
/**
 * Set the LCD pixel clock frequency in MHz.
 */
void epd_lcd_set_pixel_clock_MHz(int frequency);

/**
 * Diagnostic snapshot of the LCD/DMA path (project patch, PATCHES.md #11).
 * Used by the timed waits in render_lcd.c to pinpoint a stalled update:
 * if bb_eof_count advances but vsync_isr_count does not, the DMA runs and
 * the LCD timing/interrupt path is at fault; if neither advances, the DMA
 * never transferred.
 */
typedef struct {
    uint32_t vsync_isr_count;   ///< lcd_isr_vsync entries
    uint32_t frame_done_count;  ///< frame_done_cb invocations
    uint32_t bb_eof_count;      ///< GDMA bounce-buffer EOF events
    uint32_t batches;           ///< frame batches started
    int display_lines;          ///< configured display lines
    uint32_t lcd_int_status;    ///< LCD interrupt status (LL-masked)
} epd_lcd_diag_t;
void epd_lcd_diag_snapshot(epd_lcd_diag_t* out);

/**
 * ISR-safe read of just the bb_eof / frame_done counters (project
 * patch, PATCHES.md #25). For use from the line-source ISR, where the
 * full snapshot function (flash-resident) must not be called.
 */
void epd_lcd_diag_counters_isr(uint32_t* bb_eof_count, uint32_t* frame_done_count);

/**
 * Stop the LCD engine + DMA channel and drop the frame callbacks.
 * Task context only. Used to recover from a stalled frame instead of
 * waiting forever (project patch, PATCHES.md #13).
 */
void epd_lcd_abort_frame(void);
