#include "font.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace font {
namespace {

constexpr size_t rfntHeaderBytes = 16;
constexpr size_t rfntRecordBytes = 12;
constexpr size_t legacyStride = 363;
constexpr uint8_t legacyReadingLut[16] = {0, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 9, 15, 15, 15, 15};

inline uint16_t readU16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t readU32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

constexpr int maxDecodeDim = 64;
// Single-threaded render buffer kept off the FreeRTOS task stack (4 KB).
uint8_t s_decodeBitmap[maxDecodeDim * maxDecodeDim];

// Decode a glyph's tight bitmap into out[width * height] with values 0..15.
void decodeBitmap(const Glyph &g, bool applyLegacyLut, uint8_t *out) {
    const int total = static_cast<int>(g.width) * static_cast<int>(g.height);
    if (total <= 0) return;

    if (!g.compressed) {
        // Legacy uncompressed 24x30 packed 4bpp glyph.
        for (int j = 0; j < g.height; ++j) {
            for (int i = 0; i < g.width; ++i) {
                const uint8_t packed = g.data[j * 12 + (i >> 1)];
                uint8_t lvl = (i & 1) ? (packed & 0x0f) : (packed >> 4);
                if (applyLegacyLut) lvl = legacyReadingLut[lvl];
                out[j * g.width + i] = lvl;
            }
        }
        return;
    }

    // RFNT v2 MSB-first prefix bitstream:
    //   0      -> 15 (white)
    //   10     -> 0  (black)
    //   11vvvv -> vvvv (4-bit gray)
    const uint8_t *src = g.data;
    const size_t maxBits = g.dataBytes ? g.dataBytes * 8 : SIZE_MAX;
    size_t bitPos = 0;
    auto nextBit = [&]() -> uint8_t {
        if (bitPos >= maxBits) return 0;
        const uint8_t b = (src[bitPos >> 3] >> (7 - (bitPos & 7))) & 1u;
        ++bitPos;
        return b;
    };

    for (int idx = 0; idx < total; ++idx) {
        if (nextBit() == 0) {
            out[idx] = 15;
        } else if (nextBit() == 0) {
            out[idx] = 0;
        } else {
            const uint8_t v = static_cast<uint8_t>((nextBit() << 3) | (nextBit() << 2) |
                                                   (nextBit() << 1) | nextBit());
            out[idx] = v;
        }
    }
}

inline float sampleClamped(const uint8_t *buf, int w, int h, int x, int y) {
    if (x < 0 || x >= w || y < 0 || y >= h) return 15.0f;
    return static_cast<float>(buf[y * w + x]);
}

inline float cubic1d(float p0, float p1, float p2, float p3, float t) {
    const float a = -0.5f * p0 + 1.5f * p1 - 1.5f * p2 + 0.5f * p3;
    const float b = p0 - 2.5f * p1 + 2.0f * p2 - 0.5f * p3;
    const float c = -0.5f * p0 + 0.5f * p2;
    return ((a * t + b) * t + c) * t + p1;
}

float sampleBicubic(const uint8_t *buf, int w, int h, float fx, float fy) {
    const int ix = static_cast<int>(std::floor(fx));
    const int iy = static_cast<int>(std::floor(fy));
    const float tx = fx - static_cast<float>(ix);
    const float ty = fy - static_cast<float>(iy);
    float rows[4];
    for (int j = 0; j < 4; ++j) {
        const int y = iy - 1 + j;
        rows[j] = cubic1d(sampleClamped(buf, w, h, ix - 1, y),
                          sampleClamped(buf, w, h, ix, y),
                          sampleClamped(buf, w, h, ix + 1, y),
                          sampleClamped(buf, w, h, ix + 2, y), tx);
    }
    return cubic1d(rows[0], rows[1], rows[2], rows[3], ty);
}

} // namespace

bool initPack(const uint8_t *bytes, size_t size, Pack &out) {
    if (!bytes) return false;
    if (size > 0 && !validateBuffer(bytes, size)) return false;

    if (bytes[0] == 'R' && bytes[1] == 'F' && bytes[2] == 'N' && bytes[3] == 'T') {
        const uint16_t ver = readU16(bytes + 4);
        if (ver != 2) return false;
        out.bytes = bytes;
        out.size = size;
        out.nominalSize = readU16(bytes + 6);
        out.lineHeight = readU16(bytes + 8);
        out.baseline = readU16(bytes + 10);
        out.count = readU32(bytes + 12);
        out.compressed = true;
        return out.count > 0 && out.nominalSize > 0;
    }

    // Legacy uncompressed 24x30 format.
    out.bytes = bytes;
    out.size = size;
    out.nominalSize = 24;
    out.lineHeight = 30;
    out.baseline = 23;
    out.count = readU32(bytes);
    out.compressed = false;
    return out.count > 0 && out.count <= 65536;
}

