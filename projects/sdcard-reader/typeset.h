#pragma once

#include <cstdint>
#include <cstdio>
#include "font.h"

namespace typeset {

constexpr int kFontSizes[4] = {24, 30, 34, 38};
constexpr uint8_t kDefaultSizeIndex = 1;    // 30px
constexpr uint8_t kDefaultSpacingIndex = 1; // 1.75x

struct ReadingStyle {
    uint8_t sizeIndex = kDefaultSizeIndex;       // 0..3 -> 24 / 30 / 34 / 38 px
    uint8_t spacingIndex = kDefaultSpacingIndex; // 0: tight, 1: medium, 2: loose
    bool showHeader = false;

    int fontSize() const {
        return kFontSizes[sizeIndex < 4 ? sizeIndex : kDefaultSizeIndex];
    }
};

struct FontSet {
    const font::Pack *body30 = nullptr;
    const font::Pack *ui24 = nullptr;
    const font::Pack *custom = nullptr; // optional user font from /sd/systems/fonts
};

struct PageMetrics {
    int marginX;
    int marginTop;
    int marginBottom;
    int headerHeight;
    int fontSize;
    int cellHeight;
    int linePitch;
    int paraGap;
    int contentWidth;
};

struct DrawCallbacks {
    font::PlotFn plot = nullptr;
    void (*fillRect)(int x, int y, int w, int h, uint8_t gray8, void *ctx) = nullptr;
    void *ctx = nullptr;
};

// Compute page margins and vertical rhythm for the given screen dimensions and style.
PageMetrics computeMetrics(int width, int height, const ReadingStyle &style);

// Decode one UTF-8 codepoint from a FILE stream (with ungetc fallback on invalid sequences).
int readUtf8File(FILE *f);

// Typeset (and optionally paint) one page starting at startOffset in book.
// Returns:
//   > 0 : exact byte offset of the next page
//   == 0: reached EOF (no next page)
//   < 0 : I/O error
long layoutPage(FILE *book, long startOffset, int width, int height,
                const ReadingStyle &style, const FontSet &fonts,
                bool paint, const DrawCallbacks &draw);

// Typeset (and optionally paint) one page from an in-memory UTF-8 chapter buffer
// (used for EPUB chapters; supports '\x1e' explicit heading markers).
long layoutMemory(const char *data, size_t len, long startOffset, int width, int height,
                  const ReadingStyle &style, const FontSet &fonts,
                  bool paint, const DrawCallbacks &draw);

} // namespace typeset
