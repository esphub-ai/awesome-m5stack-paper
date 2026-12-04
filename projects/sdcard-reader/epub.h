#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace epub {

// Sentinel byte placed at the start of an explicit <h1>-<h3> heading line so the
// typography engine renders it as a chapter/section heading with a left accent bar.
constexpr char kHeadingMarker = '\x1e';

struct ZipEntry {
    std::string name;
    uint16_t method = 0;
    uint32_t compSize = 0;
    uint32_t uncompSize = 0;
    uint32_t localHeaderOffset = 0;
};

struct SpineItem {
    std::string path;
    uint32_t uncompSize = 0;
    uint64_t cumulativeOffset = 0;
};

struct TocItem {
    std::string title;
    uint32_t spineIndex = 0;
};

class Book {
public:
    Book() = default;
    ~Book();

    Book(const Book &) = delete;
    Book &operator=(const Book &) = delete;

    // Open an .epub archive (or unpacked .epub directory package), using optional SD TOC/spine cache.
    bool open(const std::string &filePath, const std::string &tocCachePath = {});
    bool saveTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime) const;
    void close();
    bool isOpen() const { return file_ != nullptr || isDir_; }

    const std::string &title() const { return title_; }
    const std::string &author() const { return author_; }
    const std::string &coverPath() const { return coverPath_; }
    const std::vector<SpineItem> &spine() const { return spine_; }
    const std::vector<TocItem> &toc() const { return toc_; }
    uint64_t totalSpineBytes() const { return totalSpineBytes_; }

    // Inflate an arbitrary ZIP entry into out (up to maxBytes).
    bool readEntry(const std::string &entryPath, std::vector<uint8_t> &out,
                   size_t maxBytes = 2 * 1024 * 1024) const;

    // Inflate and extract clean UTF-8 text (with kHeadingMarker headings) for a spine chapter.
    bool loadChapterText(size_t spineIndex, std::string &outText) const;

    // Inflate the book's cover image bytes (JPEG/PNG/BMP), if present.
    bool readCover(std::vector<uint8_t> &outBytes, size_t maxBytes = 2 * 1024 * 1024) const;

private:
    bool loadTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime);
    bool parseZipDirectory();
    bool scanPackageDirectory(const std::string &relDir, int depth);
    const ZipEntry *findEntry(const std::string &path) const;
    bool parseContainer(std::string &opfPath) const;
    bool parseOpf(const std::string &opfPath, std::string &ncxPath, std::string &navPath);
    void parseNavToc(const std::string &navPath);
    void parseNcxToc(const std::string &ncxPath);
    void finalizeToc();
    int findSpineIndex(const std::string &resolvedPath) const;

    FILE *file_ = nullptr;
    bool isDir_ = false;
    std::string baseDir_;
    std::vector<ZipEntry> entries_;
    std::string title_;
    std::string author_;
    std::string coverPath_;
    std::vector<SpineItem> spine_;
    std::vector<TocItem> toc_;
    uint64_t totalSpineBytes_ = 0;
};

// Quick check for unpacked .epub directory bundles (e.g. exported by Apple Books on macOS).
bool isEpubPackageDir(const std::string &dirPath);

// Fast header check for a valid cached EPUB TOC/spine file matching (fileSize, fileMtime).
bool hasValidTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime);

// Persist a negative TOC marker for unreadable/corrupt EPUBs so subsequent boots do not rescan them.
bool writeNegativeTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime);

// Lightweight helper for bookshelf scanning: quickly extract title + cover bytes from an EPUB.
bool extractMetadataAndCover(const std::string &filePath, std::string &outTitle,
                             std::vector<uint8_t> &outCoverBytes,
                             size_t maxCoverBytes = 2 * 1024 * 1024);

// Convert raw XHTML chapter bytes into clean UTF-8 text for the typeset engine.
void extractChapterText(const char *xhtml, size_t len, std::string &out);

} // namespace epub
