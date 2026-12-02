#include <stdint.h>
#include <string.h>

#include "../output_common/render_method.h"

#ifdef RENDER_METHOD_LCD

#include <esp_idf_version.h>
#include <esp_log.h>
#include <esp_timer.h>
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#if __has_include(<rom/cache.h>)
#include <rom/cache.h>
#elif __has_include(<esp32s3/rom/cache.h>)
#include <esp32s3/rom/cache.h>
#endif
#else
#include <rom/cache.h>
#endif

#include "../epd_internals.h"
#include "../output_common/line_queue.h"
#include "../output_common/lut.h"
#include "../output_common/render_context.h"
#include "epd_board.h"
#include "epdiy.h"
#include "lcd_driver.h"
#include "render_lcd.h"

// declare vector optimized line mask application.
void epd_apply_line_mask_VE(uint8_t* line, const uint8_t* mask, int mask_len);

///////////////// Timed frame waits (PATCHES.md #13) /////////////////
// Upstream waits on the frame_done / feed_done semaphores with
// portMAX_DELAY: if the LCD/DMA path stalls (platform quirk, dead
// peripheral), the caller hangs forever — with the panel rails still
// powered, in the epd_clear() path. Wait in 1 s slices instead, log a
// diagnostic snapshot of the LCD driver while waiting, and give up
// after a hard timeout so the error propagates to the caller.

#define EPD_WAIT_SLICE_MS 1000
#define EPD_WAIT_TIMEOUT_MS 10000

static void epd_lcd_log_diag(RenderContext_t* ctx, const char* what, uint32_t waited_ms) {
    epd_lcd_diag_t d;
    epd_lcd_diag_snapshot(&d);
    ESP_LOGW(
        "epd_lcd",
        "%s: da cho %lu ms — vsync_isr=%lu frame_done=%lu bb_eof=%lu "
        "batches=%lu display_lines=%d lines_consumed=%d lcd_int_st=0x%lx",
        what, (unsigned long)waited_ms, (unsigned long)d.vsync_isr_count,
        (unsigned long)d.frame_done_count, (unsigned long)d.bb_eof_count,
        (unsigned long)d.batches, d.display_lines, ctx->lines_consumed,
        (unsigned long)d.lcd_int_status
    );
}

static bool epd_wait_semaphore(SemaphoreHandle_t sem, RenderContext_t* ctx, const char* what) {
    uint32_t waited_ms = 0;
    while (xSemaphoreTake(sem, pdMS_TO_TICKS(EPD_WAIT_SLICE_MS)) != pdTRUE) {
        waited_ms += EPD_WAIT_SLICE_MS;
        epd_lcd_log_diag(ctx, what, waited_ms);
        // (PATCHES.md #29) Early bail: if a feeder already gave up via
        // the lq spin cap (it sets EPD_DRAW_TIMEOUT from feeder
        // context), the frame can never complete — the frame_done
        // being waited on here either never started or lost a feeder.
        // Flash #10's frame-30 deadlock burned the full 10 s budget
        // (drain max 10,485,782 us) even though both feeders had
        // exited ~8 s earlier. Bail within one slice instead; the
        // rail watchdog remains the last-resort guard. The push path
        // (epd_push_pixels_lcd) cannot false-trigger this: it starts
        // from a clean flag and runs no feeders.
        if (ctx->error & EPD_DRAW_TIMEOUT) {
            ESP_LOGE(
                "epd_lcd",
                "%s: feeder da bo cuoc (EPD_DRAW_TIMEOUT) — huy cho som sau %lu ms "
                "thay vi doi het %d ms",
                what, (unsigned long)waited_ms, EPD_WAIT_TIMEOUT_MS
            );
            epd_lcd_abort_frame();
            return false;
        }
        if (waited_ms >= EPD_WAIT_TIMEOUT_MS) {
            ESP_LOGE(
                "epd_lcd", "%s: TIMEOUT sau %lu ms — huy frame thay vi treo vo han",
                what, (unsigned long)waited_ms
            );
            epd_lcd_abort_frame();
            return false;
        }
    }
    return true;
}

///////////////// Underrun forensics + always-on feeder totals (PATCHES.md #25) /////////////////
// Flash #8 (26/11/2026): stage C1 (200x200 GC16) is clean, but stage
// C2 (full-screen GC16) completes all 48 frames with real data and
// still returns EPD_DRAW_EMPTY_LINE_QUEUE from exactly ONE underrun,
// logged at t=5539 — ~20 ms after frame 47's trigger, i.e. deep in the
// drain of the LAST frame. The patch #22 stats only measure frame 0
// of the first update, so the event itself is invisible: nobody knows
// whether a feeder stalled (max spike, prepared stuck), the consumer
// stalled and then caught up in a burst (prepared high, consumed
// jumps), or it is a frame-tail effect (prepared == total, queues
// drained). This block therefore:
//   (a) accumulates per-feeder totals (line counts, LUT/total sums,
//       per-line maxes for wait / LUT / total) over EVERY frame of
//       EVERY update — the cycle counter reads cost a few cycles
//       against a ~45 us/line feeder budget, so the hot path stays
//       effectively uninstrumented in cost, just always counted;
//   (b) captures a snapshot in the consumer ISR at the FIRST guard
//       hit of an update (both guard sites of patch #20), holding
//       frame index, prepared/consumed at that instant, bb_eof and
//       frame_done counters (via the IRAM accessor in lcd_driver.c),
//       both queues' positions and each feeder's max us/line so far.
//       The snapshot is printed later from task context (end of the
//       frame in lcd_do_update, backstop in epd_draw_base) — no
//       logging from ISR. Later guard hits in the same update only
//       bump a counter, which is itself diagnostic (hits ~= lines the
//       consumer had to fabricate after starvation began).
// Deliberately NOT changed here: cross-frame prefetch (starting to
// feed frame k+1 before frame k has fully drained). lcd_do_update()
// waits for both feeders' feed_done before notifying them for the
// next frame and prepare_context_for_next_frame() resets the shared
// counters, so prefetching would need a second context/queue set —
// not a localised change — and the flash #8 timing (underrun ~20 ms
// into frame 47, not at its start) gives no evidence for a boundary
// mechanism. If flash #9's snapshot shows frame==0 or consumed near
// 0, that verdict gets revisited.

#include <esp_cpu.h>
#include <esp_heap_caps.h>

#define EPD_CYC_PER_US (CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ)

