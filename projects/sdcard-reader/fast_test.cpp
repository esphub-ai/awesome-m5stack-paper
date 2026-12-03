#include "fast_test.h"

#include "papers3_refresh.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace fast_test {
namespace {
constexpr char tag[] = "fast_test";
constexpr int panelShort = 540, panelLong = 960;
constexpr size_t fbBytes = panelShort * panelLong / 2;
constexpr size_t frame1BitBytes = panelShort * panelLong / 8;

struct __attribute__((packed)) EpvHeader {
    char magic[4];      // "EPV1"
    uint16_t width;     // 540 or 960
    uint16_t height;    // 960 or 540
    uint16_t fps;       // target fps (1..30)
    uint16_t flags;     // 0 = 1-bit packed MSB-first (1=white, 0=black)
    uint32_t frames;    // total frame count
};

static_assert(sizeof(EpvHeader) == 16, "EPV1 header must be 16 bytes");

FILE *openVideo(EpvHeader &hdr) {
    static constexpr const char *paths[] = {
        "/sd/systems/video.epv", "/sd/video.epv", "/sd/debug/video.epv"
    };
    for (const char *p : paths) {
        FILE *f = std::fopen(p, "rb");
        if (!f) continue;
        if (std::fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
            std::memcmp(hdr.magic, "EPV1", 4) == 0 &&
            hdr.flags == 0 &&
            hdr.frames > 0 &&
            ((hdr.width == panelShort && hdr.height == panelLong) ||
             (hdr.width == panelLong && hdr.height == panelShort))) {
            ESP_LOGI(tag, "Playing EPV1 video %s (%ux%u @ %u fps, %lu frames)",
                     p, hdr.width, hdr.height, hdr.fps, static_cast<unsigned long>(hdr.frames));
            return f;
        }
        std::fclose(f);
    }
    return nullptr;
}

// Expand a 1-bit packed MSB-first frame (1=white, 0=black) into the rotated epdiy framebuffer.
void blit1BitFrame(const uint8_t *src, int imgW, int imgH,
                   EpdRotation rotation, int screenW, int screenH, uint8_t *paper) {
    EpdRotation blitRot = rotation;
    if (imgW != screenW || imgH != screenH) {
        blitRot = (imgW == panelShort) ? EPD_ROT_INVERTED_PORTRAIT : EPD_ROT_LANDSCAPE;
    }

    // Fast path: native EPD_ROT_LANDSCAPE (960x540) matches epdiy linear framebuffer directly!
    if (blitRot == EPD_ROT_LANDSCAPE && imgW == panelLong && imgH == panelShort) {
        for (size_t i = 0; i < frame1BitBytes; ++i) {
            const uint8_t b = src[i];
            uint8_t *dst = paper + i * 4;
            dst[0] = ((b & 0x80) ? 0x0f : 0x00) | ((b & 0x40) ? 0xf0 : 0x00);
            dst[1] = ((b & 0x20) ? 0x0f : 0x00) | ((b & 0x10) ? 0xf0 : 0x00);
            dst[2] = ((b & 0x08) ? 0x0f : 0x00) | ((b & 0x04) ? 0xf0 : 0x00);
            dst[3] = ((b & 0x02) ? 0x0f : 0x00) | ((b & 0x01) ? 0xf0 : 0x00);
        }
        return;
    }

    if (blitRot != rotation) epd_set_rotation(blitRot);
    const int rowBytes = imgW / 8;
    for (int y = 0; y < imgH; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * rowBytes;
        for (int bx = 0; bx < rowBytes; ++bx) {
            const uint8_t bits = row[bx];
            const int x0 = bx * 8;
            for (int bit = 0; bit < 8; ++bit) {
                const uint8_t color = (bits & (0x80 >> bit)) ? 0xf0 : 0x00;
                epd_draw_pixel(x0 + bit, y, color, paper);
            }
        }
    }
    if (blitRot != rotation) epd_set_rotation(rotation);
}

void drawProceduralFrame(uint8_t *paper, int width, int height, int frame, int totalFrames,
                         int lastMs, const panel::TextRenderer &text) {
    std::memset(paper, 0xff, fbBytes);
    const bool landscape = width > height;
    const int cx = width / 2;
    const int cy = landscape ? (height / 2 - 20) : (height / 2 - 40);
    const int r = landscape ? 130 : 160;

    // Rotating high-contrast clock/radar dial.
    epd_draw_circle(cx, cy, r, 0x00, paper);
    epd_draw_circle(cx, cy, r - 1, 0x00, paper);
    constexpr double pi = 3.14159265358979323846;
    const double angle = (frame * 2.0 * pi) / 24.0 - pi / 2.0;
    const int hx = cx + static_cast<int>(std::lround((r - 16) * std::cos(angle)));
    const int hy = cy + static_cast<int>(std::lround((r - 16) * std::sin(angle)));
    for (int dx = -1; dx <= 1; ++dx) {
        for (int dy = -1; dy <= 1; ++dy) {
            epd_draw_line(cx + dx, cy + dy, hx + dx, hy + dy, 0x00, paper);
        }
    }
    epd_fill_circle(cx, cy, 8, 0x00, paper);

    // Orbiting solid satellite dot.
    const double angle2 = -(frame * 2.0 * pi) / 18.0;
    const int bx = cx + static_cast<int>(std::lround((r - 36) * std::cos(angle2)));
    const int by = cy + static_cast<int>(std::lround((r - 36) * std::sin(angle2)));
    epd_fill_circle(bx, by, 18, 0x00, paper);

    // Bouncing progress bar near the bottom.
    const int barW = width - 80;
    const int barY = cy + r + (landscape ? 26 : 56);
    const int segW = barW / 5;
    const int phase = frame % 20;
    const int pos = phase <= 10 ? phase : (20 - phase);
    const int segX = 40 + ((barW - segW) * pos) / 10;
    epd_draw_rect({40, barY, barW, 28}, 0x00, paper);
    epd_fill_rect({segX, barY, segW, 28}, 0x00, paper);

    // Crisp monochrome HUD text at top and bottom.
    char hud[48];
    if (lastMs > 0) {
        const int fps10 = 10000 / std::max(1, lastMs);
        std::snprintf(hud, sizeof(hud), "%d/%d  %d ms  %d.%d FPS",
                      frame + 1, totalFrames, lastMs, fps10 / 10, fps10 % 10);
    } else {
        std::snprintf(hud, sizeof(hud), "%d/%d", frame + 1, totalFrames);
    }
    const int hw = text.measure(hud);
    text.draw(hud, std::max(24, (width - hw) / 2), 28);

    const std::string hint = "轻触停止";
    const int hintW = text.measure(hint);
    text.draw(hint, std::max(24, (width - hintW) / 2), height - 52);
}
}

