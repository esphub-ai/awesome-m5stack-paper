#include "storage.h"
#include "font.h"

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
constexpr size_t maxFontBytes = 6 * 1024 * 1024;
constexpr char seqFile[] = "/sd/systems/data/_seq.dat";
constexpr char recentFile[] = "/sd/systems/data/_recent.idx";

uint64_t cachedSeq;
bool seqLoaded;
std::unordered_map<std::string, RecentInfo> recentCache;
bool recentCacheLoaded;

bool ensureDir(const char *path) {
    struct stat st{};
    if (stat(path, &st) == 0) {
        if (S_ISDIR(st.st_mode)) return true;
        const std::string backup = std::string(path) + ".bak";
        std::remove(backup.c_str());
        if (std::rename(path, backup.c_str()) == 0) {
            ESP_LOGW(tag, "%s was not a directory (mode=0x%x); renamed to %s",
                     path, static_cast<unsigned>(st.st_mode), backup.c_str());
        } else {
            ESP_LOGW(tag, "%s is not a directory (mode=0x%x) and rename failed (errno=%d)",
                     path, static_cast<unsigned>(st.st_mode), errno);
            return false;
        }
    }
    if (mkdir(path, 0755) != 0) {
        const int err = errno;
        if (err == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            return true;
        }
        ESP_LOGW(tag, "Unable to create directory %s (errno=%d)", path, err);
        return false;
    }
    ESP_LOGI(tag, "Created directory %s", path);
    return true;
}

