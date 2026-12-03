#include "storage.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <errno.h>
#include <strings.h>
#include <sys/stat.h>
#include <vector>
#include <algorithm>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "mbedtls/sha256.h"

namespace storage {
namespace {
constexpr char tag[] = "storage";
constexpr int64_t minValidEpoch = 1704067200LL; // 2024-01-01 00:00:00 UTC
constexpr size_t glyphStride = 363;
constexpr size_t maxFontBytes = 6 * 1024 * 1024;
constexpr char seqFile[] = "/sd/systems/data/_seq.dat";

uint64_t cachedSeq;
bool seqLoaded;

void ensureDir(const char *path) {
    struct stat st{};
    if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) return;
    if (mkdir(path, 0755) != 0 && errno != EEXIST) {
        ESP_LOGW(tag, "Unable to create directory %s (errno=%d)", path, errno);
    } else {
        ESP_LOGI(tag, "Created directory %s", path);
    }
}

std::string recordPathFor(const std::string &bookPath) {
    unsigned char digest[32]{};
    mbedtls_sha256(reinterpret_cast<const unsigned char *>(bookPath.data()),
                   bookPath.size(), digest, 0);
    char name[48];
    std::snprintf(name, sizeof(name), "%s/%02x%02x%02x%02x%02x%02x%02x%02x.dat",
                  dataDir,
                  digest[0], digest[1], digest[2], digest[3],
                  digest[4], digest[5], digest[6], digest[7]);
    return name;
}

uint64_t nextReadSeq() {
    if (!seqLoaded) {
        seqLoaded = true;
        if (FILE *f = std::fopen(seqFile, "rb")) {
            unsigned long long v = 0;
            if (std::fscanf(f, "%llu", &v) == 1) cachedSeq = static_cast<uint64_t>(v);
            std::fclose(f);
        }
    }
    ++cachedSeq;
    if (FILE *f = std::fopen(seqFile, "wb")) {
        std::fprintf(f, "%llu\n", static_cast<unsigned long long>(cachedSeq));
        std::fclose(f);
    }
    return cachedSeq;
}
}

void ensureDirectories() {
    ensureDir(booksDir);
    ensureDir(systemsDir);
    ensureDir(fontsDir);
    ensureDir(screensaversDir);
    ensureDir(dataDir);
}

BookRecord loadRecord(const std::string &bookPath) {
    BookRecord rec{};
    const std::string filePath = recordPathFor(bookPath);
    FILE *f = std::fopen(filePath.c_str(), "rb");
    if (!f) return rec;

    char line[256];
    while (std::fgets(line, sizeof(line), f)) {
        char *eq = std::strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        const char *key = line;
        const char *val = eq + 1;
        if (std::strcmp(key, "page") == 0) {
            rec.page = static_cast<uint32_t>(std::strtoul(val, nullptr, 10));
        } else if (std::strcmp(key, "offset") == 0) {
            rec.offset = std::strtol(val, nullptr, 10);
        } else if (std::strcmp(key, "size") == 0) {
            rec.size = std::strtoll(val, nullptr, 10);
        } else if (std::strcmp(key, "mtime") == 0) {
            rec.modified = std::strtoll(val, nullptr, 10);
        } else if (std::strcmp(key, "last_read") == 0) {
            rec.lastRead = std::strtoll(val, nullptr, 10);
        } else if (std::strcmp(key, "seq") == 0) {
            rec.readSeq = std::strtoull(val, nullptr, 10);
        }
    }
    std::fclose(f);
    rec.found = true;
    return rec;
}

bool saveRecord(const std::string &bookPath, BookRecord &record) {
    ensureDir(systemsDir);
    ensureDir(dataDir);

    const time_t now = std::time(nullptr);
    if (now >= minValidEpoch) {
        record.lastRead = static_cast<int64_t>(now);
    }
    record.readSeq = nextReadSeq();
    record.found = true;

    const std::string filePath = recordPathFor(bookPath);
    FILE *f = std::fopen(filePath.c_str(), "wb");
    if (!f) {
        ESP_LOGW(tag, "Unable to write %s", filePath.c_str());
        return false;
    }
    std::fprintf(f,
                 "page=%lu\noffset=%ld\nsize=%lld\nmtime=%lld\nlast_read=%lld\nseq=%llu\npath=%s\n",
                 static_cast<unsigned long>(record.page),
                 record.offset,
                 static_cast<long long>(record.size),
                 static_cast<long long>(record.modified),
                 static_cast<long long>(record.lastRead),
                 static_cast<unsigned long long>(record.readSeq),
                 bookPath.c_str());
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

uint8_t *loadCustomFont() {
    DIR *dir = opendir(fontsDir);
    if (!dir) return nullptr;

    std::vector<std::string> candidates;
    while (auto entry = readdir(dir)) {
        std::string name(entry->d_name);
        if (name.empty() || name[0] == '.' || entry->d_type == DT_DIR) continue;
        if (name.size() > 4 && !strcasecmp(name.c_str() + name.size() - 4, ".bin")) {
            candidates.push_back(std::move(name));
        }
    }
    closedir(dir);
    std::sort(candidates.begin(), candidates.end());

    for (const auto &name : candidates) {
        const std::string fullPath = std::string(fontsDir) + "/" + name;
        struct stat st{};
        if (stat(fullPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        const size_t size = static_cast<size_t>(st.st_size);
        if (size < 4 + glyphStride || size > maxFontBytes) continue;

        FILE *f = std::fopen(fullPath.c_str(), "rb");
        if (!f) continue;
        uint8_t hdr[4]{};
        const bool hdrOk = std::fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr);
        const uint32_t count = static_cast<uint32_t>(hdr[0]) |
                               (static_cast<uint32_t>(hdr[1]) << 8) |
                               (static_cast<uint32_t>(hdr[2]) << 16) |
                               (static_cast<uint32_t>(hdr[3]) << 24);
        if (!hdrOk || count == 0 || count > 32768 ||
            4 + static_cast<size_t>(count) * glyphStride != size ||
            std::fseek(f, 0, SEEK_SET) != 0) {
            std::fclose(f);
            ESP_LOGW(tag, "Skipping invalid font pack %s", fullPath.c_str());
            continue;
        }
        auto *buf = static_cast<uint8_t *>(
            heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!buf) {
            std::fclose(f);
            ESP_LOGW(tag, "Out of PSRAM while loading font %s", fullPath.c_str());
            return nullptr;
        }
        const bool ok = std::fread(buf, 1, size, f) == size;
        std::fclose(f);
        if (!ok) {
            heap_caps_free(buf);
            continue;
        }
        ESP_LOGI(tag, "Loaded custom font %s (%lu glyphs)", fullPath.c_str(),
                 static_cast<unsigned long>(count));
        return buf;
    }
    return nullptr;
}
}
