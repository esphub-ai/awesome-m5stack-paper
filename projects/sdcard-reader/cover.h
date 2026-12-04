#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include "epdiy.h"

namespace epub {
class Book;
}

namespace cover {

struct Thumbnail {
    uint16_t width = 0;
    uint16_t height = 0;
    std::string title;
    const uint8_t *pixels4bpp = nullptr; // packed 2 pixels/byte in PSRAM (high nibble = left pixel)
    size_t pixelBytes = 0;
    bool hasImage() const {
        return width > 0 && height > 0 && pixels4bpp != nullptr &&
               pixelBytes >= (static_cast<size_t>(width) * height + 1) / 2;
    }
};

// Fast header-only check whether /sd/systems/data/<hash>.cov already matches (fileSize, fileMtime).
bool hasValidDiskCache(const std::string &epubPath, int64_t fileSize, int64_t fileMtime);

// Decode cover & title from an already-open EPUB book and write /sd/systems/data/<hash>.cov.
bool buildDiskCacheFromBook(const std::string &epubPath, int64_t fileSize, int64_t fileMtime,
                            const epub::Book &book);

// Write an empty negative cover cache marker so unreadable EPUBs are not re-parsed on every boot.
void writeNegativeDiskCache(const std::string &epubPath, int64_t fileSize, int64_t fileMtime);

// Return a cached EPUB cover & title (from PSRAM cache, /sd/systems/data/<hash>.cov,
// or freshly extracted, decoded, and cached on first encounter). Returns nullptr if
// EPUB metadata cannot be opened. Pointer remains valid until clearCache() or the
// next loadOrBuildEpubCover() call.
const Thumbnail *loadOrBuildEpubCover(const std::string &epubPath, int64_t fileSize,
                                      int64_t fileMtime);

// Free all in-memory PSRAM cover thumbnails (call when unmounting the SD card).
void clearCache();

// Blit a 4bpp cover thumbnail into the target rectangle (x, y, w, h) on the EPD framebuffer.
void drawThumbnail(uint8_t *paper, int dstX, int dstY, int dstW, int dstH,
                   const Thumbnail &thumb);

} // namespace cover