bool validateBuffer(const uint8_t *bytes, size_t size) {
    if (!bytes || size < 16) return false;

    if (bytes[0] == 'R' && bytes[1] == 'F' && bytes[2] == 'N' && bytes[3] == 'T') {
        const uint16_t ver = readU16(bytes + 4);
        const uint16_t nom = readU16(bytes + 6);
        const uint16_t lh = readU16(bytes + 8);
        const uint32_t count = readU32(bytes + 12);
        if (ver != 2 || nom < 8 || nom > 64 || lh < nom || lh > 96 ||
            count == 0 || count > 65536) {
            return false;
        }
        const size_t tableEnd = rfntHeaderBytes + static_cast<size_t>(count) * rfntRecordBytes;
        if (tableEnd > size) return false;
        const uint8_t *last = bytes + rfntHeaderBytes + static_cast<size_t>(count - 1) * rfntRecordBytes;
        const uint32_t lastOff = readU32(last + 8);
        if (lastOff < tableEnd || lastOff > size) return false;
        return true;
    }

    // Legacy uncompressed 24x30 format.
    const uint32_t count = readU32(bytes);
    if (count == 0 || count > 32768) return false;
    return 4 + static_cast<size_t>(count) * legacyStride == size;
}

bool lookup(const Pack &pack, unsigned codepoint, Glyph &out) {
    if (!pack.bytes || pack.count == 0 || codepoint > 0xffff) return false;

    if (pack.compressed) {
        const uint8_t *base = pack.bytes + rfntHeaderBytes;
        uint32_t lo = 0, hi = pack.count;
        while (lo < hi) {
            const uint32_t mid = lo + (hi - lo) / 2;
            const uint8_t *rec = base + static_cast<size_t>(mid) * rfntRecordBytes;
            if (readU16(rec) < codepoint) lo = mid + 1;
            else hi = mid;
        }
        if (lo >= pack.count) return false;
        const uint8_t *rec = base + static_cast<size_t>(lo) * rfntRecordBytes;
        if (readU16(rec) != codepoint) return false;

        out.codepoint = static_cast<uint16_t>(codepoint);
        out.advance = rec[2];
        out.width = rec[3];
        out.height = rec[4];
        out.xOffset = static_cast<int8_t>(rec[5]);
        out.yOffset = static_cast<int8_t>(rec[6]);
        out.nominalSize = pack.nominalSize;
        out.lineHeight = pack.lineHeight;
        out.baseline = pack.baseline;
        const uint32_t offset = readU32(rec + 8);
        if (pack.size > 0 && offset >= pack.size) return false;
        out.compressed = true;
        out.data = pack.bytes + offset;
        out.dataBytes = pack.size > 0 ? (pack.size - offset) : 0;
        return true;
    }

    // Legacy format.
    const uint8_t *base = pack.bytes + 4;
    uint32_t lo = 0, hi = pack.count;
    while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        const uint8_t *rec = base + static_cast<size_t>(mid) * legacyStride;
        if (readU16(rec) < codepoint) lo = mid + 1;
        else hi = mid;
    }
    if (lo >= pack.count) return false;
    const uint8_t *rec = base + static_cast<size_t>(lo) * legacyStride;
    if (readU16(rec) != codepoint) return false;

    out.codepoint = static_cast<uint16_t>(codepoint);
    out.advance = rec[2];
    out.width = 24;
    out.height = 30;
    out.xOffset = 0;
    out.yOffset = 0;
    out.nominalSize = 24;
    out.lineHeight = 30;
    out.baseline = 23;
    out.compressed = false;
    out.data = rec + 3;
    out.dataBytes = legacyStride - 3;
    return true;
}

int scaledAdvance(const Glyph &g, int targetSize) {
    if (targetSize <= 0 || targetSize == static_cast<int>(g.nominalSize)) {
        return g.advance;
    }
    return std::max(1, (static_cast<int>(g.advance) * targetSize + g.nominalSize / 2) /
                           static_cast<int>(g.nominalSize));
}

void draw1x(const Glyph &g, int penX, int cellY, bool applyLegacyLut,
            PlotFn plot, void *ctx) {
    if (!g.data || g.width == 0 || g.height == 0) return;

    const int ox = penX + g.xOffset;
    const int oy = cellY + g.yOffset;

    if (!g.compressed) {
        for (int j = 0; j < g.height; ++j) {
            for (int i = 0; i < g.width; ++i) {
                const uint8_t packed = g.data[j * 12 + (i >> 1)];
                uint8_t lvl = (i & 1) ? (packed & 0x0f) : (packed >> 4);
                if (applyLegacyLut) lvl = legacyReadingLut[lvl];
                if (lvl < 15) plot(ox + i, oy + j, lvl, ctx);
            }
        }
        return;
    }

    const uint8_t *src = g.data;
    const size_t maxBits = g.dataBytes ? g.dataBytes * 8 : SIZE_MAX;
    size_t bitPos = 0;
    auto nextBit = [&]() -> uint8_t {
        if (bitPos >= maxBits) return 0;
        const uint8_t b = (src[bitPos >> 3] >> (7 - (bitPos & 7))) & 1u;
        ++bitPos;
        return b;
    };

    for (int j = 0; j < g.height; ++j) {
        for (int i = 0; i < g.width; ++i) {
            if (nextBit() == 0) continue;
            uint8_t lvl = 0;
            if (nextBit() != 0) {
                lvl = static_cast<uint8_t>((nextBit() << 3) | (nextBit() << 2) |
                                           (nextBit() << 1) | nextBit());
            }
            if (lvl < 15) plot(ox + i, oy + j, lvl, ctx);
        }
    }
}

