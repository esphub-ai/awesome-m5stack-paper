#include "cover.h"
#include "epub.h"
#include "storage.h"

#include <M5GFX.h>
#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstring>
#include <vector>
#include "esp_heap_caps.h"
#include "esp_log.h"

namespace cover {
namespace {

constexpr char tag[] = "cover";
constexpr uint16_t kThumbW = 120;
constexpr uint16_t kThumbH = 166;
constexpr int kMaxSrcW = 1200;
constexpr int kMaxSrcH = 1800;
constexpr size_t kMaxCoverBytes = 2 * 1024 * 1024;
constexpr size_t kMaxMemEntries = 48;

struct MemEntry {
    bool used = false;
    bool valid = false;
    std::string path;
    int64_t size = 0;
    int64_t mtime = 0;
    uint32_t lastUse = 0;
    Thumbnail thumb{};
    uint8_t *ownedPixels = nullptr;
};

std::vector<MemEntry> memCache;
uint32_t memUseClock = 0;

void ensureMemCache() {
    if (memCache.size() < kMaxMemEntries) {
        memCache.resize(kMaxMemEntries);
    }
}

void resetEntry(MemEntry &e) {
    if (e.ownedPixels) {
        heap_caps_free(e.ownedPixels);
        e.ownedPixels = nullptr;
    }
    std::string().swap(e.path);
    std::string().swap(e.thumb.title);
    e.thumb = Thumbnail{};
    e.used = false;
    e.valid = false;
    e.size = 0;
    e.mtime = 0;
    e.lastUse = 0;
}

uint8_t *allocPsram(size_t bytes) {
    if (bytes == 0) return nullptr;
    auto *p = static_cast<uint8_t *>(
        heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!p) {
        ESP_LOGW(tag, "Out of PSRAM allocating %lu-byte cover thumbnail",
                 static_cast<unsigned long>(bytes));
    }
    return p;
}

enum class ImgFmt { png, jpg, bmp };

inline uint16_t readBE16(const uint8_t *p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]);
}

inline uint32_t readBE32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           p[3];
}

inline uint32_t readLE32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool probePng(const uint8_t *data, size_t size, int &w, int &h) {
    static constexpr uint8_t sig[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    if (size < 24 || std::memcmp(data, sig, 8) != 0) return false;
    if (readBE32(data + 8) != 13 || std::memcmp(data + 12, "IHDR", 4) != 0) return false;
    const uint32_t pw = readBE32(data + 16);
    const uint32_t ph = readBE32(data + 20);
    if (pw == 0 || ph == 0 || pw > kMaxSrcW || ph > kMaxSrcH) return false;
    w = static_cast<int>(pw);
    h = static_cast<int>(ph);
    return true;
}

bool probeBmp(const uint8_t *data, size_t size, int &w, int &h) {
    if (size < 54 || data[0] != 'B' || data[1] != 'M') return false;
    if (readLE32(data + 14) < 40) return false;
    const int32_t bw = static_cast<int32_t>(readLE32(data + 18));
    const int32_t bh = static_cast<int32_t>(readLE32(data + 22));
    const uint32_t comp = readLE32(data + 30);
    if (comp > 3 || bw <= 0 || bh == 0 || bh == INT32_MIN) return false;
    const int32_t ah = bh < 0 ? -bh : bh;
    if (bw > kMaxSrcW || ah > kMaxSrcH) return false;
    w = bw;
    h = ah;
    return true;
}

bool probeJpg(const uint8_t *data, size_t size, int &w, int &h) {
    if (size < 11 || data[0] != 0xff || data[1] != 0xd8) return false;
    size_t pos = 2;
    while (pos < size) {
        if (data[pos] != 0xff) return false;
        while (pos < size && data[pos] == 0xff) ++pos;
        if (pos >= size) return false;
        const uint8_t marker = data[pos++];
        if (marker == 0xd9 || marker == 0xda) return false;
        if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd7)) continue;
        if (pos + 2 > size) return false;
        const uint16_t segLen = readBE16(data + pos);
        if (segLen < 2 || pos + segLen > size) return false;
        if (marker == 0xc0 || marker == 0xc1) {
            if (segLen < 7) return false;
            h = static_cast<int>(readBE16(data + pos + 3));
            w = static_cast<int>(readBE16(data + pos + 5));
            return w > 0 && h > 0 && w <= kMaxSrcW && h <= kMaxSrcH;
        }
        if (marker == 0xc2) return false; // Progressive JPEG not supported by TJpgD.
        pos += segLen;
    }
    return false;
}

