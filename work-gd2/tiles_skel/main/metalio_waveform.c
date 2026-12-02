/*
 * metalio_waveform.c — Ghep cac bang LUT panel thanh cau truc EpdWaveform cua EPDiy.
 * Bang LUT = bang waveform cua FreeInk SDK (MIT, xem ../../../work-gd1/panel/waveform_stock.h);
 * thuat toan cat khung nhanh (wf_trim) port tu FreeInk SDK my_waveform_trim.c (MIT).
 * Copyright (c) 2026 FreeInk — giay phep MIT, toan van trong THIRD_PARTY_NOTICES.md.
 */
#include "metalio_waveform.h"

#include <string.h>

#include "epdiy.h"         /* MODE_DU / MODE_GC16 / MODE_GL16 */
#include "esp_log.h"
#include "waveform_stock.h" /* bang LUT panel (FreeInk SDK, MIT) */

/* --- Phases: tro thang vao bang LUT cua stock ------------------------ */
/* DU: bang nguon chi co chuoi toi dich 0 va 15; metalio_waveform_fast()
 * dung lai thanh bang day du (s_du_full) roi tro luts sang do. */
static EpdWaveformPhases s_phases_du = {
    .phases = 20,
    .luts = stock_lut_du20_source,
    .phase_times = NULL,
};
static const EpdWaveformPhases s_phases_gc16 = {
    .phases = 48,
    .luts = stock_lut_gc16_type2,
    .phase_times = NULL,
};
static const EpdWaveformPhases s_phases_gl16 = {
    .phases = 48,
    .luts = stock_lut_gl16_type5,
    .phase_times = NULL,
};

/* --- Range data: dai nhiet duy nhat [0, 50] C -> temp_ranges bit 0 --- */
static const EpdWaveformPhases *s_range_du[] = {&s_phases_du};
static const EpdWaveformPhases *s_range_gc16[] = {&s_phases_gc16};
static const EpdWaveformPhases *s_range_gl16[] = {&s_phases_gl16};

/* --- Modes (thu tu + type khop MY_WAVEFORM cua stock) ---------------- */
static const EpdWaveformMode s_mode_du = {
    .type = MODE_DU, /* 1 */
    .temp_ranges = 0x01,
    .range_data = s_range_du,
};
static const EpdWaveformMode s_mode_gc16 = {
    .type = MODE_GC16, /* 2 */
    .temp_ranges = 0x01,
    .range_data = s_range_gc16,
};
static const EpdWaveformMode s_mode_gl16 = {
    .type = MODE_GL16, /* 5 */
    .temp_ranges = 0x01,
    .range_data = s_range_gl16,
};
static const EpdWaveformMode *s_modes[] = {&s_mode_du, &s_mode_gc16,
                                           &s_mode_gl16};

static const EpdWaveformTempInterval s_temp_intervals[] = {
    {.min = STOCK_WF_TEMP_MIN_C, .max = STOCK_WF_TEMP_MAX_C},
};

const EpdWaveform metalio_stock_waveform = {
    .num_modes = 3,
    .num_temp_ranges = 1,
    .mode_data = s_modes,
    .temp_intervals = s_temp_intervals,
};

/* ------------------------------------------------------------------ */
/* Waveform NHANH cho cham UI (Nae 30/11)                              */
/* ------------------------------------------------------------------ */
/* Moi lan cham ve GC16 48 khung ~1,28 s (log may that) — Mike than "an
 * xong phai doi 2-3 s". Bang LUT cua ta trung tung byte voi bang hang
 * (CloudZao/Metalio-E-INK4-Plus, MIT) ma FreeInk SDK nhanh
 * feat/metalio-eink4-plus (MIT) dung; FreeInk rut gon chung bang
 * my_waveform_trim: cat bot phan xoa/bao hoa du ra o dau moi chuoi
 * (to, from), can phai roi them 3 khung giu -> GC16 36 khung, GL16
 * 37 khung. Thuat toan duoi day viet lai theo ban do (MIT, ghi cong
 * FreeInk), tham so giu nguyen: erase_max 11, sat_cut 5,
 * white_sat_cut 0, hold 3.
 * Ban 48 khung (metalio_stock_waveform) van dung cho clear luc khoi
 * dong / sau ngu va lam moi toan phan chong bong ma. */

