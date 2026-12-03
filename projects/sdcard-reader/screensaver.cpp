#include "screensaver.h"

#include <M5GFX.h>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>
#include <vector>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"

namespace screensaver {
namespace {
constexpr char tag[] = "screensaver";
constexpr const char *folders[] = {"/sd/systems/screensavers", "/sd/screensavers"};
constexpr int panelShort = 540, panelLong = 960;
constexpr size_t framebufferBytes = panelShort * panelLong / 2;
constexpr size_t minFileBytes = 24;
// 2.5 MiB accommodates uncompressed 32-bit 540x960 BMPs while rejecting oversized photos.
constexpr size_t maxFileBytes = 2621440;
constexpr size_t maxCandidates = 256;

enum class Format { png, jpg, bmp };

std::string lastImage;

uint16_t readBE16(const uint8_t *p) {
    return (static_cast<uint16_t>(p[0]) << 8) | p[1];
}

uint32_t readBE32(const uint8_t *p) {
    return (static_cast<uint32_t>(p[0]) << 24) |
           (static_cast<uint32_t>(p[1]) << 16) |
           (static_cast<uint32_t>(p[2]) << 8) |
           p[3];
}

uint32_t readLE32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

bool validDimensions(int w, int h) {
    return (w == panelShort && h == panelLong) || (w == panelLong && h == panelShort);
}

bool hasSupportedExtension(const std::string &name) {
    const auto dot = name.rfind('.');
    if (dot == std::string::npos) return false;
    const char *ext = name.c_str() + dot;
    return !strcasecmp(ext, ".png") || !strcasecmp(ext, ".jpg") ||
           !strcasecmp(ext, ".jpeg") || !strcasecmp(ext, ".bmp");
}

bool probePng(const uint8_t *data, size_t size, int &w, int &h) {
    static constexpr uint8_t sig[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    if (size < 24 || std::memcmp(data, sig, sizeof(sig)) != 0) return false;
    if (readBE32(data + 8) != 13 || std::memcmp(data + 12, "IHDR", 4) != 0) return false;
    const uint32_t pw = readBE32(data + 16);
    const uint32_t ph = readBE32(data + 20);
    if (pw > static_cast<uint32_t>(panelLong) || ph > static_cast<uint32_t>(panelLong)) return false;
    w = static_cast<int>(pw);
    h = static_cast<int>(ph);
    return validDimensions(w, h);
}

bool probeBmp(const uint8_t *data, size_t size, int &w, int &h) {
    if (size < 54 || data[0] != 'B' || data[1] != 'M') return false;
    const uint32_t dibSize = readLE32(data + 14);
    if (dibSize < 40) return false;
    const int32_t bw = static_cast<int32_t>(readLE32(data + 18));
    const int32_t bh = static_cast<int32_t>(readLE32(data + 22));
    const uint32_t compression = readLE32(data + 30);
    if (compression > 3 || bw <= 0 || bh == 0 || bh == INT32_MIN) return false;
    const int32_t absH = bh < 0 ? -bh : bh;
    if (bw > panelLong || absH > panelLong) return false;
    w = static_cast<int>(bw);
    h = static_cast<int>(absH);
    return validDimensions(w, h);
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
        // TJpgD supports baseline (SOF0) and extended sequential (SOF1), not progressive (SOF2).
        if (marker == 0xc0 || marker == 0xc1) {
            if (segLen < 7) return false;
            h = static_cast<int>(readBE16(data + pos + 3));
            w = static_cast<int>(readBE16(data + pos + 5));
            return validDimensions(w, h);
        }
        if (marker == 0xc2) {
            ESP_LOGW(tag, "Progressive JPEG is not supported");
            return false;
        }
        pos += segLen;
    }
    return false;
}

bool probeImage(const uint8_t *data, size_t size, Format &format, int &w, int &h) {
    if (probePng(data, size, w, h)) { format = Format::png; return true; }
    if (probeJpg(data, size, w, h)) { format = Format::jpg; return true; }
    if (probeBmp(data, size, w, h)) { format = Format::bmp; return true; }
    return false;
}

bool renderFile(const std::string &fullPath, uint8_t *paper,
                EpdRotation rotation, int width, int height) {
    struct stat st{};
    if (stat(fullPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return false;
    if (st.st_size < static_cast<off_t>(minFileBytes) ||
        st.st_size > static_cast<off_t>(maxFileBytes)) {
        ESP_LOGW(tag, "Skipping %s: unsupported size (%lld bytes)",
                 fullPath.c_str(), static_cast<long long>(st.st_size));
        return false;
    }
    const size_t size = static_cast<size_t>(st.st_size);
    FILE *file = std::fopen(fullPath.c_str(), "rb");
    if (!file) return false;

    // Quick signature check before allocating PSRAM for the full file.
    uint8_t head[8]{};
    const bool headOk = std::fread(head, 1, sizeof(head), file) == sizeof(head);
    const bool looksValid = headOk && (
        (head[0] == 0x89 && head[1] == 0x50 && head[2] == 0x4e && head[3] == 0x47) ||
        (head[0] == 0xff && head[1] == 0xd8) ||
        (head[0] == 'B' && head[1] == 'M'));
    if (!looksValid || std::fseek(file, 0, SEEK_SET) != 0) {
        std::fclose(file);
        return false;
    }

    auto *buf = static_cast<uint8_t *>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) {
        std::fclose(file);
        ESP_LOGW(tag, "Out of PSRAM while loading %s", fullPath.c_str());
        return false;
    }
    const bool readOk = std::fread(buf, 1, size, file) == size;
    std::fclose(file);
    if (!readOk) {
        heap_caps_free(buf);
        return false;
    }

    Format format;
    int imgW = 0, imgH = 0;
    if (!probeImage(buf, size, format, imgW, imgH)) {
        ESP_LOGW(tag, "Skipping %s: invalid header or dimensions (need 540x960 or 960x540)",
                 fullPath.c_str());
        heap_caps_free(buf);
        return false;
    }

    lgfx::LGFX_Sprite sprite;
    sprite.setPsram(true);
    sprite.setColorDepth(lgfx::grayscale_8bit);
    if (!sprite.createSprite(imgW, imgH)) {
        heap_caps_free(buf);
        ESP_LOGW(tag, "Failed to allocate sprite for %s", fullPath.c_str());
        return false;
    }
    std::memset(sprite.getBuffer(), 0xff, static_cast<size_t>(imgW) * imgH);

    bool decoded = false;
    switch (format) {
    case Format::png: decoded = sprite.drawPng(buf, static_cast<uint32_t>(size), 0, 0); break;
    case Format::jpg: decoded = sprite.drawJpg(buf, static_cast<uint32_t>(size), 0, 0); break;
    case Format::bmp: decoded = sprite.drawBmp(buf, static_cast<uint32_t>(size), 0, 0); break;
    }
    heap_caps_free(buf);

    if (!decoded) {
        ESP_LOGW(tag, "Failed to decode %s", fullPath.c_str());
        sprite.deleteSprite();
        sprite.releasePngMemory();
        return false;
    }

    std::memset(paper, 0xff, framebufferBytes);
    EpdRotation blitRot = rotation;
    if (imgW != width || imgH != height) {
        blitRot = (imgW == panelShort) ? EPD_ROT_INVERTED_PORTRAIT : EPD_ROT_LANDSCAPE;
    }
    if (blitRot != rotation) epd_set_rotation(blitRot);

    static constexpr uint8_t bayer4[4][4] = {
        { 0,  8,  2, 10},
        {12,  4, 14,  6},
        { 3, 11,  1,  9},
        {15,  7, 13,  5},
    };
    const auto *src = static_cast<const uint8_t *>(sprite.getBuffer());
    for (int y = 0; y < imgH; ++y) {
        const uint8_t *row = src + static_cast<size_t>(y) * imgW;
        const uint8_t *bRow = bayer4[y & 3];
        for (int x = 0; x < imgW; ++x) {
            int level = (static_cast<int>(row[x]) * 15 + static_cast<int>(bRow[x & 3]) * 16 + 7) / 255;
            if (level > 15) level = 15;
            epd_draw_pixel(x, y, static_cast<uint8_t>(level << 4), paper);
        }
    }

    if (blitRot != rotation) epd_set_rotation(rotation);
    sprite.deleteSprite();
    sprite.releasePngMemory();
    ESP_LOGI(tag, "Displayed screensaver %s (%dx%d)", fullPath.c_str(), imgW, imgH);
    return true;
}

void drawStar(int cx, int cy, int arm, uint8_t color, uint8_t *paper) {
    epd_draw_hline(cx - arm, cy, arm * 2 + 1, color, paper);
    epd_draw_vline(cx, cy - arm, arm * 2 + 1, color, paper);
    if (arm >= 4) {
        epd_draw_pixel(cx - 1, cy - 1, color, paper);
        epd_draw_pixel(cx + 1, cy - 1, color, paper);
        epd_draw_pixel(cx - 1, cy + 1, color, paper);
        epd_draw_pixel(cx + 1, cy + 1, color, paper);
    }
}

void drawOpenBook(int cx, int cy, int r, uint8_t *paper) {
    const int halfW = r * 56 / 100;
    const int pageH = r * 36 / 100;
    const int lift = std::max(4, pageH / 5);
    const int baseY = cy + r * 42 / 100;
    const int topY = baseY - pageH;

    // Fill left and right angled pages with clean white paper.
    for (int i = 0; i <= halfW; ++i) {
        const int dy = (i * lift) / halfW;
        epd_draw_vline(cx - i, topY - dy, pageH, 0xff, paper);
        epd_draw_vline(cx + i, topY - dy, pageH, 0xff, paper);
    }

    // Book cover base beneath the pages.
    for (int t = 0; t < 3; ++t) {
        epd_draw_line(cx, baseY + 3 + t, cx - halfW - 4, baseY - lift + 3 + t, 0x20, paper);
        epd_draw_line(cx, baseY + 3 + t, cx + halfW + 4, baseY - lift + 3 + t, 0x20, paper);
    }

    // Page outlines and center spine.
    epd_draw_line(cx, topY, cx - halfW, topY - lift, 0x20, paper);
    epd_draw_line(cx, topY, cx + halfW, topY - lift, 0x20, paper);
    epd_draw_line(cx, baseY, cx - halfW, baseY - lift, 0x20, paper);
    epd_draw_line(cx, baseY, cx + halfW, baseY - lift, 0x20, paper);
    epd_draw_vline(cx - halfW, topY - lift, pageH + 1, 0x20, paper);
    epd_draw_vline(cx + halfW, topY - lift, pageH + 1, 0x20, paper);
    epd_draw_vline(cx, topY, pageH + 4, 0x30, paper);

    // Subtle text lines on both pages.
    for (int line = 1; line <= 3; ++line) {
        const int yOffset = (pageH * line) / 4;
        const int xStart = halfW * 20 / 100;
        const int xEnd = halfW * 82 / 100;
        const int dyStart = (xStart * lift) / halfW;
        const int dyEnd = (xEnd * lift) / halfW;
        epd_draw_line(cx - xStart, topY + yOffset - dyStart,
                      cx - xEnd, topY + yOffset - dyEnd, 0x80, paper);
        epd_draw_line(cx + xStart, topY + yOffset - dyStart,
                      cx + xEnd, topY + yOffset - dyEnd, 0x80, paper);
    }

    // Small bookmark ribbon descending from the spine.
    const int ribW = 6, ribH = std::max(10, r * 14 / 100);
    epd_fill_rect({cx - ribW / 2, baseY + 2, ribW, ribH}, 0x30, paper);
    epd_fill_triangle(cx - ribW / 2, baseY + 2 + ribH,
                      cx + ribW / 2, baseY + 2 + ribH,
                      cx, baseY + 2 + ribH - 4, 0xe0, paper);
}

void drawDefault(uint8_t *paper, int width, int height, CenteredText drawCentered) {
    std::memset(paper, 0xff, framebufferBytes);

    // Minimalist double-line gallery border.
    epd_draw_rect({28, 28, width - 56, height - 56}, 0x40, paper);
    epd_draw_rect({36, 36, width - 72, height - 72}, 0xb0, paper);

    // Subtle corner marks inside the inner frame.
    constexpr int inset = 44, tick = 10;
    epd_draw_hline(inset, inset, tick, 0x60, paper);
    epd_draw_vline(inset, inset, tick, 0x60, paper);
    epd_draw_hline(width - inset - tick, inset, tick, 0x60, paper);
    epd_draw_vline(width - inset - 1, inset, tick, 0x60, paper);
    epd_draw_hline(inset, height - inset - 1, tick, 0x60, paper);
    epd_draw_vline(inset, height - inset - tick, tick, 0x60, paper);
    epd_draw_hline(width - inset - tick, height - inset - 1, tick, 0x60, paper);
    epd_draw_vline(width - inset - 1, height - inset - tick, tick, 0x60, paper);

    const bool landscape = width > height;
    const int cx = width / 2;
    const int r = landscape ? 86 : 108;
    const int cy = landscape ? (height / 2 - 48) : (height / 2 - 90);

    // Soft circular medallion.
    epd_fill_circle(cx, cy, r, 0xe0, paper);
    epd_draw_circle(cx, cy, r, 0x80, paper);
    epd_draw_circle(cx, cy, r + 4, 0xc0, paper);

    // Crescent moon and stars above the open book.
    const int mr = r * 20 / 100;
    const int mx = cx - r * 26 / 100;
    const int my = cy - r * 34 / 100;
    epd_fill_circle(mx, my, mr, 0x30, paper);
    epd_fill_circle(mx + mr * 45 / 100, my - mr * 20 / 100, mr * 86 / 100, 0xe0, paper);

    drawStar(cx + r * 28 / 100, cy - r * 42 / 100, 6, 0x30, paper);
    drawStar(cx + r * 46 / 100, cy - r * 18 / 100, 4, 0x50, paper);
    drawStar(cx + r * 8 / 100, cy - r * 54 / 100, 3, 0x60, paper);

    drawOpenBook(cx, cy, r, paper);

    // Divider rule and status caption.
    const int ruleY = cy + r + (landscape ? 34 : 56);
    epd_draw_hline(cx - 48, ruleY, 96, 0x80, paper);
    epd_fill_rect({cx - 3, ruleY - 3, 7, 7}, 0x40, paper);

    if (drawCentered) {
        drawCentered("休眠中", ruleY + (landscape ? 24 : 36));
        drawCentered("轻触或按键唤醒", ruleY + (landscape ? 68 : 88));
    }
    ESP_LOGI(tag, "Displayed built-in default screensaver (%dx%d)", width, height);
}
}

bool render(uint8_t *paper, EpdRotation rotation, int width, int height,
            bool cardReady, CenteredText drawCentered) {
    if (cardReady) {
        for (const char *folder : folders) {
            DIR *dir = opendir(folder);
            if (!dir) continue;
            std::vector<std::string> candidates;
            while (auto entry = readdir(dir)) {
                if (candidates.size() >= maxCandidates) break;
                std::string name(entry->d_name);
                if (name.empty() || name[0] == '.') continue;
                if (entry->d_type == DT_DIR) continue;
                if (!hasSupportedExtension(name)) continue;
                candidates.push_back(std::move(name));
            }
            closedir(dir);

            if (candidates.empty()) continue;

            // Fisher-Yates shuffle using hardware RNG.
            for (size_t i = candidates.size() - 1; i > 0; --i) {
                const size_t j = esp_random() % (i + 1);
                std::swap(candidates[i], candidates[j]);
            }
            // Avoid repeating the previous screensaver when another choice exists.
            if (candidates.size() > 1 && candidates.front() == lastImage) {
                std::swap(candidates.front(), candidates.back());
            }
            for (const auto &name : candidates) {
                const std::string fullPath = std::string(folder) + "/" + name;
                if (renderFile(fullPath, paper, rotation, width, height)) {
                    lastImage = name;
                    return true;
                }
            }
        }
    }
    drawDefault(paper, width, height, drawCentered);
    return false;
}
}