bool decodeToThumb(const std::vector<uint8_t> &raw, Thumbnail &out, uint8_t *&ownedPixels) {
    if (raw.size() < 24 || raw.size() > kMaxCoverBytes) return false;

    ImgFmt fmt;
    int srcW = 0, srcH = 0;
    if (probePng(raw.data(), raw.size(), srcW, srcH)) fmt = ImgFmt::png;
    else if (probeJpg(raw.data(), raw.size(), srcW, srcH)) fmt = ImgFmt::jpg;
    else if (probeBmp(raw.data(), raw.size(), srcW, srcH)) fmt = ImgFmt::bmp;
    else return false;

    lgfx::LGFX_Sprite sprite;
    sprite.setPsram(true);
    sprite.setColorDepth(lgfx::grayscale_8bit);
    if (!sprite.createSprite(srcW, srcH)) return false;
    std::memset(sprite.getBuffer(), 0xff, static_cast<size_t>(srcW) * srcH);

    bool ok = false;
    switch (fmt) {
    case ImgFmt::png: ok = sprite.drawPng(raw.data(), static_cast<uint32_t>(raw.size()), 0, 0); break;
    case ImgFmt::jpg: ok = sprite.drawJpg(raw.data(), static_cast<uint32_t>(raw.size()), 0, 0); break;
    case ImgFmt::bmp: ok = sprite.drawBmp(raw.data(), static_cast<uint32_t>(raw.size()), 0, 0); break;
    }
    if (!ok) {
        sprite.deleteSprite();
        sprite.releasePngMemory();
        return false;
    }

    const auto *src = static_cast<const uint8_t *>(sprite.getBuffer());

    // Aspect-fill crop from source into kThumbW x kThumbH using box-area averaging.
    int cropX = 0, cropY = 0, cropW = srcW, cropH = srcH;
    if (static_cast<int64_t>(srcW) * kThumbH > static_cast<int64_t>(srcH) * kThumbW) {
        cropW = static_cast<int>((static_cast<int64_t>(srcH) * kThumbW) / kThumbH);
        cropX = (srcW - cropW) / 2;
    } else {
        cropH = static_cast<int>((static_cast<int64_t>(srcW) * kThumbH) / kThumbW);
        cropY = (srcH - cropH) / 2;
    }
    cropW = std::max(1, cropW);
    cropH = std::max(1, cropH);

    const size_t packedBytes = (static_cast<size_t>(kThumbW) * kThumbH + 1) / 2;
    uint8_t *dst = allocPsram(packedBytes);
    if (!dst) {
        sprite.deleteSprite();
        sprite.releasePngMemory();
        return false;
    }
    std::memset(dst, 0xff, packedBytes);

    for (int dy = 0; dy < kThumbH; ++dy) {
        const int sy0 = cropY + (dy * cropH) / kThumbH;
        const int sy1 = std::min(srcH, std::max(sy0 + 1, cropY + ((dy + 1) * cropH) / kThumbH));
        for (int dx = 0; dx < kThumbW; ++dx) {
            const int sx0 = cropX + (dx * cropW) / kThumbW;
            const int sx1 = std::min(srcW, std::max(sx0 + 1, cropX + ((dx + 1) * cropW) / kThumbW));
            uint32_t sum = 0;
            uint32_t cnt = 0;
            for (int sy = sy0; sy < sy1; ++sy) {
                const uint8_t *row = src + static_cast<size_t>(sy) * srcW;
                for (int sx = sx0; sx < sx1; ++sx) {
                    sum += row[sx];
                    ++cnt;
                }
            }
            const uint8_t gray4 = static_cast<uint8_t>((cnt ? (sum / cnt) : 255u) >> 4);
            const size_t idx = static_cast<size_t>(dy) * kThumbW + dx;
            if ((idx & 1u) == 0) {
                dst[idx >> 1] = static_cast<uint8_t>((gray4 << 4) | (dst[idx >> 1] & 0x0f));
            } else {
                dst[idx >> 1] = static_cast<uint8_t>((dst[idx >> 1] & 0xf0) | (gray4 & 0x0f));
            }
        }
    }

    sprite.deleteSprite();
    sprite.releasePngMemory();
    ownedPixels = dst;
    out.width = kThumbW;
    out.height = kThumbH;
    out.pixels4bpp = dst;
    out.pixelBytes = packedBytes;
    return true;
}