void drawScaled(const Glyph &g, int penX, int cellY, int targetSize, bool applyLegacyLut,
                PlotFn plot, void *ctx) {
    if (!g.data || g.width == 0 || g.height == 0) return;
    if (targetSize <= 0 || targetSize == static_cast<int>(g.nominalSize)) {
        draw1x(g, penX, cellY, applyLegacyLut, plot, ctx);
        return;
    }
    if (g.width > maxDecodeDim || g.height > maxDecodeDim) return;

    decodeBitmap(g, applyLegacyLut, s_decodeBitmap);

    const float scale = static_cast<float>(targetSize) / static_cast<float>(g.nominalSize);
    const int dstW = std::max(1, static_cast<int>(std::ceil(g.width * scale)));
    const int dstH = std::max(1, static_cast<int>(std::ceil(g.height * scale)));
    const int ox = penX + static_cast<int>(std::lround(g.xOffset * scale));
    const int oy = cellY + static_cast<int>(std::lround(g.yOffset * scale));

    const bool upscaling = targetSize > static_cast<int>(g.nominalSize);
    constexpr float edgeLo = 3.2f, edgeHi = 10.6f;

    for (int dy = 0; dy < dstH; ++dy) {
        const float fy = (dy + 0.5f) / scale - 0.5f;
        for (int dx = 0; dx < dstW; ++dx) {
            const float fx = (dx + 0.5f) / scale - 0.5f;
            const float raw = sampleBicubic(s_decodeBitmap, g.width, g.height, fx, fy);
            int level = 15;
            if (upscaling) {
                const float t = std::clamp((raw - edgeLo) / (edgeHi - edgeLo), 0.0f, 1.0f);
                const float sharp = t * t * (3.0f - 2.0f * t) * 15.0f;
                level = std::clamp(static_cast<int>(std::lround(sharp)), 0, 15);
                level = legacyReadingLut[level];
            } else {
                const int q = std::clamp(static_cast<int>(std::lround(raw)), 0, 15);
                level = legacyReadingLut[q];
            }
            if (level < 15) plot(ox + dx, oy + dy, static_cast<uint8_t>(level), ctx);
        }
    }
}

void drawScaledCentered(const Glyph &g, int boxX, int boxY, int boxW, int boxH,
                        int scalePct, PlotFn plot, void *ctx) {
    if (!g.data || g.width == 0 || g.height == 0 ||
        g.width > maxDecodeDim || g.height > maxDecodeDim) {
        return;
    }

    decodeBitmap(g, false, s_decodeBitmap);

    int minX = g.width, maxX = -1, minY = g.height, maxY = -1;
    for (int j = 0; j < g.height; ++j) {
        for (int i = 0; i < g.width; ++i) {
            if (s_decodeBitmap[j * g.width + i] < 14) {
                minX = std::min(minX, i);
                maxX = std::max(maxX, i);
                minY = std::min(minY, j);
                maxY = std::max(maxY, j);
            }
        }
    }
    if (maxX < minX) return;

    const int srcW = maxX - minX + 1;
    const int srcH = maxY - minY + 1;
    const int dstW = std::max(1, (srcW * scalePct) / 100);
    const int dstH = std::max(1, (srcH * scalePct) / 100);
    const int ox = boxX + (boxW - dstW) / 2;
    const int oy = boxY + (boxH - dstH) / 2;

    constexpr float edgeLo = 5.2f, edgeHi = 9.8f;
    for (int dy = 0; dy < dstH; ++dy) {
        const float fy = static_cast<float>(minY) + ((dy + 0.5f) * 100.0f) / scalePct - 0.5f;
        for (int dx = 0; dx < dstW; ++dx) {
            const float fx = static_cast<float>(minX) + ((dx + 0.5f) * 100.0f) / scalePct - 0.5f;
            const float raw = sampleBicubic(s_decodeBitmap, g.width, g.height, fx, fy);
            const float t = std::clamp((raw - edgeLo) / (edgeHi - edgeLo), 0.0f, 1.0f);
            const float sharp = t * t * (3.0f - 2.0f * t) * 15.0f;
            const int level = std::clamp(static_cast<int>(std::lround(sharp)), 0, 15);
            if (level < 15) plot(ox + dx, oy + dy, static_cast<uint8_t>(level), ctx);
        }
    }
}

} // namespace font
