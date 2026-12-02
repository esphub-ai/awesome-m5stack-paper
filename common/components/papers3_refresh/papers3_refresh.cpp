#include "papers3_refresh.h"
#include "band_scan.h"
#include "epdiy.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_system.h"
#include "driver/gpio.h"

namespace papers3 {
namespace {
constexpr int framebufferBytes = 960 * 540 / 2;
extern const uint8_t balanced[] asm("_binary_balanced_bin_start");
extern const uint8_t blackClean[] asm("_binary_black_clean_bin_start");
extern const uint8_t history[] asm("_binary_history_bin_start");

struct TextWaveform {
    EpdWaveformPhases phases;
    const EpdWaveformPhases *range;
    EpdWaveformMode mode;
    const EpdWaveformMode *entry;
    EpdWaveformTempInterval temperatures{0, 9999};
    EpdWaveform waveform;

    TextWaveform(EpdDrawMode type, int count, const uint8_t *data)
        : phases{count, data, nullptr}, range(&phases),
          mode{static_cast<uint8_t>(type), 1, &range}, entry(&mode),
          waveform{1, 1, &entry, &temperatures} {}
};

TextWaveform text(MODE_GL16, 38, balanced);
TextWaveform clean(MODE_GL16, 38, blackClean);
TextWaveform recovery(MODE_GC16, 44, history);
EpdiyHighlevelState state;
bool needsRecovery;
bool powered;

void enablePaperRails(epd_ctrl_state_t *) {
    gpio_set_level(GPIO_NUM_45, 1);
    esp_rom_delay_us(100);
    gpio_set_level(GPIO_NUM_46, 1);
    esp_rom_delay_us(100);
    gpio_set_level(GPIO_NUM_17, 1);
    gpio_set_level(GPIO_NUM_13, 1);
}

void powerOnIfNeeded() {
    if (!powered) {
        epd_poweron();
        powered = true;
    }
}

uint8_t cleanReference(uint8_t target, uint8_t previous) {
    if (target == previous) {
        if (target == 15) return 14;
        if (target == 0) return 15;
    }
    return previous;
}

void prepareCleanReference() {
    for (int i = 0; i < framebufferBytes; ++i) {
        uint8_t target = state.front_fb[i];
        uint8_t old = state.back_fb[i];
        state.back_fb[i] = cleanReference(target & 15, old & 15)
                         | (cleanReference(target >> 4, old >> 4) << 4);
    }
}

bool driveFrame(const EpdWaveform *waveform, EpdDrawMode mode, int temperature,
                papers3_band_direction_t direction) {
    epd_hl_waveform(&state, waveform);
    papers3_set_band_direction(direction);
    powerOnIfNeeded();
    epd_set_lcd_pixel_clock_MHz(direction == PAPERS3_BAND_NONE ? 24 : 18);
    const auto result = epd_hl_update_screen(&state, mode, temperature);
    papers3_set_band_direction(PAPERS3_BAND_NONE);
    needsRecovery = result != EPD_DRAW_SUCCESS;
    if (needsRecovery) ESP_LOGE("papers3_refresh", "EPD update failed: 0x%x", static_cast<unsigned>(result));
    return !needsRecovery;
}
}

uint8_t *initDisplay() {
    // The board power hold is active-low.
    gpio_set_level(GPIO_NUM_44, 0);
    gpio_set_direction(GPIO_NUM_44, GPIO_MODE_OUTPUT);
    static EpdBoardDefinition board = epd_board_m5papers3;
    board.poweron = enablePaperRails;
    static EpdDisplay_t panel = ED047TC2;
    panel.bus_speed = 24;
    epd_init(&board, &panel, EPD_LUT_1K);
    state = epd_hl_init(&text.waveform);
    epd_set_rotation(EPD_ROT_INVERTED_PORTRAIT);
    powerOnIfNeeded();
    epd_clear();
    ESP_ERROR_CHECK(esp_register_shutdown_handler(releasePower));
    return state.front_fb;
}

void releasePower() {
    if (powered) {
        epd_poweroff();
        powered = false;
    }
}

bool refresh(Update update) {
    return refresh(update, Waveform::balanced);
}

bool refresh(Update update, Waveform waveform) {
    if (needsRecovery) {
        for (int i = 0; i < framebufferBytes; ++i) state.back_fb[i] = ~state.front_fb[i];
        // Rebase displays the target frame. A requested clean still runs after a successful rebase.
        const bool restored = driveFrame(&recovery.waveform, MODE_GC16, 17, PAPERS3_BAND_NONE);
        if (!restored || update != Update::clean) return restored;
    }
    if (update == Update::clean) {
        prepareCleanReference();
        return driveFrame(&clean.waveform, MODE_GL16, 14, PAPERS3_BAND_NONE);
    }
    papers3_band_direction_t direction = PAPERS3_BAND_NONE;
    if (update == Update::bandsAscending) direction = PAPERS3_BAND_ORIENTATION_0;
    if (update == Update::bandsDescending) direction = PAPERS3_BAND_ORIENTATION_4;
    if (waveform == Waveform::lilygoGl16) {
        // This epdiy revision selects the first range whose lower bound is at
        // least the lookup temperature. Use 27 to select range 9 (27–30 °C).
        return driveFrame(ED047TC2.default_waveform, MODE_GL16, 27, direction);
    }
    return driveFrame(&text.waveform, MODE_GL16, 7, direction);
}
} // namespace papers3