///////////////// Repeated-line cache (PATCHES.md #31) /////////////////
// Within one frame the conversion LUT and the line mask are fixed,
// so the feeder's per-line function (LUT lookup + mask) is a pure
// function of the input difference line: two consecutive identical
// input lines produce byte-identical output. Flat content (the
// test pattern's quadrants, blank bands, solid fills) repeats lines
// heavily; real page content repeats less, so this is a complement
// to — not a substitute for — the raw LUT speed (also patch #31).
// The memo holds the POST-MASK output of the previous data line of
// the same frame and feeder; it is invalidated at every
// lcd_calculate_frame() entry (LUT content changes per frame, and
// entries from a previous update must never leak across). The hit
// test is a full memcmp of the input line, so a hit is exact by
// construction. Buffers are allocated lazily in internal RAM; on
// allocation failure the cache silently stays disabled.

static uint8_t* s_line_cache_in[NUM_RENDER_THREADS];
static uint8_t* s_line_cache_out[NUM_RENDER_THREADS];
static bool s_line_cache_valid[NUM_RENDER_THREADS];
static bool s_line_cache_disabled[NUM_RENDER_THREADS];
static int s_line_cache_width = -1;

static bool epd_line_cache_ensure(int thread_id, int width) {
    if (s_line_cache_disabled[thread_id]) {
        return false;
    }
    if (s_line_cache_in[thread_id] != NULL) {
        return s_line_cache_width == width;
    }
    s_line_cache_in[thread_id] = heap_caps_malloc(width, MALLOC_CAP_INTERNAL);
    s_line_cache_out[thread_id] = heap_caps_malloc(width / 4, MALLOC_CAP_INTERNAL);
    if (s_line_cache_in[thread_id] == NULL || s_line_cache_out[thread_id] == NULL) {
        heap_caps_free(s_line_cache_in[thread_id]);
        heap_caps_free(s_line_cache_out[thread_id]);
        s_line_cache_in[thread_id] = NULL;
        s_line_cache_out[thread_id] = NULL;
        s_line_cache_disabled[thread_id] = true;
        return false;
    }
    s_line_cache_width = width;
    return true;
}

typedef struct {
    uint32_t data_lines;
    uint32_t empty_lines;
    uint64_t lut_sum_cyc;
    uint64_t total_sum_cyc;
    // (PATCHES.md #28) sums for the two segments #25 only kept maxes
    // for: queue wait (data lines) and the whole empty-line path.
    // Flash #9 could not split "feeder blocked" from "feeder busy"
    // without them.
    uint64_t wait_sum_cyc;
    uint64_t empty_sum_cyc;
    // (PATCHES.md #30) full split of the data-line cost: mask sum
    // (previously only in the one-shot frame-0 stats) and per-line
    // ITERATION sums (cycle count from one line's cyc0 to the next
    // line's cyc0, attributed to the previous line's class). The
    // in-loop total (wait+LUT+mask) misses everything between the
    // mask and the next line's cyc0 — lq_commit, the claim, the
    // trigger check, preemption — which is exactly the gap between
    // the ~45-51 us in-loop averages and the ~0.76 production ratio
    // the flash #10 snapshots imply. iter - total = "khac" (other).
    uint64_t mask_sum_cyc;
    uint64_t iter_sum_cyc;
    uint64_t empty_iter_sum_cyc;
    // (PATCHES.md #31) repeated-line cache hits (data lines served
    // from the memo instead of the LUT+mask path).
    uint32_t cache_hits;
    uint32_t wait_max_cyc;
    uint32_t lut_max_cyc;
    uint32_t total_max_cyc;
    uint32_t empty_max_cyc;
} epd_feeder_totals_t;

static epd_feeder_totals_t s_feeder_totals[NUM_RENDER_THREADS];

typedef struct {
    int frame;           ///< ctx->current_frame when the guard fired
    int path;            ///< 1 = overtake guard, 2 = lq_read found queue empty
    int starved_thread;  ///< raw line_threads[lines_consumed] at that instant
    int prepared;        ///< lines_prepared at that instant
    int consumed;        ///< lines_consumed at that instant
    int total;           ///< lines_total
    uint32_t bb_eof;     ///< GDMA bounce-buffer EOF events so far
    uint32_t frame_done_cnt;  ///< frame_done_cb invocations so far
    int q_current[NUM_RENDER_THREADS];
    int q_last[NUM_RENDER_THREADS];
    uint32_t feeder_data_lines[NUM_RENDER_THREADS];
    uint32_t feeder_wait_max_us[NUM_RENDER_THREADS];
    uint32_t feeder_lut_max_us[NUM_RENDER_THREADS];
    uint32_t feeder_total_max_us[NUM_RENDER_THREADS];
} epd_underrun_snapshot_t;

static epd_underrun_snapshot_t s_underrun_snap;
static volatile bool s_underrun_pending;
/// guard hits in the current update, including the captured one
static volatile uint32_t s_underrun_hits;

/// Called from retrieve_line_isr (ISR context) at both EPD_DRAW_EMPTY_LINE_QUEUE
/// guard sites. First hit per capture window wins; the rest only count.
static void IRAM_ATTR epd_underrun_capture(RenderContext_t* ctx, int path, int thread_raw) {
    s_underrun_hits++;
    if (s_underrun_pending) {
        return;
    }
    epd_underrun_snapshot_t* s = &s_underrun_snap;
    s->frame = ctx->current_frame;
    s->path = path;
    s->starved_thread = thread_raw;
    s->prepared = atomic_load(&ctx->lines_prepared);
    s->consumed = ctx->lines_consumed;
    s->total = ctx->lines_total;
    epd_lcd_diag_counters_isr(&s->bb_eof, &s->frame_done_cnt);
    for (int i = 0; i < NUM_RENDER_THREADS; i++) {
        s->q_current[i] = atomic_load(&ctx->line_queues[i].current);
        s->q_last[i] = atomic_load(&ctx->line_queues[i].last);
        s->feeder_data_lines[i] = s_feeder_totals[i].data_lines;
        s->feeder_wait_max_us[i] = s_feeder_totals[i].wait_max_cyc / EPD_CYC_PER_US;
        s->feeder_lut_max_us[i] = s_feeder_totals[i].lut_max_cyc / EPD_CYC_PER_US;
        s->feeder_total_max_us[i] = s_feeder_totals[i].total_max_cyc / EPD_CYC_PER_US;
    }
    s_underrun_pending = true;
}

