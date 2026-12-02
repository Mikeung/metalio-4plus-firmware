/*
 * metalio_waveform.h — Waveform panel E0470A14 cho firmware cua du an.
 * Du lieu LUT = bang waveform cua FreeInk SDK (MIT, Copyright (c) 2026 FreeInk);
 * xem ../../../work-gd1/panel/waveform_stock.h ve nguon.
 */
#pragma once

#include "epd_internals.h" /* EpdWaveform (EPDiy upstream) */

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 3 mode nhu stock: DU (type 1, 20 phases), GC16 (type 2, 48 phases),
 * GL16 (type 5, 48 phases); 1 dai nhiet [0, 50] C; phase_times = NULL
 * (nhip phase mac dinh cua EPDiy — giong stock).
 * Luu y: LUT cua mode DU la bang NGUON tam (stock_lut_du20_source) —
 * stock con bien doi runtime trong my_waveform_init; chap nhan sai
 * khac cho mode DU o vong test nay (PANEL-DESIGN muc 4).
 */
extern const EpdWaveform metalio_stock_waveform;

/* Ban rut gon cho lat trang / chuyen tab / cham UI khong nhay den:
 * GC16 36 khung, GL16 37 khung da loc pha dao nen (thuat toan
 * my_waveform_trim cua FreeInk SDK, MIT + loc GL16 lay y tu
 * bartiprime/metalio-crosspoint-public, MIT). Lan goi dau dung bang;
 * loi thi tra metalio_stock_waveform. */
const EpdWaveform *metalio_waveform_fast(void);

/* Ban DU cuc ngan 8 khung cho go phim (thuat toan short_du_build cua
 * FreeInk SDK, MIT): 7 khung day den, 8 khung day trang, 4 khung cuoi
 * giu den 0->0. Chi dung cho cap nhat chu/vung don sac toc do cao. */
const EpdWaveform *metalio_waveform_short_du(void);

#ifdef __cplusplus
}
#endif