Result run(uint8_t *paper, EpdRotation rotation, int width, int height,
           bool cardReady, TouchChecker isTouched, const panel::TextRenderer &text) {
    Result res{};
    EpvHeader hdr{};
    FILE *video = cardReady ? openVideo(hdr) : nullptr;
    res.isVideo = (video != nullptr);

    // Allocate temporary buffers for fast MODE_DU direct differential updates.
    auto *prevFb = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, fbBytes, MALLOC_CAP_SPIRAM));
    auto *diffFb = static_cast<uint8_t *>(heap_caps_aligned_alloc(16, fbBytes * 2, MALLOC_CAP_SPIRAM));
    auto *dirtyLines = static_cast<bool *>(std::malloc(panelShort * sizeof(bool)));
    auto *dirtyCols = static_cast<uint8_t *>(
        heap_caps_aligned_alloc(16, panelLong / 2, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    uint8_t *frameBuf = video
        ? static_cast<uint8_t *>(heap_caps_malloc(frame1BitBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT))
        : nullptr;

    if (!prevFb || !diffFb || !dirtyLines || !dirtyCols || (video && !frameBuf)) {
        ESP_LOGW(tag, "Unable to allocate fast-refresh test buffers");
        if (video) std::fclose(video);
        heap_caps_free(prevFb);
        heap_caps_free(diffFb);
        std::free(dirtyLines);
        heap_caps_free(dirtyCols);
        heap_caps_free(frameBuf);
        return res;
    }

    // Start from a clean white panel (also powers on the EPD rails).
    std::memset(paper, 0xff, fbBytes);
    std::memset(prevFb, 0xff, fbBytes);
    papers3::refresh(papers3::Update::clean);
    epd_set_lcd_pixel_clock_MHz(24);

    const uint32_t totalFrames = video ? hdr.frames : 60u;
    const int targetFrameUs = (video && hdr.fps > 0) ? (1000000 / hdr.fps) : 0;

    int64_t totalDrawUs = 0;
    int minMs = 999999, maxMs = 0, lastMs = 0;
    int played = 0;
    const int64_t wallStart = esp_timer_get_time();

    for (uint32_t f = 0; f < totalFrames; ++f) {
        if (f > 0 && isTouched && isTouched()) break;

        const int64_t frameStart = esp_timer_get_time();
        if (video) {
            if (std::fread(frameBuf, 1, frame1BitBytes, video) != frame1BitBytes) break;
            blit1BitFrame(frameBuf, hdr.width, hdr.height, rotation, width, height, paper);
        } else {
            drawProceduralFrame(paper, width, height, static_cast<int>(f),
                                static_cast<int>(totalFrames), lastMs, text);
        }

        const int64_t t0 = esp_timer_get_time();
        const EpdRect dirty = epd_difference_image(paper, prevFb, diffFb, dirtyLines, dirtyCols);
        if (dirty.width > 0 && dirty.height > 0) {
            epd_draw_base(epd_full_screen(), diffFb, epd_full_screen(),
                          static_cast<EpdDrawMode>(MODE_DU | MODE_PACKING_1PPB_DIFFERENCE),
                          30, dirtyLines, dirtyCols, EPD_BUILTIN_WAVEFORM);
        }
        const int64_t dtUs = esp_timer_get_time() - t0;
        std::memcpy(prevFb, paper, fbBytes);

        lastMs = static_cast<int>(dtUs / 1000);
        totalDrawUs += dtUs;
        minMs = std::min(minMs, lastMs);
        maxMs = std::max(maxMs, lastMs);
        ++played;

        if (targetFrameUs > 0) {
            const int64_t elapsed = esp_timer_get_time() - frameStart;
            if (elapsed < targetFrameUs) {
                vTaskDelay(pdMS_TO_TICKS(static_cast<uint32_t>((targetFrameUs - elapsed) / 1000)));
            }
        }
        vTaskDelay(1);
    }

    const int64_t wallUs = std::max<int64_t>(1, esp_timer_get_time() - wallStart);

    if (video) std::fclose(video);
    heap_caps_free(prevFb);
    heap_caps_free(diffFb);
    std::free(dirtyLines);
    heap_caps_free(dirtyCols);
    heap_caps_free(frameBuf);

    if (played > 0) {
        res.frames = played;
        res.avgMs = static_cast<int>((totalDrawUs / played) / 1000);
        res.minMs = minMs;
        res.maxMs = maxMs;
        res.fpsTenths = static_cast<int>((static_cast<int64_t>(played) * 10000000LL) / wallUs);
        res.ready = true;
        ESP_LOGI(tag, "Fast %s test: %d frames, draw avg=%dms (%d..%d), %d.%d FPS",
                 res.isVideo ? "video" : "anim", res.frames, res.avgMs,
                 res.minMs, res.maxMs, res.fpsTenths / 10, res.fpsTenths % 10);
    }

    // Re-sync papers3_refresh internal back_fb cleanly after direct epdiy DU updates.
    std::memset(paper, 0xff, fbBytes);
    papers3::refresh(papers3::Update::clean);
    return res;
}
}