/// Print the captured snapshot (task context only) and clear it.
void epd_underrun_snapshot_flush(void) {
    if (!s_underrun_pending) {
        return;
    }
    s_underrun_pending = false;
    const epd_underrun_snapshot_t* s = &s_underrun_snap;
    ESP_LOGW(
        "epd_lcd",
        "UNDERRUN snapshot: frame=%d path=%s prepared=%d consumed=%d total=%d "
        "starved_thread=%d bb_eof=%lu frame_done=%lu guard_hits=%lu",
        s->frame, s->path == 1 ? "overtake" : "queue-empty", s->prepared, s->consumed,
        s->total, s->starved_thread, (unsigned long)s->bb_eof,
        (unsigned long)s->frame_done_cnt, (unsigned long)s_underrun_hits
    );
    ESP_LOGW(
        "epd_lcd",
        "UNDERRUN queues/feeder-max: q0(cur=%d last=%d) q1(cur=%d last=%d) | "
        "f0: lines=%lu wait_max=%lu LUT_max=%lu tong_max=%lu us | "
        "f1: lines=%lu wait_max=%lu LUT_max=%lu tong_max=%lu us",
        s->q_current[0], s->q_last[0], s->q_current[1], s->q_last[1],
        (unsigned long)s->feeder_data_lines[0], (unsigned long)s->feeder_wait_max_us[0],
        (unsigned long)s->feeder_lut_max_us[0], (unsigned long)s->feeder_total_max_us[0],
        (unsigned long)s->feeder_data_lines[1], (unsigned long)s->feeder_wait_max_us[1],
        (unsigned long)s->feeder_lut_max_us[1], (unsigned long)s->feeder_total_max_us[1]
    );
}

/// Reset totals + hit counter for a new update. Called from
/// lcd_do_update() before the feeders are first notified — the same
/// race-free point patch #21 uses for the per-frame error reset.
static void epd_underrun_monitor_reset(void) {
    memset(s_feeder_totals, 0, sizeof(s_feeder_totals));
    s_underrun_hits = 0;
    s_underrun_pending = false;
}

/// End-of-update feeder summary (one line per feeder). This is the
/// "end of each stage" print of patch #25: the harness stages C1/C2
/// are one lcd_do_update() each.
static void epd_feeder_totals_print(void) {
    for (int i = 0; i < NUM_RENDER_THREADS; i++) {
        const epd_feeder_totals_t* t = &s_feeder_totals[i];
        if (t->data_lines == 0 && t->empty_lines == 0) {
            continue;
        }
        uint32_t n = t->data_lines ? t->data_lines : 1;
        uint32_t ne = t->empty_lines ? t->empty_lines : 1;
        ESP_LOGI(
            "epd_lcd",
            "feeder tong ket[%d]: data=%lu rong=%lu | LUT avg=%llu max=%lu us | "
            "cho avg=%llu max=%lu us | tong avg=%llu max=%lu us | "
            "rong avg=%llu us (ngan sach drain ~32 us/dong data/feeder)",
            i, (unsigned long)t->data_lines, (unsigned long)t->empty_lines,
            (unsigned long long)(t->lut_sum_cyc / n / EPD_CYC_PER_US),
            (unsigned long)(t->lut_max_cyc / EPD_CYC_PER_US),
            (unsigned long long)(t->wait_sum_cyc / n / EPD_CYC_PER_US),
            (unsigned long)(t->wait_max_cyc / EPD_CYC_PER_US),
            (unsigned long long)(t->total_sum_cyc / n / EPD_CYC_PER_US),
            (unsigned long)(t->total_max_cyc / EPD_CYC_PER_US),
            (unsigned long long)(t->empty_sum_cyc / ne / EPD_CYC_PER_US)
        );
        // (PATCHES.md #30) data-line cost split by ITERATION time
        // (claim -> next claim): LUT + mask + wait + other. "other"
        // is everything the in-loop segments miss (lq_commit, claim,
        // trigger check, preemption between lines). The budget text
        // also changes with this patch: the LCD line period is
        // 16 us (320 clocks @ 20 MHz, lcd_driver.c), so during the
        // output window each of the two feeders must average
        // <= ~32 us per data line — the "~66 us" printed before came
        // from the 23 ms frame of the minimal test build and was
        // wrong for this driver (flash #10 frame timing: drain
        // 14,222 us = ~2.9 ms feeder ramp-up + 688 x 16 us output).
        {
            uint64_t iter_us = t->iter_sum_cyc / n / EPD_CYC_PER_US;
            uint64_t inloop_us = t->total_sum_cyc / n / EPD_CYC_PER_US;
            uint64_t other_us = iter_us > inloop_us ? iter_us - inloop_us : 0;
            ESP_LOGI(
                "epd_lcd",
                "feeder chi tiet[%d]: DATA iter avg=%llu us (LUT %llu + mask %llu + "
                "cho %llu + khac %llu) | rong iter avg=%llu us | cache hit=%lu",
                i, (unsigned long long)iter_us,
                (unsigned long long)(t->lut_sum_cyc / n / EPD_CYC_PER_US),
                (unsigned long long)(t->mask_sum_cyc / n / EPD_CYC_PER_US),
                (unsigned long long)(t->wait_sum_cyc / n / EPD_CYC_PER_US),
                (unsigned long long)other_us,
                (unsigned long long)(t->empty_iter_sum_cyc / ne / EPD_CYC_PER_US),
                (unsigned long)t->cache_hits
            );
        }
    }
    if (s_underrun_hits > 0) {
        ESP_LOGW(
            "epd_lcd", "feeder tong ket: update nay co %lu lan guard underrun cham",
            (unsigned long)s_underrun_hits
        );
    }
}

__attribute__((optimize("O3"))) static bool IRAM_ATTR
retrieve_line_isr(RenderContext_t* ctx, uint8_t* buf) {
    if (ctx->lines_consumed >= ctx->lines_total) {
        return false;
    }
    int thread = ctx->line_threads[ctx->lines_consumed];
    // (PATCHES.md #20) Upstream asserts thread < NUM_RENDER_THREADS,
    // which implicitly assumes the consumer never overtakes the
    // feeders' claim counter (lines_prepared). With the GDMA chain
    // fixed (patch #19) the LCD now consumes at full rate while the
    // S31 feeders run the C fallback LUT (no VE assembly), so the
    // consumer CAN overtake: line_threads[lines_consumed] then holds
    // an uninitialised heap byte (the array is malloc'd per draw in
    // epd_draw_base and only written at claim time) and the assert
    // panics the chip into a reboot loop (flash #6, 26/11/2026).
    // Treat a not-yet-claimed or out-of-range entry exactly like the
    // empty-queue case below: flag the error and fabricate a zero
    // line, so the frame ends with EPD_DRAW_EMPTY_LINE_QUEUE instead
    // of a panic.
    if (ctx->lines_consumed >= atomic_load(&ctx->lines_prepared)
        || thread >= NUM_RENDER_THREADS) {
        // (PATCHES.md #25) snapshot the starvation instant for forensics
        epd_underrun_capture(ctx, 1, thread);
        ctx->error |= EPD_DRAW_EMPTY_LINE_QUEUE;
        memset(buf, 0x00, ctx->display_width / 4);
        ctx->lines_consumed += 1;
        return false;
    }

    LineQueue_t* lq = &ctx->line_queues[thread];

    BaseType_t awoken = pdFALSE;

    if (lq_read(lq, buf) != 0) {
        // (PATCHES.md #25) snapshot the starvation instant for forensics
        epd_underrun_capture(ctx, 2, thread);
        ctx->error |= EPD_DRAW_EMPTY_LINE_QUEUE;
        memset(buf, 0x00, ctx->display_width / 4);
    }

    if (ctx->lines_consumed >= ctx->display_height) {
        memset(buf, 0x00, ctx->display_width / 4);
    }
    ctx->lines_consumed += 1;
    return awoken;
}

