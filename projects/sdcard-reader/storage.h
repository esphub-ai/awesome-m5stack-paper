#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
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

struct RecentInfo {
    int64_t lastRead = 0;
    uint64_t readSeq = 0;
};

struct CatalogStamp {
    int64_t size = 0;
    int64_t modified = 0;
};

// Create /sd/books and /sd/systems/{fonts,screensavers,data} if they do not exist.
void ensureDirectories();

// Load a book's reading record from /sd/systems/data/<hash>.dat.
BookRecord loadRecord(const std::string &bookPath);

// Save a book's reading record (updating lastRead and monotonic readSeq) under /sd/systems/data/.
bool saveRecord(const std::string &bookPath, BookRecord &record);

// Single-file index of recent reading timestamps/sequences (avoids N per-book fopen calls on scan).
bool hasRecentIndex();
std::unordered_map<std::string, RecentInfo> loadRecentIndex();
bool saveRecentIndex(const std::unordered_map<std::string, RecentInfo> &index);

// Single-file per-directory index of EPUBs whose .cov and .toc caches are verified on SD.
std::unordered_map<std::string, CatalogStamp> loadCatalogCache(const std::string &dirPath);
bool saveCatalogCache(const std::string &dirPath,
                      const std::unordered_map<std::string, CatalogStamp> &entries);

// Return deterministic cache path base under /sd/systems/data/<hash16> (without extension).
std::string cacheBasePath(const std::string &bookPath);

// List valid font pack filenames (.bin) available under /sd/systems/fonts/, sorted by name.
std::vector<std::string> listCustomFonts();

// Load a specific pre-baked glyph pack (.bin) by filename from /sd/systems/fonts/ into PSRAM.
// Writes loaded byte length to outSize when non-null; returns nullptr if missing or invalid.
uint8_t *loadCustomFontByName(const std::string &filename, size_t *outSize = nullptr);
}