#define WF_TRIM_ERASE_MAX 11
#define WF_TRIM_SAT_CUT 5
#define WF_TRIM_WHITE_SAT_CUT 0
#define WF_TRIM_HOLD 3
#define WF_MAX_PHASES 48
#define WF_FAST_GC16 36
#define WF_FAST_GL16 37

typedef uint8_t wf_lut_t[16][4]; /* [to][from/4], 4 action 2 bit tu bit cao */

static inline int lut_get(const wf_lut_t *d, int f, int to, int from) {
    return (d[f][to][from / 4] >> (6 - 2 * (from % 4))) & 3;
}
static inline void lut_set(wf_lut_t *d, int f, int to, int from, int v) {
    int sh = 6 - 2 * (from % 4);
    d[f][to][from / 4] = (uint8_t)((d[f][to][from / 4] & ~(3 << sh)) | (v << sh));
}

/* Rut gon mot bang; tra so khung, 0 neu khong vua cho dst. */
static int wf_trim(const uint8_t *src_luts, int phases, wf_lut_t *dst, int dst_max) {
    const wf_lut_t *src = (const wf_lut_t *)src_luts;
    static uint8_t seqs[16][16][WF_MAX_PHASES];
    static uint8_t lens[16][16];
    int longest = 0;
    for (int to = 0; to < 16; to++) {
        const int sat = to == 15 ? 2 : 1, erase = to == 15 ? 1 : 2;
        const int want_cut = to == 15 ? WF_TRIM_WHITE_SAT_CUT : WF_TRIM_SAT_CUT;
        for (int from = 0; from < 16; from++) {
            uint8_t seq[WF_MAX_PHASES];
            for (int f = 0; f < phases; f++) {
                seq[f] = (uint8_t)lut_get(src, f, to, from);
            }
            int a = 0, z = phases;
            while (a < phases && seq[a] == 0) a++;
            while (z > a && seq[z - 1] == 0) z--;
            int n = 0;
            if (a < z) {
                int e = 0, s = 0;
                while (a + e < z && seq[a + e] == erase) e++;
                while (a + e + s < z && seq[a + e + s] == sat) s++;
                int keep_e = e < WF_TRIM_ERASE_MAX ? e : WF_TRIM_ERASE_MAX;
                int cut = want_cut < s - 1 ? want_cut : s - 1;
                if (cut < 0) cut = 0;
                for (int i = 0; i < keep_e; i++) seqs[to][from][n++] = (uint8_t)erase;
                for (int i = 0; i < s - cut; i++) seqs[to][from][n++] = (uint8_t)sat;
                for (int i = a + e + s; i < z; i++) seqs[to][from][n++] = seq[i];
            }
            lens[to][from] = (uint8_t)n;
            if (n > longest) longest = n;
        }
    }
    int out = longest + WF_TRIM_HOLD;
    if (out > dst_max || out > phases) {
        return 0;
    }
    memset(dst, 0, (size_t)out * sizeof(wf_lut_t));
    for (int to = 0; to < 16; to++) {
        for (int from = 0; from < 16; from++) {
            int start = longest - lens[to][from];
            for (int i = 0; i < lens[to][from]; i++) {
                lut_set(dst, start + i, to, from, seqs[to][from][i]);
            }
        }
    }
    return out;
}

/* Nen trang 15->15 trong bang goc giu nguyen; FreeInk gan them 1 khung
 * day ve trang vao khung cuoi cung da co chuoi nao day ve trang. */
static void wf_gl16_white_tick(wf_lut_t *d, int frames) {
    int tick = -1;
    for (int f = frames - 1; f >= 0 && tick < 0; f--) {
        for (int from = 0; from < 15; from++) {
            if (lut_get(d, f, 15, from) == 2) {
                tick = f;
                break;
            }
        }
    }
    if (tick < 0) {
        tick = frames > 2 ? frames - 3 : 0;
    }
    d[tick][15][15 / 4] |= (uint8_t)(2 << (6 - 2 * (15 % 4)));
}