/// start the next frame in the current update cycle
static void IRAM_ATTR handle_lcd_frame_done(RenderContext_t* ctx) {
    epd_lcd_frame_done_cb(NULL, NULL);
    epd_lcd_line_source_cb(NULL, NULL);

    BaseType_t task_awoken = pdFALSE;
    xSemaphoreGiveFromISR(ctx->frame_done, &task_awoken);

    portYIELD_FROM_ISR();
}

///////////////// Frame timing: prep vs drain (PATCHES.md #28) /////////////////
// Flash #9 left the frame period unexplained: feeders are only busy
// ~20% of it in-loop, so where does the rest go? Split the two
// candidate sinks per update, measured with the CPU cycle counter:
//   prep  — prepare_context_for_next_frame() (per-frame LUT build),
//           run by the CALLER task before the feeders are notified;
//   drain — notify -> frame_done, i.e. the LCD output window the
//           feeders must keep up with.
// Plus a one-time log of the core lcd_do_update() itself runs on, so
// the bootlog pins the caller/feeder/ISR core layout on hardware
// (feeders are pinned feeder i -> core i in render.c; the app main
// task is pinned to CPU0 by the harness sdkconfig).

static uint64_t s_prep_sum_cyc;
static uint32_t s_prep_max_cyc;
static uint64_t s_drain_sum_cyc;
static uint32_t s_drain_max_cyc;
static bool s_caller_core_logged;

static void epd_frame_timing_reset(void) {
    s_prep_sum_cyc = 0;
    s_prep_max_cyc = 0;
    s_drain_sum_cyc = 0;
    s_drain_max_cyc = 0;
}

static void epd_frame_timing_print(int frames) {
    if (frames <= 0) {
        return;
    }
    ESP_LOGI(
        "epd_lcd",
        "frame timing: prep avg=%llu max=%lu us | drain avg=%llu max=%lu us "
        "(%d frame, caller core=%d)",
        (unsigned long long)(s_prep_sum_cyc / frames / EPD_CYC_PER_US),
        (unsigned long)(s_prep_max_cyc / EPD_CYC_PER_US),
        (unsigned long long)(s_drain_sum_cyc / frames / EPD_CYC_PER_US),
        (unsigned long)(s_drain_max_cyc / EPD_CYC_PER_US), frames, xPortGetCoreID()
    );
}

void lcd_do_update(RenderContext_t* ctx) {
    epd_set_mode(1);
    ESP_LOGI("epd_lcd", "lcd_do_update: bat dau, %d frame", ctx->cycle_frames);

    // (PATCHES.md #25) fresh underrun forensics for this update
    epd_underrun_monitor_reset();
    // (PATCHES.md #28) fresh frame timing for this update
    epd_frame_timing_reset();
    if (!s_caller_core_logged) {
        s_caller_core_logged = true;
        ESP_LOGI(
            "epd_lcd", "lcd_do_update chay tren core %d (feeder i ghim core i, ISR LCD/GDMA theo core goi init)",
            xPortGetCoreID()
        );
    }

    // (PATCHES.md #21) Per-frame error reset with accumulation.
    // Upstream keeps ctx->error sticky for the whole update, and
    // lcd_calculate_frame() checks it at frame entry: a single
    // EPD_DRAW_EMPTY_LINE_QUEUE raised by the consumer ISR during
    // frame 0 makes BOTH feeders take the "error" branch for frames
    // 1..47 — they start the frame but feed nothing, so one transient
    // underrun discards the remaining 47/48 of the update. Flash #7
    // (26/11/2026) shows exactly this signature in both C1 and C2:
    // 94 warnings each (= 47 frames x 2 feeders), while frame 0 of
    // each update demonstrably started clean (entry + trigger logs
    // printed) because epd_draw_base() does reset the flag per update
    // (render.c) — the missing reset is per FRAME. Fix here: clear
    // the flag before the feeders are notified for each frame and OR
    // each frame's result into an accumulator that is written back at
    // the end, so epd_draw_base() still reports the failure to the
    // caller, but one bad frame no longer poisons the whole update —
    // and an update following a failed one runs as new. The reset
    // point is race-free: at that moment both feeders are blocked in
    // ulTaskNotifyTake (their previous feed_done was taken below) and
    // the previous frame's consumer is done (its frame_done was
    // taken), so nobody can set the flag concurrently.
    enum EpdDrawError accumulated_error = EPD_DRAW_SUCCESS;

    int frames_timed = 0;
    for (uint8_t k = 0; k < ctx->cycle_frames; k++) {
        epd_lcd_frame_done_cb((frame_done_func_t)handle_lcd_frame_done, ctx);
        // (PATCHES.md #28) time the per-frame LUT build (prep)
        uint32_t prep_c0 = esp_cpu_get_cycle_count();
        prepare_context_for_next_frame(ctx);
        uint32_t prep_cyc = esp_cpu_get_cycle_count() - prep_c0;
        s_prep_sum_cyc += prep_cyc;
        if (prep_cyc > s_prep_max_cyc) {
            s_prep_max_cyc = prep_cyc;
        }
        ctx->error = EPD_DRAW_SUCCESS;

        // (PATCHES.md #29) Drop lines left unread in the queues by the
        // previous frame. After an underrun the consumer fabricates
        // the rest of the frame WITHOUT reading the queues (guard,
        // patch #20), while the feeders keep producing until they
        // notice the error flag — and a feeder that runs out of
        // claims exits lcd_calculate_frame() NORMALLY, without the
        // lq_reset() its blocked sibling performs on the wait_buf
        // bail path. The residue then sits in the ring. With the
        // per-frame error clear of patch #21 the next frame's feeders
        // no longer get an early exit from epd_lq_wait_buf, so a
        // frame that starts with both queues (nearly) full of stale
        // lines deadlocks: feeders block on full queues before the
        // claim counter reaches the trigger line, the LCD never
        // starts, and nothing drains the queues (flash #10, frame 30
        // of C2: both queues full at 95/95, prepared=98 < trigger=120,
        // frames_started/vsync/frame_done frozen). Resetting both
        // queues here — the same race-free point patch #21 uses for
        // the error flag (feeders blocked in ulTaskNotifyTake,
        // previous consumer finished) — removes the whole class.
        for (int i = 0; i < NUM_RENDER_THREADS; i++) {
            lq_reset(&ctx->line_queues[i]);
        }

        // start both feeder tasks
        xTaskNotifyGive(ctx->feed_tasks[!xPortGetCoreID()]);
        xTaskNotifyGive(ctx->feed_tasks[xPortGetCoreID()]);

        // transmission is started in renderer threads, now wait util it's done
        // (timed wait with diagnostics — PATCHES.md #13)
        int64_t t_frame = esp_timer_get_time();
        uint32_t drain_c0 = esp_cpu_get_cycle_count();
        bool frame_ok = epd_wait_semaphore(ctx->frame_done, ctx, "lcd_do_update frame_done");
        // (PATCHES.md #28) drain window: notify -> frame_done
        uint32_t drain_cyc = esp_cpu_get_cycle_count() - drain_c0;
        s_drain_sum_cyc += drain_cyc;
        if (drain_cyc > s_drain_max_cyc) {
            s_drain_max_cyc = drain_cyc;
        }
        frames_timed++;
        if (frame_ok) {
            for (int i = 0; i < NUM_RENDER_THREADS; i++) {
                if (!epd_wait_semaphore(
                        ctx->feed_done_smphr[i], ctx, "lcd_do_update feed_done"
                    )) {
                    frame_ok = false;
                    break;
                }
            }
        }
        if (!frame_ok) {
            ctx->error |= EPD_DRAW_TIMEOUT;
        }
        accumulated_error |= ctx->error;
        // (PATCHES.md #25) print any underrun snapshot captured during
        // this frame while the numbers are still fresh
        epd_underrun_snapshot_flush();
        if (!frame_ok) {
            break;
        }

        int64_t frame_ms = (esp_timer_get_time() - t_frame) / 1000;
        if (frame_ms > 1000) {
            ESP_LOGI("epd_lcd", "lcd_do_update: frame %d cham (%lld ms)", k, (long long)frame_ms);
        }

        ctx->current_frame++;

        // make the watchdog happy.
        vTaskDelay(0);
    }

    ctx->error = accumulated_error;

    // (PATCHES.md #25) end-of-update feeder totals (end of the stage)
    epd_feeder_totals_print();
    // (PATCHES.md #28) end-of-update frame timing (prep vs drain)
    epd_frame_timing_print(frames_timed);

    epd_lcd_line_source_cb(NULL, NULL);
    epd_lcd_frame_done_cb(NULL, NULL);

    epd_set_mode(0);
}

