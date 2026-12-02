#include "band_scan.h"

#include <stdint.h>
#include <string.h>
#include "esp_attr.h"
#include "output_lcd/render_lcd.h"

enum {
    PANEL_WIDTH = 960,
    PANEL_HEIGHT = 540,
    BANDS = 12,
    BAND_ROWS = PANEL_HEIGHT / BANDS,
    PHASES = 38,
    FINAL_PHASE = PHASES - 1,
};

// epdiy has one render context. Its frame loop joins both feeders before preparing
// the next frame, so their row LUTs remain read-only throughout each DMA scan.
static papers3_band_direction_t requested_direction = PAPERS3_BAND_NONE;
static papers3_band_direction_t active_direction;
static int requested_group_size = 1;
static int active_group_size;
static int active_cycles;
static lut_build_func_t build_lut;
static lut_func_t lookup_pixels;
static const uint8_t *difference_image;
static const uint8_t *row_luts[BANDS];
static uint8_t phase_luts[BANDS][1024] __attribute__((aligned(16)));

void papers3_set_band_scan(papers3_band_direction_t direction, bool paired) {
    requested_direction = direction;
    requested_group_size = paired ? 2 : 1;
}

static void IRAM_ATTR prepare_bands(uint8_t *lut, const EpdWaveformPhases *waveform, int cycle) {
    // The final optical phase is simultaneous across all twelve bands.
    if (cycle == active_cycles - 1) {
        build_lut(lut, waveform, FINAL_PHASE);
        for (int band = 0; band < BANDS; ++band) {
            row_luts[band] = lut;
        }
        return;
    }

    // At most twelve phases are in flight. Build each one just once and reuse
    // its slot only after the trailing band has finished with it.
    if (cycle < FINAL_PHASE) {
        build_lut(phase_luts[cycle % BANDS], waveform, cycle);
    }
    for (int band = 0; band < BANDS; ++band) {
        int order = active_direction == PAPERS3_BAND_ORIENTATION_0 ? band : BANDS - 1 - band;
        int phase = cycle - order / active_group_size;
        row_luts[band] = phase >= 0 && phase < FINAL_PHASE ? phase_luts[phase % BANDS] : NULL;
    }
}

static void IRAM_ATTR lookup_band(const uint32_t *line, uint8_t *output,
                                  const uint8_t *unused_lut, uint32_t width) {
    (void)unused_lut;
    // The full-screen 1-byte-per-pixel difference image is in physical row order.
    size_t offset = (const uint8_t *)line - difference_image;
    const uint8_t *lut = row_luts[offset / (PANEL_WIDTH * BAND_ROWS)];
    if (lut) {
        lookup_pixels(line, output, lut, width);
    } else {
        memset(output, 0, width / 4);
    }
}

void __real_lcd_do_update(RenderContext_t *ctx);

void __wrap_lcd_do_update(RenderContext_t *ctx) {
    if (requested_direction == PAPERS3_BAND_NONE ||
        ctx->mode != (MODE_GL16 | MODE_PACKING_1PPB_DIFFERENCE) ||
        ctx->cycle_frames != PHASES || ctx->phase_times != NULL ||
        ctx->display_width != PANEL_WIDTH || ctx->display_height != PANEL_HEIGHT ||
        ctx->area.x != 0 || ctx->area.y != 0 ||
        ctx->area.width != PANEL_WIDTH || ctx->area.height != PANEL_HEIGHT) {
        __real_lcd_do_update(ctx);
        return;
    }

    active_direction = requested_direction;
    active_group_size = requested_group_size;
    active_cycles = PHASES + BANDS / active_group_size - 1;
    difference_image = ctx->data_ptr;
    build_lut = ctx->lut_build_func;
    lookup_pixels = ctx->lut_lookup_func;
    ctx->lut_build_func = prepare_bands;
    ctx->lut_lookup_func = lookup_band;
    ctx->cycle_frames = active_cycles;
    __real_lcd_do_update(ctx);
    ctx->cycle_frames = PHASES;
    ctx->current_frame = PHASES;
    ctx->lut_build_func = build_lut;
    ctx->lut_lookup_func = lookup_pixels;
}