struct CacheHeader {
    char magic[4];
    uint16_t width;
    uint16_t height;
    int64_t size;
    int64_t mtime;
    uint16_t titleLen;
    uint16_t reserved;
};

bool readCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime,
               Thumbnail &out, uint8_t *&ownedPixels) {
    FILE *f = std::fopen(cachePath.c_str(), "rb");
    if (!f) return false;

    CacheHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        std::memcmp(hdr.magic, "COVR", 4) != 0 ||
        hdr.size != fileSize || hdr.mtime != fileMtime ||
        hdr.width > 256 || hdr.height > 320 || hdr.titleLen > 512) {
        std::fclose(f);
        return false;
    }

    out.width = hdr.width;
    out.height = hdr.height;
    out.title.resize(hdr.titleLen);
    if (hdr.titleLen > 0 && std::fread(&out.title[0], 1, hdr.titleLen, f) != hdr.titleLen) {
        std::fclose(f);
        out = Thumbnail{};
        return false;
    }

    const size_t packedBytes = (static_cast<size_t>(hdr.width) * hdr.height + 1) / 2;
    if (packedBytes > 0) {
        uint8_t *buf = allocPsram(packedBytes);
        if (!buf) {
            std::fclose(f);
            out = Thumbnail{};
            return false;
        }
        if (std::fread(buf, 1, packedBytes, f) != packedBytes) {
            heap_caps_free(buf);
            std::fclose(f);
            out = Thumbnail{};
            return false;
        }
        ownedPixels = buf;
        out.pixels4bpp = buf;
        out.pixelBytes = packedBytes;
    }

    std::fclose(f);
    return true;
}

void writeCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime,
                const Thumbnail &thumb) {
    FILE *f = std::fopen(cachePath.c_str(), "wb");
    if (!f) {
        ESP_LOGW(tag, "Unable to write cover cache %s (errno=%d)", cachePath.c_str(), errno);
        return;
    }

    CacheHeader hdr{};
    std::memcpy(hdr.magic, "COVR", 4);
    hdr.width = thumb.width;
    hdr.height = thumb.height;
    hdr.size = fileSize;
    hdr.mtime = fileMtime;
    hdr.titleLen = static_cast<uint16_t>(std::min<size_t>(thumb.title.size(), 512));
    hdr.reserved = 0;

    std::fwrite(&hdr, 1, sizeof(hdr), f);
    if (hdr.titleLen > 0) std::fwrite(thumb.title.data(), 1, hdr.titleLen, f);
    if (thumb.pixels4bpp && thumb.pixelBytes > 0) {
        std::fwrite(thumb.pixels4bpp, 1, thumb.pixelBytes, f);
    }
    std::fclose(f);
}

} // namespace

void clearCache() {
    for (auto &e : memCache) {
        resetEntry(e);
    }
    std::vector<MemEntry>().swap(memCache);
    memUseClock = 0;
}

bool hasValidDiskCache(const std::string &epubPath, int64_t fileSize, int64_t fileMtime) {
    const std::string cachePath = storage::cacheBasePath(epubPath) + ".cov";
    FILE *f = std::fopen(cachePath.c_str(), "rb");
    if (!f) return false;
    CacheHeader hdr{};
    const bool ok = std::fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                    std::memcmp(hdr.magic, "COVR", 4) == 0 &&
                    hdr.size == fileSize && hdr.mtime == fileMtime &&
                    hdr.width <= 256 && hdr.height <= 320 && hdr.titleLen <= 512;
    std::fclose(f);
    return ok;
}