__attribute__((optimize("O3"))) static bool IRAM_ATTR
push_pixels_isr(RenderContext_t* ctx, uint8_t* buf) {
    // Output no-op outside of drawn area
    if (ctx->lines_consumed < ctx->area.y) {
        memset(buf, 0, ctx->display_width / 4);
    } else if (ctx->lines_consumed >= ctx->area.y + ctx->area.height) {
        memset(buf, 0, ctx->display_width / 4);
    } else {
        memcpy(buf, ctx->static_line_buffer, ctx->display_width / 4);
    }
    ctx->lines_consumed += 1;
    return pdFALSE;
}

/**
 * Populate the line mask for use in epd_push_pixels.
 */
static void push_pixels_populate_line(RenderContext_t* ctx, int color) {
    // Select fill pattern by draw color
    int fill_byte = 0;
    switch (color) {
        case 0:
            fill_byte = DARK_BYTE;
            break;
        case 1:
            fill_byte = CLEAR_BYTE;
            break;
        default:
            fill_byte = 0x00;
    }

    // Compute a line mask based on the drawn area
    uint8_t* dirtyness = malloc(ctx->display_width / 2);
    assert(dirtyness != NULL);

    memset(dirtyness, 0, ctx->display_width / 2);

    for (int i = 0; i < ctx->display_width; i++) {
        if ((i >= ctx->area.x) && (i < ctx->area.x + ctx->area.width)) {
            dirtyness[i / 2] |= i % 2 ? 0xF0 : 0x0F;
        }
    }
    epd_populate_line_mask(ctx->line_mask, dirtyness, ctx->display_width / 4);

    // mask the line pattern with the populated mask
    memset(ctx->static_line_buffer, fill_byte, ctx->display_width / 4);
    epd_apply_line_mask(ctx->static_line_buffer, ctx->line_mask, ctx->display_width / 4);

    free(dirtyness);
}

void epd_push_pixels_lcd(RenderContext_t* ctx, short time, int color) {
    // (PATCHES.md #21) Every top-level draw entry starts from a clean
    // error flag — epd_draw_base() already does this for updates; the
    // push path (epd_clear) did not, so a stale EPD_DRAW_* left in the
    // context by a previous update made epd_clear_area_cycles() bail
    // out after its first push group even when the pushes succeeded.
    ctx->error = EPD_DRAW_SUCCESS;
    ctx->current_frame = 0;
    ctx->lines_total = ctx->display_height;
    ctx->lines_consumed = 0;
    ctx->static_line_buffer = malloc(ctx->display_width / 4);
    assert(ctx->static_line_buffer != NULL);

    push_pixels_populate_line(ctx, color);
    epd_lcd_frame_done_cb((frame_done_func_t)handle_lcd_frame_done, ctx);
    epd_lcd_line_source_cb((line_cb_func_t)&push_pixels_isr, ctx);

    epd_set_mode(1);
    epd_lcd_start_frame();
    // (PATCHES.md #13) timed wait — upstream blocked here forever when
    // the frame never completed (the epd_clear() hang on ESP32-S31).
    int64_t t_push = esp_timer_get_time();
    if (!epd_wait_semaphore(ctx->frame_done, ctx, "epd_push_pixels frame_done")) {
        ctx->error |= EPD_DRAW_TIMEOUT;
    } else {
        int64_t push_ms = (esp_timer_get_time() - t_push) / 1000;
        if (push_ms > 500) {
            ESP_LOGI("epd_lcd", "epd_push_pixels: frame cham (%lld ms)", (long long)push_ms);
        }
    }
    epd_set_mode(0);

    free(ctx->static_line_buffer);
    ctx->static_line_buffer = NULL;
}

///////////////// Queue-wait diagnostics + hard spin cap (PATCHES.md #15) /////////////////
// Flash #3 (26/11/2026): with the cache msync fixed, epd_clear()
// completes, but lcd_do_update() wedges: both epd_prep feeders spin at
// 100% in the lq_current() wait loops of lcd_calculate_frame (proven by
// addr2line on the task-WDT register dumps: lcd_calculate_frame ->
// vTaskDelay(0) / lq_current). At configMAX_PRIORITIES-1 that starves
// every other task (IDLE, the app's rail watchdog), so the wait itself
// must (a) log a full state snapshot every EPD_LQ_SPIN_LOG_EVERY
// iterations so the next flash shows exactly where it spins, and
// (b) give up after EPD_LQ_SPIN_LIMIT iterations with EPD_DRAW_TIMEOUT
// instead of spinning forever. The ve_c_fallback.c functions in this
// path were verified byte-exact against upstream's scalar references
// by a host test (host_test/, 195 checks) before this instrumentation
// was added, so the spin is a queueing/scheduling issue, not LUT math.

