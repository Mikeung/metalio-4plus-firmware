#pragma once

#include "../output_common/render_context.h"

/**
 * Lighten / darken picels using the LCD driving method.
 */
void epd_push_pixels_lcd(RenderContext_t* ctx, short time, int color);

/**
 * Do a full update cycle with a configured context.
 */
void lcd_do_update(RenderContext_t* ctx);

/**
 * Print the underrun snapshot captured by the consumer ISR, if one is
 * pending (project patch, PATCHES.md #25). Task context only; called
 * from lcd_do_update() after each frame and from epd_draw_base() as a
 * backstop next to the "line buffer underrun occurred!" log.
 */
void epd_underrun_snapshot_flush(void);

/**
 * Worker thread for output calculation.
 * In LCD mode, both threads do the same thing.
 */
void lcd_calculate_frame(RenderContext_t* ctx, int thread_id);
