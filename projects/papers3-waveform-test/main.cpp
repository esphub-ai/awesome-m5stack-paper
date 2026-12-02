#include <M5GFX.h>
#include "eh_agent.h"
#include "epdiy.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lgfx/v1/touch/Touch_GT911.hpp"
#include "papers3_refresh.h"

#include <cstdio>
#include <cstring>

namespace {
constexpr int width = 540;
constexpr int height = 960;
constexpr int steps = 9;
constexpr char tag[] = "waveform_test";
struct Strategy {
    char id;
    papers3::Waveform waveform;
    papers3::BandTiming timing;
};
constexpr Strategy baseline{'A', papers3::Waveform::balanced, papers3::BandTiming::staggered};
constexpr Strategy whitePulse{'C', papers3::Waveform::balancedWithoutExtraWhite, papers3::BandTiming::staggered};
constexpr Strategy pairedBands{'D', papers3::Waveform::balanced, papers3::BandTiming::paired};
constexpr Strategy combined{'E', papers3::Waveform::balancedWithoutExtraWhite, papers3::BandTiming::paired};
constexpr Strategy order[] = {baseline, whitePulse, pairedBands, combined,
                              combined, pairedBands, whitePulse, baseline};
constexpr int rounds = sizeof(order) / sizeof(order[0]);
extern const uint8_t font[] asm("_binary_glyphs_bin_start");
uint8_t *paper;
lgfx::Touch_GT911 touchPanel;

void pause(unsigned ms) {
    vTaskDelay(pdMS_TO_TICKS(ms));
}

void white() {
    std::memset(paper, 0xff, width * height / 2);
}

void box(int x, int y, int w, int h, uint8_t gray) {
    epd_fill_rect({x, y, w, h}, gray << 4, paper);
}

void label(int x, int y, const char *text) {
    // The reader font stores sorted code points and 24×30 packed glyphs.
    constexpr size_t stride = 363;
    unsigned count = font[0] | (font[1] << 8);
    for (const char *c = text; *c; ++c) {
        unsigned low = 0;
        unsigned high = count;
        while (low < high) {
            unsigned mid = (low + high) / 2;
            const uint8_t *g = font + 4 + mid * stride;
            unsigned code = g[0] | (g[1] << 8);
            if (code < static_cast<unsigned char>(*c)) low = mid + 1;
            else high = mid;
        }
        if (low == count) continue;
        const uint8_t *g = font + 4 + low * stride;
        if ((g[0] | (g[1] << 8)) != static_cast<unsigned char>(*c)) continue;
        if (x + 24 > width) return;
        for (int dy = 0; dy < 30; ++dy) {
            for (int dx = 0; dx < 24; ++dx) {
                uint8_t packed = g[3 + dy * 12 + dx / 2];
                uint8_t gray = (dx % 2 ? packed & 15 : packed >> 4);
                if (gray < 15) epd_draw_pixel(x + dx, y + dy, gray << 4, paper);
            }
        }
        x += g[2];
    }
}

void frame(int round, int step, char strategy) {
    white();
    char header[32];
    std::snprintf(header, sizeof(header), "ROUND %d/%d  %c   %02d/09", round, rounds, strategy, step);
    label(24, 24, header);

    const bool odd = step % 2;
    // Opposing blocks expose both transition directions on every update.
    box(24, 115, 224, 144, odd ? 15 : 0);
    box(292, 115, 224, 144, odd ? 0 : 15);
    // Fine strokes disappear and reappear at different positions.
    for (int x = odd ? 36 : 28; x < 500; x += 16) box(x, 310, 3, 84, 0);
    for (int i = 0; i < 6; ++i) {
        label(24, 436 + 38 * i, odd ? "A fine line leaves a trace." : "Quiet words on a white page.");
    }
    // Static ramp above a changing ramp. Their midpoint stays visibly gray.
    for (int gray = 0; gray < 15; ++gray) {
        box(30 + gray * 32, 721, 30, 53, gray);
        box(30 + gray * 32, 799, 30, 53, odd ? 14 - gray : gray);
    }
    // Toggle edge marks so the driver scans the static ramp even when its
    // pixels are unchanged. Its dirty-row and dirty-column masks are separate.
    box(4, 721, 4, 53, odd ? 0 : 15);
    box(30, 904, 478, 4, odd ? 0 : 15);
}

void waitForTap() {
    lgfx::touch_point_t touch{};
    while (touchPanel.getTouchRaw(&touch, 1) <= 0) pause(20);
    while (touchPanel.getTouchRaw(&touch, 1) > 0) pause(20);
}

bool runComparison() {
    for (int round = 1; round <= rounds; ++round) {
        const auto strategy = order[round - 1];
        white();
        if (!papers3::refresh(papers3::Update::clean)) return false;
        frame(round, 0, strategy.id);
        if (!papers3::refresh(papers3::Update::clean)) return false;
        pause(3000);
        for (int step = 1; step <= steps; ++step) {
            frame(round, step, strategy.id);
            const int64_t start = esp_timer_get_time();
            if (!papers3::refresh(papers3::Update::bandsAscending, strategy.waveform, strategy.timing)) return false;
            ESP_LOGI(tag, "round=%d waveform=%c step=%d duration_us=%lld", round,
                     strategy.id, step, static_cast<long long>(esp_timer_get_time() - start));
            pause(step == steps ? 3000 : 1300);
        }
    }
    return true;
}
}

extern "C" void app_main() {
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    paper = papers3::initDisplay();
    auto config = touchPanel.config();
    config.pin_sda = 41;
    config.pin_scl = 42;
    config.pin_int = 48;
    config.i2c_port = 1;
    config.freq = 400000;
    touchPanel.config(config);
    ESP_ERROR_CHECK(touchPanel.init() ? ESP_OK : ESP_FAIL);

    white();
    label(24, 90, "PaperS3 Waveform Test");
    label(24, 158, "A  Balanced");
    label(24, 198, "C  No extra white pulse");
    label(24, 238, "D  Paired bands");
    label(24, 278, "E  Both changes");
    label(24, 370, "Start recording, then tap.");
    if (!papers3::refresh(papers3::Update::clean)) ESP_LOGE(tag, "Start screen failed");
    for (;;) {
        papers3::releasePower();
        waitForTap();
        pause(2000);
        const bool ok = runComparison();
        white();
        label(24, 90, ok ? "COMPLETE" : "DISPLAY ERROR");
        label(24, 158, "Tap to run again.");
        if (!papers3::refresh(papers3::Update::clean)) ESP_LOGE(tag, "Result screen failed");
    }
}
