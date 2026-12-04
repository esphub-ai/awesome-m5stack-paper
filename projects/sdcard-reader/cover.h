#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "epdiy.h"

namespace cover {

struct Thumbnail {
    uint16_t width = 0;
    uint16_t height = 0;
    std::string title;
    std::vector<uint8_t> pixels4bpp; // packed 2 pixels/byte (high nibble = left pixel)
    bool hasImage() const { return width > 0 && height > 0 && !pixels4bpp.empty(); }
};

// Load a cached EPUB cover & title from /sd/systems/data/<hash>.cov, or extract, decode,
// downsample, and cache it on first encounter. Returns true if metadata/cache is valid.
bool loadOrBuildEpubCover(const std::string &epubPath, int64_t fileSize, int64_t fileMtime,
                          Thumbnail &out);

// Blit a 4bpp cover thumbnail into the target rectangle (x, y, w, h) on the EPD framebuffer.
void drawThumbnail(uint8_t *paper, int dstX, int dstY, int dstW, int dstH,
                   const Thumbnail &thumb);

} // namespace cover