#define EPD_LQ_SPIN_LOG_EVERY 200000
// (Vong 5, 26/11/2026) 2.000.000 -> 500.000 (~2,5 s): tran cu dai hon
// ca task_wdt (~5,8 s tinh tu luc treo) nen nhanh EPD_DRAW_TIMEOUT
// khong kip chay truoc khi WDT panic reset chip (flash 5). Xem
// PATCHES.md #18.
#define EPD_LQ_SPIN_LIMIT 500000

/// incremented every time a feeder hits the trigger line and starts a frame
static volatile int epd_frames_started;

static void epd_lq_log_snapshot(
    RenderContext_t* ctx, int thread_id, int line, uint32_t spins, int min_y, int max_y,
    int trigger_line
) {
    epd_lcd_diag_t d;
    epd_lcd_diag_snapshot(&d);
    ESP_LOGW(
        "epd_lcd",
        "lq-wait snapshot: thread=%d line=%d spins=%lu prepared=%d consumed=%d total=%d "
        "min_y=%d max_y=%d trigger=%d frames_started=%d | q0(cur=%d,last=%d) q1(cur=%d,last=%d) | "
        "vsync_isr=%lu frame_done=%lu bb_eof=%lu batches=%lu disp_lines=%d lcd_int_st=0x%lx err=0x%x",
        thread_id, line, (unsigned long)spins, atomic_load(&ctx->lines_prepared),
        ctx->lines_consumed, ctx->lines_total, min_y, max_y, trigger_line, epd_frames_started,
        atomic_load(&ctx->line_queues[0].current), atomic_load(&ctx->line_queues[0].last),
        atomic_load(&ctx->line_queues[1].current), atomic_load(&ctx->line_queues[1].last),
        (unsigned long)d.vsync_isr_count, (unsigned long)d.frame_done_count,
        (unsigned long)d.bb_eof_count, (unsigned long)d.batches, d.display_lines,
        (unsigned long)d.lcd_int_status, (unsigned)ctx->error
    );
}

/// Wait for a free slot in the feeder's line queue (upstream spun here
/// with vTaskDelay(0) and no bound). Returns NULL when the caller must
/// abort the frame: either EPD_DRAW_EMPTY_LINE_QUEUE was raised by the
/// consumer (upstream semantics) or the hard spin cap was hit (then
/// EPD_DRAW_TIMEOUT is set as well).
static uint8_t* IRAM_ATTR epd_lq_wait_buf(
    RenderContext_t* ctx, LineQueue_t* lq, int thread_id, int line, int min_y, int max_y,
    int trigger_line
) {
    uint32_t spins = 0;
    while (true) {
        // break in case of errors
        if (ctx->error & EPD_DRAW_EMPTY_LINE_QUEUE) {
            return NULL;
        }
        uint8_t* buf = lq_current(lq);
        if (buf != NULL) {
            return buf;
        }
        spins++;
        if ((spins % EPD_LQ_SPIN_LOG_EVERY) == 0) {
            epd_lq_log_snapshot(ctx, thread_id, line, spins, min_y, max_y, trigger_line);
        }
        if (spins >= EPD_LQ_SPIN_LIMIT) {
            ESP_LOGE(
                "epd_lcd",
                "lq-wait HARD CAP: thread=%d line=%d quay %lu vong khong co slot — "
                "dat EPD_DRAW_TIMEOUT va thoat thay vi quay vo han",
                thread_id, line, (unsigned long)spins
            );
            epd_lq_log_snapshot(ctx, thread_id, line, spins, min_y, max_y, trigger_line);
            ctx->error |= EPD_DRAW_TIMEOUT;
            return NULL;
        }
        vTaskDelay(0);
    }
}

///////////////// Feeder throughput stats (PATCHES.md #22) /////////////////
// One-shot per-line timing of the FIRST frame a feeder calculates
// after boot (in the harness: frame 0 of stage C1), split into queue
// wait (includes input pointer setup + PSRAM cache preload) / LUT
// lookup / line mask / total, per feeder thread, printed when the
// feeder leaves lcd_calculate_frame(). Motivation: flash #7 proved
// the LCD consumer outruns the two feeders (C fallback LUT, no VE
// assembly), but not by how much, nor which segment dominates — these
// numbers decide between queue depth / priority / loop optimisation.
// The CPU cycle counter costs ~nothing per sample; after each feeder
// has reported once, `measure` stays false and later frames run
// uninstrumented. Budget reference (corrected by PATCHES.md #30):
// the LCD line period in this driver is 16 us (320 clocks @ 20 MHz),
// so during the output window each of the two interleaved feeders
// must sustain < ~32 us per data line. (The ~66 us figure used
// before came from the 23 ms frame of the minimal test build.)
// (PATCHES.md #25) The per-line cycle reads taken here now also feed
// the always-on totals in the underrun-forensics block above (which
// owns the <esp_cpu.h> include and the EPD_CYC_PER_US define); this
// one-shot frame-0 print keeps its original behaviour unchanged.

typedef struct {
    uint32_t data_lines;
    uint32_t empty_lines;
    uint64_t wait_cyc;
    uint64_t lut_cyc;
    uint64_t mask_cyc;
    uint64_t total_cyc;
    uint64_t empty_cyc;
    uint32_t lut_max_cyc;
    uint32_t total_max_cyc;
} epd_feeder_stats_t;

static epd_feeder_stats_t s_feeder_stats[NUM_RENDER_THREADS];
static bool s_feeder_stats_printed[NUM_RENDER_THREADS];

static void epd_feeder_stats_flush(int thread_id, bool measure) {
    if (!measure || s_feeder_stats_printed[thread_id]) {
        return;
    }
    s_feeder_stats_printed[thread_id] = true;
    epd_feeder_stats_t* s = &s_feeder_stats[thread_id];
    if (s->data_lines == 0 && s->empty_lines == 0) {
        return;
    }
    uint32_t n = s->data_lines ? s->data_lines : 1;
    ESP_LOGI(
        "epd_lcd",
        "feeder stats[%d]: dong-data=%lu dong-rong=%lu | cho-queue avg=%llu us | "
        "LUT avg=%llu max=%lu us | mask avg=%llu us | tong avg=%llu max=%lu us "
        "(ngan sach drain ~32 us/dong data/feeder)",
        thread_id, (unsigned long)s->data_lines, (unsigned long)s->empty_lines,
        (unsigned long long)(s->wait_cyc / n / EPD_CYC_PER_US),
        (unsigned long long)(s->lut_cyc / n / EPD_CYC_PER_US),
        (unsigned long)(s->lut_max_cyc / EPD_CYC_PER_US),
        (unsigned long long)(s->mask_cyc / n / EPD_CYC_PER_US),
        (unsigned long long)(s->total_cyc / n / EPD_CYC_PER_US),
        (unsigned long)(s->total_max_cyc / EPD_CYC_PER_US)
    );
    if (s->empty_lines > 0) {
        ESP_LOGI(
            "epd_lcd", "feeder stats[%d]: dong rong avg=%llu us",
            thread_id, (unsigned long long)(s->empty_cyc / s->empty_lines / EPD_CYC_PER_US)
        );
    }
}

