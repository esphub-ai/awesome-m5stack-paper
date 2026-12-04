#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace storage {
constexpr char booksDir[] = "/sd/books";
constexpr char systemsDir[] = "/sd/systems";
constexpr char fontsDir[] = "/sd/systems/fonts";
constexpr char screensaversDir[] = "/sd/systems/screensavers";
constexpr char dataDir[] = "/sd/systems/data";

struct BookRecord {
    uint32_t chapter = 0;   // Spine chapter index for EPUB (0 for TXT)
    uint32_t page = 0;
    long offset = 0;
    int64_t size = 0;
    int64_t modified = 0;
    int64_t lastRead = 0;   // Unix epoch seconds when valid (>= 2024), else 0
    uint64_t readSeq = 0;   // Monotonic counter so offline reads still sort newest-first
    bool found = false;
};

// Create /sd/books and /sd/systems/{fonts,screensavers,data} if they do not exist.
void ensureDirectories();

// Load a book's reading record from /sd/systems/data/<hash>.dat.
BookRecord loadRecord(const std::string &bookPath);

// Save a book's reading record (updating lastRead and monotonic readSeq) under /sd/systems/data/.
bool saveRecord(const std::string &bookPath, BookRecord &record);

// Return deterministic cache path base under /sd/systems/data/<hash16> (without extension).
std::string cacheBasePath(const std::string &bookPath);

// List valid font pack filenames (.bin) available under /sd/systems/fonts/, sorted by name.
std::vector<std::string> listCustomFonts();

// Load a specific pre-baked glyph pack (.bin) by filename from /sd/systems/fonts/ into PSRAM.
// Writes loaded byte length to outSize when non-null; returns nullptr if missing or invalid.
uint8_t *loadCustomFontByName(const std::string &filename, size_t *outSize = nullptr);

// Scan /sd/systems/fonts for the first valid pre-baked glyph pack (.bin) and load it into PSRAM.
// Supports both RFNT v2 compressed packs and legacy 24x30 packs.
// Writes loaded byte length to outSize when non-null; returns nullptr if none is valid.
uint8_t *loadCustomFont(size_t *outSize = nullptr);
}