bool buildDiskCacheFromBook(const std::string &epubPath, int64_t fileSize, int64_t fileMtime,
                            const epub::Book &book) {
    Thumbnail thumb{};
    thumb.title = book.title();
    uint8_t *ownedPixels = nullptr;

    std::vector<uint8_t> coverRaw;
    if (book.readCover(coverRaw, kMaxCoverBytes) && !coverRaw.empty()) {
        if (!decodeToThumb(coverRaw, thumb, ownedPixels)) {
            ESP_LOGW(tag, "Unable to decode cover for %s", epubPath.c_str());
            if (ownedPixels) {
                heap_caps_free(ownedPixels);
                ownedPixels = nullptr;
            }
            thumb.width = 0;
            thumb.height = 0;
            thumb.pixels4bpp = nullptr;
            thumb.pixelBytes = 0;
        }
    }
    std::vector<uint8_t>().swap(coverRaw);

    const std::string cachePath = storage::cacheBasePath(epubPath) + ".cov";
    writeCache(cachePath, fileSize, fileMtime, thumb);
    if (ownedPixels) {
        heap_caps_free(ownedPixels);
    }
    return true;
}

void writeNegativeDiskCache(const std::string &epubPath, int64_t fileSize, int64_t fileMtime) {
    Thumbnail empty{};
    const std::string cachePath = storage::cacheBasePath(epubPath) + ".cov";
    writeCache(cachePath, fileSize, fileMtime, empty);
}

const Thumbnail *loadOrBuildEpubCover(const std::string &epubPath, int64_t fileSize,
                                      int64_t fileMtime) {
    ensureMemCache();
    for (auto &e : memCache) {
        if (e.used && e.path == epubPath && e.size == fileSize && e.mtime == fileMtime) {
            e.lastUse = ++memUseClock;
            return e.valid ? &e.thumb : nullptr;
        }
    }

    MemEntry *slot = nullptr;
    for (auto &e : memCache) {
        if (!e.used) {
            slot = &e;
            break;
        }
        if (!slot || e.lastUse < slot->lastUse) {
            slot = &e;
        }
    }
    resetEntry(*slot);
    slot->used = true;
    slot->path = epubPath;
    slot->size = fileSize;
    slot->mtime = fileMtime;
    slot->lastUse = ++memUseClock;

    const std::string cachePath = storage::cacheBasePath(epubPath) + ".cov";
    if (readCache(cachePath, fileSize, fileMtime, slot->thumb, slot->ownedPixels)) {
        slot->valid = true;
        return &slot->thumb;
    }

    std::vector<uint8_t> coverRaw;
    if (!epub::extractMetadataAndCover(epubPath, slot->thumb.title, coverRaw, kMaxCoverBytes)) {
        slot->valid = false;
        return nullptr;
    }

    if (!coverRaw.empty()) {
        if (!decodeToThumb(coverRaw, slot->thumb, slot->ownedPixels)) {
            ESP_LOGW(tag, "Unable to decode cover for %s", epubPath.c_str());
            if (slot->ownedPixels) {
                heap_caps_free(slot->ownedPixels);
                slot->ownedPixels = nullptr;
            }
            slot->thumb.width = 0;
            slot->thumb.height = 0;
            slot->thumb.pixels4bpp = nullptr;
            slot->thumb.pixelBytes = 0;
        }
    }
    std::vector<uint8_t>().swap(coverRaw);

    // Write both positive and negative SD cache so cold boots stay fast too.
    writeCache(cachePath, fileSize, fileMtime, slot->thumb);
    slot->valid = true;
    return &slot->thumb;
}

void drawThumbnail(uint8_t *paper, int dstX, int dstY, int dstW, int dstH,
                   const Thumbnail &thumb) {
    if (!thumb.hasImage() || dstW <= 0 || dstH <= 0) return;
    const int sw = thumb.width;
    const int sh = thumb.height;
    for (int dy = 0; dy < dstH; ++dy) {
        const int sy = (dy * sh) / dstH;
        for (int dx = 0; dx < dstW; ++dx) {
            const int sx = (dx * sw) / dstW;
            const size_t idx = static_cast<size_t>(sy) * sw + sx;
            const uint8_t packed = thumb.pixels4bpp[idx >> 1];
            const uint8_t gray4 = (idx & 1u) ? (packed & 0x0f) : (packed >> 4);
            epd_draw_pixel(dstX + dx, dstY + dy, static_cast<uint8_t>(gray4 << 4), paper);
        }
    }
}

} // namespace cover
