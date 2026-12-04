#pragma once

#include <cstddef>
#include <cstdint>

namespace font {

struct Glyph {
    uint16_t codepoint;
    uint8_t advance;
    uint8_t width;
    uint8_t height;
    int8_t xOffset;
    int8_t yOffset;
    uint16_t nominalSize;
    uint16_t lineHeight;
    uint16_t baseline;
    bool compressed;
    const uint8_t *data;
    size_t dataBytes;
};

struct Pack {
    const uint8_t *bytes = nullptr;
    size_t size = 0;
    uint16_t nominalSize = 24;
    uint16_t lineHeight = 30;
    uint16_t baseline = 23;
    uint32_t count = 0;
    bool compressed = false;
};

// Pixel callback: gray4 is 0 (black) .. 14 (lightest visible gray); 15 (white) is skipped.
using PlotFn = void (*)(int x, int y, uint8_t gray4, void *ctx);

// Parse an embedded or loaded font pack (supports both RFNT v2 compressed packs and
// legacy uncompressed 24x30 packs). Pass size=0 when reading trusted embedded symbols.
bool initPack(const uint8_t *bytes, size_t size, Pack &out);

// Validate an untrusted custom font file buffer of known byte length.
bool validateBuffer(const uint8_t *bytes, size_t size);

// Look up a BMP codepoint inside a single pack. Returns false if not present.
bool lookup(const Pack &pack, unsigned codepoint, Glyph &out);

// Draw a glyph at native 1:1 resolution with cell top-left at (penX, cellY).
// applyLegacyLut applies the e-ink contrast curve when drawing legacy uncompressed glyphs.
void draw1x(const Glyph &g, int penX, int cellY, bool applyLegacyLut,
            PlotFn plot, void *ctx);

// Draw a glyph scaled so its nominal size becomes targetSize (using Catmull-Rom bicubic
// resampling + smoothstep edge sharpening for upscaling, and clean bicubic for downscaling).
void drawScaled(const Glyph &g, int penX, int cellY, int targetSize, bool applyLegacyLut,
                PlotFn plot, void *ctx);

// Draw a glyph scaled by scalePct (e.g. 240 or 300) and optically centered inside a box.
void drawScaledCentered(const Glyph &g, int boxX, int boxY, int boxW, int boxH,
                        int scalePct, PlotFn plot, void *ctx);

// Compute scaled integer advance width for targetSize.
int scaledAdvance(const Glyph &g, int targetSize);

} // namespace font