#define int_min(a, b) (((a) < (b)) ? (a) : (b))
// (PATCHES.md #24) Trigger line 63 -> 96: with the line queues deepened
// to 64 (render.c), bank ~96 committed lines (~3 ms of output) before
// the consumer starts, so a feeder jitter burst (log print, ISR storm,
// PSRAM contention between the two feeders) no longer immediately
// starves the strictly in-order consumer. Clamped below by the actual
// banking capacity of the queues so a shallow-queue configuration can
// never wait for a trigger that cannot be reached.
// (PATCHES.md #26) 96 -> 120 with the queues deepened to 96 (render.c):
// ~120 banked lines ≈ 4 ms of output headroom at the ~33 us/line the
// LCD drains, while the clamp below (2 x (96 - 1) - 2 = 188) still
// keeps the trigger reachable.
// (PATCHES.md #32) 120 -> 180: flash #10's frame-0 rates give the
// exact requirement — during the output window the LCD consumes
// 1 line/16 us while the feeders jointly produce ~0.0476 lines/us,
// a deficit of ~0.0149 lines/us over the 11,008 us output window, so
// the bank at LCD start must be >= ~164 lines for the frame to
// complete; 120 was short (catch at consumed=494), 180 clears it
// with margin and stays below the 188 banking-capacity clamp. Note
// the pessimistic bound (every line a data line at flash #10 in-loop
// rates) would need ~228 — more than the queues can bank — so this
// raise is a complement to the patch #31 hot-path work, not a
// substitute for it. Cost: first line out ~60 lines later
// (~1.5 ms/frame), no extra RAM.
// (PATCHES.md #34) 180 -> 240, enabled by the 128-deep queues of
// render.c (bank_capacity = 2 x (128 - 1) - 2 = 252, so the
// effective trigger is min(240, 684, 252) = 240). Flash #11 — with
// the patch #31 O3 LUT already active — still caught up at
// prepared ~620/688, i.e. ~68 lines/frame short (3,279 guard hits
// over 48 frames); the extra 60 banked lines plus the faster
// patch #33 LUT path close that gap with margin (see the deficit
// arithmetic in PATCHES.md #34). Cost: the climb to trigger takes
// ~60 more produced lines before the first line out (~1.3 ms/frame
// at flash #11 feeder rates, ~65 ms over a 48-frame update) — pure
// latency, no throughput cost inside the drain window.
#define EPD_TRIGGER_LINE 240
__attribute__((optimize("O3"))) void IRAM_ATTR
lcd_calculate_frame(RenderContext_t* ctx, int thread_id) {
    assert(ctx->lut_lookup_func != NULL);
    uint8_t* input_line = ctx->feed_line_buffers[thread_id];

    LineQueue_t* lq = &ctx->line_queues[thread_id];
    int l = 0;

    // if there is an error, start the frame but don't feed data.
    if (ctx->error) {
        memset(ctx->line_threads, 0, ctx->lines_total);
        epd_lcd_line_source_cb((line_cb_func_t)&retrieve_line_isr, ctx);
        epd_lcd_start_frame();
        ESP_LOGW("epd_lcd", "draw frame draw initiated, but an error flag is set: %X", ctx->error);
        return;
    }

    // line must be able to hold 2-pixel-per-byte or 1-pixel-per-byte data
    memset(input_line, 0x00, ctx->display_width);

    EpdRect area = ctx->area;
    int min_y, max_y, bytes_per_line, _ppB;
    const uint8_t* ptr_start;
    get_buffer_params(ctx, &bytes_per_line, &ptr_start, &min_y, &max_y, &_ppB);

    assert(area.width == ctx->display_width && area.x == 0 && !ctx->error);

    // index of the line that triggers the frame output when processed
    // (PATCHES.md #24) raised from upstream's 63 to EPD_TRIGGER_LINE,
    // clamped by the lines the two queues can actually bank
    // ((size - 1) usable slots each, minus the lines in flight).
    int bank_capacity = NUM_RENDER_THREADS * (ctx->line_queues[0].size - 1) - 2;
    int trigger_line = int_min(EPD_TRIGGER_LINE, max_y - min_y);
    trigger_line = int_min(trigger_line, bank_capacity);

    // (PATCHES.md #22) one-shot throughput measurement, first frame only
    const bool measure = (ctx->current_frame == 0) && !s_feeder_stats_printed[thread_id];
    epd_feeder_stats_t* stats = &s_feeder_stats[thread_id];

    // (PATCHES.md #15) one entry log per thread for the first frame, so
    // the bootlog shows the geometry the feeders actually work with.
    if (ctx->current_frame == 0) {
        ESP_LOGI(
            "epd_lcd",
            "lcd_calculate_frame[%d]: total=%d min_y=%d max_y=%d trigger=%d area=(%d,%d %dx%d)",
            thread_id, ctx->lines_total, min_y, max_y, trigger_line, area.x, area.y, area.width,
            area.height
        );
    }

    // (PATCHES.md #30) totals pointer is loop-invariant — hoist it,
    // and keep the previous line's cyc0/class for iteration accounting
    epd_feeder_totals_t* totals = &s_feeder_totals[thread_id];
    uint32_t prev_cyc0 = 0;
    int prev_kind = 0;  // 0 = none yet, 1 = data line, 2 = empty line
    // (PATCHES.md #31) the repeated-line memo never survives a frame:
    // the conversion LUT is rebuilt per frame, so last frame's outputs
    // are meaningless (and a previous update's doubly so).
    s_line_cache_valid[thread_id] = false;

    while (l = atomic_fetch_add(&ctx->lines_prepared, 1), l < ctx->lines_total) {
        ctx->line_threads[l] = thread_id;

        // queue is sufficiently filled to fill both bounce buffers, frame
        // can begin
        if (l - min_y == trigger_line) {
            // (PATCHES.md #15) prove the trigger fired (or not) in the log
            epd_frames_started++;
            // (PATCHES.md #28) frame 0 only: this print runs on a
            // FEEDER core at the exact trigger instant, and a blocking
            // UART write there delays both epd_lcd_start_frame() and
            // this feeder's next lines every frame. The frame-0 entry
            // log above already proves the trigger path.
            if (ctx->current_frame == 0) {
                ESP_LOGI(
                    "epd_lcd", "lcd_calculate_frame[%d]: trigger line %d -> epd_lcd_start_frame() (frame %d)",
                    thread_id, l, ctx->current_frame
                );
            }
            epd_lcd_line_source_cb((line_cb_func_t)&retrieve_line_isr, ctx);
            epd_lcd_start_frame();
        }

        // (PATCHES.md #22) per-line timing starts here — after the
        // trigger block above, so the one-off trigger log/start of the
        // trigger line does not pollute the segments.
        // (PATCHES.md #25) cycle reads are now unconditional: the
        // always-on totals below accumulate over every frame, and a
        // CSR read costs a few cycles against ~45 us/line.
        uint32_t cyc0 = esp_cpu_get_cycle_count();
        // (PATCHES.md #30) charge the elapsed iteration (previous
        // line's cyc0 -> this line's cyc0) to the previous line's
        // class; the tail of a frame's last line is dropped (<= 1
        // line per frame per feeder, ~0.3% of the sum).
        if (prev_kind == 1) {
            totals->iter_sum_cyc += cyc0 - prev_cyc0;
        } else if (prev_kind == 2) {
            totals->empty_iter_sum_cyc += cyc0 - prev_cyc0;
        }
        prev_cyc0 = cyc0;

        if (l < min_y || l >= max_y
            || (ctx->drawn_lines != NULL && !ctx->drawn_lines[l - area.y])) {
            uint8_t* buf = epd_lq_wait_buf(ctx, lq, thread_id, l, min_y, max_y, trigger_line);
            if (buf == NULL) {
                epd_feeder_stats_flush(thread_id, measure);
                lq_reset(lq);
                return;
            }
            memset(buf, 0x00, lq->element_size);
            lq_commit(lq);
            uint32_t empty_cyc = esp_cpu_get_cycle_count() - cyc0;
            totals->empty_lines++;
            totals->empty_sum_cyc += empty_cyc;
            if (empty_cyc > totals->empty_max_cyc) {
                totals->empty_max_cyc = empty_cyc;
            }
            if (measure) {
                stats->empty_lines++;
                stats->empty_cyc += empty_cyc;
            }
            prev_kind = 2;
            continue;
        }

        uint32_t* lp = (uint32_t*)input_line;
        const uint8_t* ptr = ptr_start + bytes_per_line * (l - min_y);

#if defined(CONFIG_IDF_TARGET_ESP32S31)
        // the S31 ROM cache API carries an L1_ infix, same signature
        Cache_Start_L1_DCache_Preload((uint32_t)ptr, ctx->display_width, 0);
#else
        Cache_Start_DCache_Preload((uint32_t)ptr, ctx->display_width, 0);
#endif

        lp = (uint32_t*)ptr;

        uint8_t* buf = epd_lq_wait_buf(ctx, lq, thread_id, l, min_y, max_y, trigger_line);
        if (buf == NULL) {
            epd_feeder_stats_flush(thread_id, measure);
            lq_reset(lq);
            return;
        }
        uint32_t cyc1 = esp_cpu_get_cycle_count();

        // (PATCHES.md #31) repeated-line memo: an input line identical
        // to the previous data line of this frame yields byte-identical
        // post-mask output (LUT + mask are fixed within a frame), so
        // copy the memo instead of recomputing. Probe + copy are
        // charged to the LUT segment and the store to the mask segment
        // so the segment split stays readable; the totals printout
        // reports the hit count alongside. Only the 1ppB layout
        // (input line == display_width bytes) is memoised.
        uint32_t cyc2;
        uint32_t cyc3;
        if (s_line_cache_valid[thread_id] && bytes_per_line == ctx->display_width
            && memcmp(ptr, s_line_cache_in[thread_id], bytes_per_line) == 0) {
            memcpy(buf, s_line_cache_out[thread_id], ctx->display_width / 4);
            totals->cache_hits++;
            cyc2 = esp_cpu_get_cycle_count();
            cyc3 = cyc2;
        } else {
            ctx->lut_lookup_func(lp, buf, ctx->conversion_lut, ctx->display_width);
            cyc2 = esp_cpu_get_cycle_count();

            // apply the line mask
            epd_apply_line_mask_VE(buf, ctx->line_mask, ctx->display_width / 4);

            // remember this line for a following identical one
            if (bytes_per_line == ctx->display_width
                && epd_line_cache_ensure(thread_id, ctx->display_width)) {
                memcpy(s_line_cache_in[thread_id], ptr, bytes_per_line);
                memcpy(s_line_cache_out[thread_id], buf, ctx->display_width / 4);
                s_line_cache_valid[thread_id] = true;
            }
            cyc3 = esp_cpu_get_cycle_count();
        }

        lq_commit(lq);
        // (PATCHES.md #25) always-on totals, every frame of every update
        {
            uint32_t wait_cyc = cyc1 - cyc0;
            uint32_t lut_cyc_t = cyc2 - cyc1;
            uint32_t total_cyc_t = cyc3 - cyc0;
            totals->data_lines++;
            totals->lut_sum_cyc += lut_cyc_t;
            totals->total_sum_cyc += total_cyc_t;
            totals->wait_sum_cyc += wait_cyc;
            // (PATCHES.md #30) mask segment sum for the totals split
            // (on a patch #31 cache hit cyc3 == cyc2, so this adds 0
            // and the cache cost lands in the LUT segment instead)
            totals->mask_sum_cyc += cyc3 - cyc2;
            if (wait_cyc > totals->wait_max_cyc) {
                totals->wait_max_cyc = wait_cyc;
            }
            if (lut_cyc_t > totals->lut_max_cyc) {
                totals->lut_max_cyc = lut_cyc_t;
            }
            if (total_cyc_t > totals->total_max_cyc) {
                totals->total_max_cyc = total_cyc_t;
            }
        }
        if (measure) {
            uint32_t lut_cyc = cyc2 - cyc1;
            uint32_t total_cyc = cyc3 - cyc0;
            stats->data_lines++;
            stats->wait_cyc += cyc1 - cyc0;
            stats->lut_cyc += lut_cyc;
            stats->mask_cyc += cyc3 - cyc2;
            stats->total_cyc += total_cyc;
            if (lut_cyc > stats->lut_max_cyc) {
                stats->lut_max_cyc = lut_cyc;
            }
            if (total_cyc > stats->total_max_cyc) {
                stats->total_max_cyc = total_cyc;
            }
        }
        prev_kind = 1;
    }
    epd_feeder_stats_flush(thread_id, measure);
}

#endif
