/*
 * metalio_board.h — Board definition + display definition cua du an
 * cho Metalio E-Ink 4 Plus, dung voi EPDiy upstream.
 */
#pragma once

#include "epd_board.h"   /* EpdBoardDefinition */
#include "epd_display.h" /* EpdDisplay_t */

#ifdef __cplusplus
extern "C" {
#endif

/* Board callbacks: init (LCD + GPIO), set_ctrl (XOE/MODE), poweron/off
 * (qua panel_power — trinh tu TPS cua stock), set_vcom (kep 1200 mV). */
extern const EpdBoardDefinition metalio_epd_board;

/* Display E0470A14-AF: 1216x684, bus 8-bit @ 20 MHz, waveform stock,
 * display_type = 0 (DISPLAY_TYPE_GENERIC — khop truong cuoi = 0 trong
 * EpdDisplay_t cua stock). */
extern const EpdDisplay_t metalio_display;

#ifdef __cplusplus
}
#endif