/* Chinh bang GL16 rut gon cho ve khac biet khong nhay den (lay y tu
 * gl16_changed_phase trong bartiprime/metalio-crosspoint-public, MIT,
 * ket hop giu du 18 xung den cho 15->0 nhu stock):
 * 1) Xam tinh 1..14 -> 1..14: ve 0 de nen xam/anh bia giu nguyen.
 * 2) Den tinh 0->0: bo pha dao trang (2), chi giu toi da 4 xung den (1)
 *    o cuoi de chu chong khong troi va khong loe trang.
 * 3) Dich den to=0 (from=1..14): bo xung day trang (2), chi day den;
 *    rieng 15->0 phuc hoi WF_TRIM_SAT_CUT (5) xung den bi wf_trim cat
 *    de chu den dam ngang ban stock 18 xung (can xung voi 0->15 18 trang). */
static void wf_gl16_clean_diff(wf_lut_t *d, int frames) {
    for (int g = 1; g < 15; g++) {
        for (int f = 0; f < frames; f++) {
            lut_set(d, f, g, g, 0);
        }
    }

    int blacks_00[WF_MAX_PHASES];
    int nb = 0;
    for (int f = 0; f < frames; f++) {
        if (lut_get(d, f, 0, 0) == 1 && nb < WF_MAX_PHASES) {
            blacks_00[nb++] = f;
        }
        lut_set(d, f, 0, 0, 0);
    }
    int keep_start = nb > 4 ? nb - 4 : 0;
    for (int i = keep_start; i < nb; i++) {
        lut_set(d, blacks_00[i], 0, 0, 1);
    }

    for (int from = 1; from < 15; from++) {
        for (int f = 0; f < frames; f++) {
            if (lut_get(d, f, 0, from) == 2) {
                lut_set(d, f, 0, from, 0);
            }
        }
    }

    int first_1 = frames;
    for (int f = 0; f < frames; f++) {
        if (lut_get(d, f, 0, 15) == 1) {
            first_1 = f;
            break;
        }
    }
    for (int i = 1; i <= WF_TRIM_SAT_CUT && first_1 - i >= 0; i++) {
        lut_set(d, first_1 - i, 0, 15, 1);
    }
}

static wf_lut_t s_fast_gc16[WF_FAST_GC16];
static wf_lut_t s_fast_gl16[WF_FAST_GL16];
static EpdWaveformPhases s_fphases_gc16 = {.phases = 0, .luts = NULL, .phase_times = NULL};
static EpdWaveformPhases s_fphases_gl16 = {.phases = 0, .luts = NULL, .phase_times = NULL};
static const EpdWaveformPhases *s_frange_gc16[] = {&s_fphases_gc16};
static const EpdWaveformPhases *s_frange_gl16[] = {&s_fphases_gl16};
static const EpdWaveformMode s_fmode_gc16 = {
    .type = MODE_GC16, .temp_ranges = 0x01, .range_data = s_frange_gc16};
static const EpdWaveformMode s_fmode_gl16 = {
    .type = MODE_GL16, .temp_ranges = 0x01, .range_data = s_frange_gl16};
static const EpdWaveformMode *s_fmodes[] = {&s_mode_du, &s_fmode_gc16, &s_fmode_gl16};
static const EpdWaveform s_fast_waveform = {
    .num_modes = 3,
    .num_temp_ranges = 1,
    .mode_data = s_fmodes,
    .temp_intervals = s_temp_intervals,
};

/* DU day du (Nae 01/12, Mike chot cham UI dung DU): bang nguon cua
 * hang (trung tung byte voi my_du_25_0 cua FreeInk) chi dinh nghia
 * chuoi toi dich 0 (den) va 15 (trang). Theo complete_du_build cua
 * FreeInk (MIT): dich 0..7 -> chuoi ve den, 8..15 -> ve trang, va 4
 * khung cuoi them xung den cho 0->0. Xam o UI se thanh den/trang cho
 * toi lan ve GC16 ke tiep. */