std::string recordPathFor(const std::string &bookPath) {
    return cacheBasePath(bookPath) + ".dat";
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

std::string cacheBasePath(const std::string &bookPath) {
    unsigned char digest[32]{};
    mbedtls_sha256(reinterpret_cast<const unsigned char *>(bookPath.data()),
                   bookPath.size(), digest, 0);
    char name[48];
    std::snprintf(name, sizeof(name), "%s/%02x%02x%02x%02x%02x%02x%02x%02x",
                  dataDir,
                  digest[0], digest[1], digest[2], digest[3],
                  digest[4], digest[5], digest[6], digest[7]);
    return name;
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
        if (std::strcmp(key, "chapter") == 0) {
            rec.chapter = static_cast<uint32_t>(std::strtoul(val, nullptr, 10));
        } else if (std::strcmp(key, "page") == 0) {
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
    if (!ensureDir(systemsDir) || !ensureDir(dataDir)) {
        return false;
    }

    const time_t now = std::time(nullptr);
    if (now >= minValidEpoch) {
        record.lastRead = static_cast<int64_t>(now);
    }
    record.readSeq = nextReadSeq();
    record.found = true;

    const std::string filePath = recordPathFor(bookPath);
    FILE *f = std::fopen(filePath.c_str(), "wb");
    if (!f) {
        ESP_LOGW(tag, "Unable to write %s (errno=%d)", filePath.c_str(), errno);
        return false;
    }
    std::fprintf(f,
                 "chapter=%lu\npage=%lu\noffset=%ld\nsize=%lld\nmtime=%lld\nlast_read=%lld\nseq=%llu\npath=%s\n",
                 static_cast<unsigned long>(record.chapter),
                 static_cast<unsigned long>(record.page),
                 record.offset,
                 static_cast<long long>(record.size),
                 static_cast<long long>(record.modified),
                 static_cast<long long>(record.lastRead),
                 static_cast<unsigned long long>(record.readSeq),
                 bookPath.c_str());
    const bool ok = !std::ferror(f);
    std::fclose(f);
    if (ok) {
        if (!recentCacheLoaded) {
            recentCache = loadRecentIndex();
            recentCacheLoaded = true;
        }
        recentCache[bookPath] = {record.lastRead, record.readSeq};
        saveRecentIndex(recentCache);
    }
    return ok;
}

bool hasRecentIndex() {
    struct stat st{};
    return stat(recentFile, &st) == 0 && S_ISREG(st.st_mode);
}

std::unordered_map<std::string, RecentInfo> loadRecentIndex() {
    std::unordered_map<std::string, RecentInfo> result;
    FILE *f = std::fopen(recentFile, "rb");
    if (!f) return result;
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
        size_t len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        char *t1 = std::strchr(line, '\t');
        if (!t1) continue;
        *t1 = '\0';
        char *t2 = std::strchr(t1 + 1, '\t');
        if (!t2) continue;
        *t2 = '\0';
        const int64_t lastRead = std::strtoll(line, nullptr, 10);
        const uint64_t readSeq = std::strtoull(t1 + 1, nullptr, 10);
        const char *bookPath = t2 + 1;
        if (*bookPath) {
            result[bookPath] = {lastRead, readSeq};
        }
    }
    std::fclose(f);
    recentCache = result;
    recentCacheLoaded = true;
    return result;
}

bool saveRecentIndex(const std::unordered_map<std::string, RecentInfo> &index) {
    if (!ensureDir(systemsDir) || !ensureDir(dataDir)) return false;
    FILE *f = std::fopen(recentFile, "wb");
    if (!f) {
        ESP_LOGW(tag, "Unable to write %s (errno=%d)", recentFile, errno);
        return false;
    }
    for (const auto &kv : index) {
        std::fprintf(f, "%lld\t%llu\t%s\n",
                     static_cast<long long>(kv.second.lastRead),
                     static_cast<unsigned long long>(kv.second.readSeq),
                     kv.first.c_str());
    }
    const bool ok = !std::ferror(f);
    std::fclose(f);
    if (ok) {
        recentCache = index;
        recentCacheLoaded = true;
    }
    return ok;
}

std::unordered_map<std::string, CatalogStamp> loadCatalogCache(const std::string &dirPath) {
    std::unordered_map<std::string, CatalogStamp> result;
    const std::string catPath = cacheBasePath("cat:" + dirPath) + ".cat";
    FILE *f = std::fopen(catPath.c_str(), "rb");
    if (!f) return result;
    char line[512];
    if (!std::fgets(line, sizeof(line), f) || std::strncmp(line, "SCAT1", 5) != 0) {
        std::fclose(f);
        return result;
    }
    while (std::fgets(line, sizeof(line), f)) {
        size_t len = std::strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = '\0';
        char *t1 = std::strchr(line, '\t');
        if (!t1) continue;
        *t1 = '\0';
        char *t2 = std::strchr(t1 + 1, '\t');
        if (!t2) continue;
        *t2 = '\0';
        const int64_t sz = std::strtoll(line, nullptr, 10);
        const int64_t mt = std::strtoll(t1 + 1, nullptr, 10);
        const char *name = t2 + 1;
        if (*name) {
            result[name] = {sz, mt};
        }
    }
    std::fclose(f);
    return result;
}

bool saveCatalogCache(const std::string &dirPath,
                      const std::unordered_map<std::string, CatalogStamp> &entries) {
    if (!ensureDir(systemsDir) || !ensureDir(dataDir)) return false;
    const std::string catPath = cacheBasePath("cat:" + dirPath) + ".cat";
    FILE *f = std::fopen(catPath.c_str(), "wb");
    if (!f) {
        ESP_LOGW(tag, "Unable to write %s (errno=%d)", catPath.c_str(), errno);
        return false;
    }
    std::fprintf(f, "SCAT1\n");
    for (const auto &kv : entries) {
        std::fprintf(f, "%lld\t%lld\t%s\n",
                     static_cast<long long>(kv.second.size),
                     static_cast<long long>(kv.second.modified),
                     kv.first.c_str());
    }
    const bool ok = !std::ferror(f);
    std::fclose(f);
    return ok;
}

namespace {
bool quickCheckFontFile(const std::string &fullPath, size_t size) {
    if (size < 16 || size > maxFontBytes) return false;
    FILE *f = std::fopen(fullPath.c_str(), "rb");
    if (!f) return false;
    uint8_t hdr[16]{};
    const bool ok = std::fread(hdr, 1, sizeof(hdr), f) == sizeof(hdr);
    std::fclose(f);
    if (!ok) return false;

    if (std::memcmp(hdr, "RFNT", 4) == 0) {
        if (hdr[4] != 2) return false;
        uint32_t count = 0;
        std::memcpy(&count, hdr + 12, 4);
        return count > 0 && count <= 100000 && 16u + static_cast<size_t>(count) * 12u <= size;
    }
    uint32_t count = 0;
    std::memcpy(&count, hdr, 4);
    return count > 0 && count <= 100000 && 4u + static_cast<size_t>(count) * 363u == size;
}
} // namespace

std::vector<std::string> listCustomFonts() {
    std::vector<std::string> result;
    DIR *dir = opendir(fontsDir);
    if (!dir) return result;

    std::vector<std::string> candidates;
    while (auto entry = readdir(dir)) {
        std::string name(entry->d_name);
        if (name.empty() || name[0] == '.' || entry->d_type == DT_DIR) continue;
        if (name.size() > 4 && !strcasecmp(name.c_str() + name.size() - 4, ".bin")) {
            candidates.push_back(std::move(name));
        }
    }
    closedir(dir);
    std::sort(candidates.begin(), candidates.end(), [](const std::string &a, const std::string &b) {
        return strcasecmp(a.c_str(), b.c_str()) < 0;
    });

    for (auto &name : candidates) {
        const std::string fullPath = std::string(fontsDir) + "/" + name;
        struct stat st{};
        if (stat(fullPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (quickCheckFontFile(fullPath, static_cast<size_t>(st.st_size))) {
            result.push_back(std::move(name));
        }
    }
    return result;
}

uint8_t *loadCustomFontByName(const std::string &filename, size_t *outSize) {
    if (outSize) *outSize = 0;
    if (filename.empty() || filename.find('/') != std::string::npos ||
        filename.find("..") != std::string::npos) {
        return nullptr;
    }
    const std::string fullPath = std::string(fontsDir) + "/" + filename;
    struct stat st{};
    if (stat(fullPath.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) return nullptr;
    const size_t size = static_cast<size_t>(st.st_size);
    if (size < 16 || size > maxFontBytes) return nullptr;

    FILE *f = std::fopen(fullPath.c_str(), "rb");
    if (!f) return nullptr;
    auto *buf = static_cast<uint8_t *>(
        heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (!buf) {
        std::fclose(f);
        ESP_LOGW(tag, "Out of PSRAM while loading font %s", fullPath.c_str());
        return nullptr;
    }
    const bool readOk = std::fread(buf, 1, size, f) == size;
    std::fclose(f);
    if (!readOk || !font::validateBuffer(buf, size)) {
        heap_caps_free(buf);
        ESP_LOGW(tag, "Skipping invalid font pack %s", fullPath.c_str());
        return nullptr;
    }
    if (outSize) *outSize = size;
    ESP_LOGI(tag, "Loaded custom font %s (%lu bytes)", fullPath.c_str(),
             static_cast<unsigned long>(size));
    return buf;
}
}