static wf_lut_t s_du_full[20];

static void wf_du_build(void) {
    const wf_lut_t *src = (const wf_lut_t *)stock_lut_du20_source;
    memset(s_du_full, 0, sizeof(s_du_full));
    for (int to = 0; to < 16; to++) {
        int to_bin = to < 8 ? 0 : 15;
        for (int from = 0; from < 16; from++) {
            for (int f = 0; f < 20; f++) {
                int a = lut_get(src, f, to_bin, from);
                if (a) {
                    lut_set(s_du_full, f, to, from, a);
                }
            }
        }
    }
    for (int f = 20 - 4; f < 20; f++) {
        lut_set(s_du_full, f, 0, 0, 1);
    }
    s_phases_du.luts = (const uint8_t *)s_du_full;
}

const EpdWaveform *metalio_waveform_fast(void) {
    static bool tried;
    if (!tried) {
        tried = true;
        wf_du_build();
        int gc = wf_trim(stock_lut_gc16_type2, 48, s_fast_gc16, WF_FAST_GC16);
        int gl = wf_trim(stock_lut_gl16_type5, 48, s_fast_gl16, WF_FAST_GL16);
        if (gc > 0 && gl > 0) {
            wf_gl16_white_tick(s_fast_gl16, gl);
            wf_gl16_clean_diff(s_fast_gl16, gl);
            s_fphases_gc16.phases = gc;
            s_fphases_gc16.luts = (const uint8_t *)s_fast_gc16;
            s_fphases_gl16.phases = gl;
            s_fphases_gl16.luts = (const uint8_t *)s_fast_gl16;
        }
        ESP_LOGI("metalio_wf", "waveform nhanh: GC16 %d khung, GL16 %d khung%s",
                 gc, gl, (gc > 0 && gl > 0) ? "" : " — LOI, dung ban 48 khung");
    }
    return s_fphases_gc16.luts ? &s_fast_waveform : &metalio_stock_waveform;
}

/* DU 8 khung cho go phim / cap nhat nhanh don sac (lay y tuong va
 * tham so tu short_du_build trong FreeInk SDK, MIT — file
 * BoardMetalioEInk4Plus/src/waveform/my_waveform.c). */
#define WF_SHORT_DU_FRAMES 8
static wf_lut_t s_short_du[WF_SHORT_DU_FRAMES];
static const EpdWaveformPhases s_short_du_phases = {
    .phases = WF_SHORT_DU_FRAMES,
    .luts = (const uint8_t *)s_short_du,
    .phase_times = NULL,
};
static const EpdWaveformPhases *s_short_du_ranges[] = {&s_short_du_phases};
static const EpdWaveformMode s_short_du_mode = {
    .type = MODE_DU,
    .temp_ranges = 0x01,
    .range_data = s_short_du_ranges,
};
static const EpdWaveformMode *s_short_du_modes[] = {&s_short_du_mode};
static const EpdWaveform s_short_du_waveform = {
    .num_modes = 1,
    .num_temp_ranges = 1,
    .mode_data = s_short_du_modes,
    .temp_intervals = s_temp_intervals,
};

const EpdWaveform *metalio_waveform_short_du(void) {
    static bool built;
    if (!built) {
        built = true;
        memset(s_short_du, 0, sizeof(s_short_du));
        for (int to = 0; to < 16; to++) {
            const int endpoint = to < 8 ? 0 : 15;
            const int action = endpoint == 0 ? 1 : 2;
            const int frames = endpoint == 0 ? 7 : 8;
            for (int from = 0; from < 16; from++) {
                if (to == from) {
                    continue;
                }
                for (int f = 0; f < frames; f++) {
                    lut_set(s_short_du, f, to, from, action);
                }
            }
        }
        /* 4 khung cuoi giu den 0->0 giong ban DU chuan. */
        for (int f = 4; f < WF_SHORT_DU_FRAMES; f++) {
            lut_set(s_short_du, f, 0, 0, 1);
        }
        ESP_LOGI("metalio_wf", "waveform DU-8 cho go phim san sang");
    }
    return &s_short_du_waveform;
}
