#include "epub.h"
#include "uzlib.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <memory>
#include <strings.h>
#include <sys/stat.h>
#include <unordered_map>

namespace epub {
namespace {

bool g_uzlibReady = false;

inline uint16_t readLE16(const uint8_t *p) {
    return static_cast<uint16_t>(p[0] | (static_cast<uint16_t>(p[1]) << 8));
}

inline uint32_t readLE32(const uint8_t *p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) |
           (static_cast<uint32_t>(p[3]) << 24);
}

std::string toLowerAscii(std::string s) {
    for (char &c : s) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    }
    return s;
}

std::string trimWhitespace(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (static_cast<unsigned char>(s[a]) <= 0x20)) ++a;
    while (b > a && (static_cast<unsigned char>(s[b - 1]) <= 0x20)) --b;
    return s.substr(a, b - a);
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string urlDecode(const std::string &s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            const int hi = hexVal(s[i + 1]);
            const int lo = hexVal(s[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

std::string stripFragmentAndQuery(const std::string &href) {
    size_t cut = href.find('#');
    size_t q = href.find('?');
    if (q != std::string::npos && (cut == std::string::npos || q < cut)) cut = q;
    return cut == std::string::npos ? href : href.substr(0, cut);
}

std::string dirOf(const std::string &path) {
    const size_t slash = path.rfind('/');
    return slash == std::string::npos ? "" : path.substr(0, slash + 1);
}

// Resolve relative href against baseDir (e.g., "OEBPS/Text/" + "../Images/cover.jpg").
std::string resolveRelativePath(const std::string &baseDir, const std::string &rawHref) {
    std::string href = urlDecode(stripFragmentAndQuery(rawHref));
    std::replace(href.begin(), href.end(), '\\', '/');
    std::string combined = (!href.empty() && href[0] == '/') ? href.substr(1) : (baseDir + href);

    std::vector<std::string> parts;
    size_t pos = 0;
    while (pos < combined.size()) {
        size_t next = combined.find('/', pos);
        if (next == std::string::npos) next = combined.size();
        std::string seg = combined.substr(pos, next - pos);
        if (seg == "..") {
            if (!parts.empty()) parts.pop_back();
        } else if (!seg.empty() && seg != ".") {
            parts.push_back(std::move(seg));
        }
        pos = next + 1;
    }

    std::string out;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) out.push_back('/');
        out += parts[i];
    }
    return out;
}

void appendUtf8(std::string &out, uint32_t cp) {
    if (cp == 0 || cp > 0x10ffff) return;
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else {
        out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
}

uint32_t decodeEntityCodepoint(const char *ent, size_t len) {
    if (len == 0) return 0;
    if (ent[0] == '#') {
        uint32_t val = 0;
        if (len >= 2 && (ent[1] == 'x' || ent[1] == 'X')) {
            for (size_t i = 2; i < len; ++i) {
                int hv = hexVal(ent[i]);
                if (hv < 0) return 0;
                val = (val << 4) | static_cast<uint32_t>(hv);
            }
        } else {
            for (size_t i = 1; i < len; ++i) {
                if (ent[i] < '0' || ent[i] > '9') return 0;
                val = val * 10 + static_cast<uint32_t>(ent[i] - '0');
            }
        }
        return val;
    }

    auto eq = [&](const char *name) {
        return std::strlen(name) == len && std::memcmp(ent, name, len) == 0;
    };
    if (eq("amp")) return '&';
    if (eq("lt")) return '<';
    if (eq("gt")) return '>';
    if (eq("quot")) return '"';
    if (eq("apos")) return '\'';
    if (eq("nbsp")) return ' ';
    if (eq("ensp") || eq("emsp") || eq("thinsp")) return ' ';
    if (eq("mdash")) return 0x2014;
    if (eq("ndash")) return 0x2013;
    if (eq("hellip")) return 0x2026;
    if (eq("ldquo")) return 0x201c;
    if (eq("rdquo")) return 0x201d;
    if (eq("lsquo")) return 0x2018;
    if (eq("rsquo")) return 0x2019;
    if (eq("middot")) return 0x00b7;
    if (eq("bull")) return 0x2022;
    if (eq("copy")) return 0x00a9;
    if (eq("reg")) return 0x00ae;
    if (eq("trade")) return 0x2122;
    if (eq("times")) return 0x00d7;
    if (eq("divide")) return 0x00f7;
    if (eq("plusmn")) return 0x00b1;
    if (eq("deg")) return 0x00b0;
    if (eq("laquo")) return 0x00ab;
    if (eq("raquo")) return 0x00bb;
    if (eq("sect")) return 0x00a7;
    return 0;
}

std::string decodeEntities(const std::string &in) {
    std::string out;
    out.reserve(in.size());
    size_t i = 0;
    while (i < in.size()) {
        if (in[i] == '&') {
            const size_t semi = in.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 12) {
                const uint32_t cp = decodeEntityCodepoint(in.data() + i + 1, semi - i - 1);
                if (cp != 0) {
                    appendUtf8(out, cp);
                    i = semi + 1;
                    continue;
                }
            }
        }
        out.push_back(in[i++]);
    }
    return out;
}

// Extract attribute value from an XML/HTML tag body (e.g. `<item id="x" href="a.xhtml"/>`).
// Matches attribute name case-insensitively on a word boundary.
std::string getAttr(const std::string &tag, const char *attrName) {
    const size_t nlen = std::strlen(attrName);
    size_t pos = 0;
    // Skip tag name first.
    while (pos < tag.size() && tag[pos] != ' ' && tag[pos] != '\t' &&
           tag[pos] != '\r' && tag[pos] != '\n' && tag[pos] != '/' && tag[pos] != '>') {
        ++pos;
    }
    while (pos < tag.size()) {
        while (pos < tag.size() && (tag[pos] == ' ' || tag[pos] == '\t' ||
                                    tag[pos] == '\r' || tag[pos] == '\n')) {
            ++pos;
        }
        if (pos >= tag.size() || tag[pos] == '/' || tag[pos] == '>') break;

        const size_t keyStart = pos;
        while (pos < tag.size() && tag[pos] != '=' && tag[pos] != ' ' &&
               tag[pos] != '\t' && tag[pos] != '\r' && tag[pos] != '\n' &&
               tag[pos] != '/' && tag[pos] != '>') {
            ++pos;
        }
        const size_t keyLen = pos - keyStart;

        while (pos < tag.size() && (tag[pos] == ' ' || tag[pos] == '\t')) ++pos;
        std::string val;
        if (pos < tag.size() && tag[pos] == '=') {
            ++pos;
            while (pos < tag.size() && (tag[pos] == ' ' || tag[pos] == '\t')) ++pos;
            if (pos < tag.size() && (tag[pos] == '"' || tag[pos] == '\'')) {
                const char q = tag[pos++];
                const size_t vStart = pos;
                while (pos < tag.size() && tag[pos] != q) ++pos;
                val = tag.substr(vStart, pos - vStart);
                if (pos < tag.size()) ++pos;
            } else {
                const size_t vStart = pos;
                while (pos < tag.size() && tag[pos] != ' ' && tag[pos] != '\t' &&
                       tag[pos] != '\r' && tag[pos] != '\n' && tag[pos] != '/' && tag[pos] != '>') {
                    ++pos;
                }
                val = tag.substr(vStart, pos - vStart);
            }
        }

        if (keyLen == nlen && strncasecmp(tag.data() + keyStart, attrName, nlen) == 0) {
            return decodeEntities(val);
        }
    }
    return "";
}

// Parse lowercase local tag name (stripping optional XML namespace prefix like `dc:` or `opf:`).
std::string parseTagName(const std::string &tag, bool &isClose, bool &isSelfClose) {
    isClose = false;
    isSelfClose = false;
    size_t i = 0;
    while (i < tag.size() && (tag[i] == '<' || tag[i] == ' ')) ++i;
    if (i < tag.size() && tag[i] == '/') {
        isClose = true;
        ++i;
    }
    size_t start = i;
    while (i < tag.size() && tag[i] != ' ' && tag[i] != '\t' &&
           tag[i] != '\r' && tag[i] != '\n' && tag[i] != '/' && tag[i] != '>') {
        ++i;
    }
    std::string full = toLowerAscii(tag.substr(start, i - start));
    const size_t colon = full.rfind(':');
    if (colon != std::string::npos) full = full.substr(colon + 1);

    // Check self-closing `/>`.
    size_t end = tag.size();
    while (end > 0 && (tag[end - 1] == '>' || tag[end - 1] == ' ' || tag[end - 1] == '\t')) --end;
    if (end > 0 && tag[end - 1] == '/') isSelfClose = true;
    return full;
}

bool containsWord(const std::string &haystack, const char *word) {
    const std::string low = toLowerAscii(haystack);
    const size_t wlen = std::strlen(word);
    size_t pos = 0;
    while ((pos = low.find(word, pos)) != std::string::npos) {
        const bool leftOk = (pos == 0) || std::isspace(static_cast<unsigned char>(low[pos - 1]));
        const bool rightOk = (pos + wlen == low.size()) ||
                             std::isspace(static_cast<unsigned char>(low[pos + wlen]));
        if (leftOk && rightOk) return true;
        pos += wlen;
    }
    return false;
}

bool isImageMediaType(const std::string &mt) {
    const std::string low = toLowerAscii(mt);
    return low == "image/jpeg" || low == "image/jpg" ||
           low == "image/png" || low == "image/bmp";
}

// Check if the last UTF-8 character appended to out is non-ASCII (CJK / fullwidth).
bool lastCharNonAscii(const std::string &out) {
    return !out.empty() && static_cast<unsigned char>(out.back()) >= 0x80;
}

std::string stripXmlTags(const std::string &s) {
    std::string out;
    bool inTag = false;
    for (char c : s) {
        if (c == '<') { inTag = true; continue; }
        if (c == '>') { inTag = false; continue; }
        if (!inTag) out.push_back(c);
    }
    return trimWhitespace(decodeEntities(out));
}

} // namespace

Book::~Book() {
    close();
}

void Book::close() {
    if (file_) {
        std::fclose(file_);
        file_ = nullptr;
    }
    isDir_ = false;
    std::string().swap(baseDir_);
    std::vector<ZipEntry>().swap(entries_);
    std::string().swap(title_);
    std::string().swap(author_);
    std::string().swap(coverPath_);
    std::vector<SpineItem>().swap(spine_);
    std::vector<TocItem>().swap(toc_);
    totalSpineBytes_ = 0;
}

bool isEpubPackageDir(const std::string &dirPath) {
    struct stat st{};
    if (stat((dirPath + "/META-INF/container.xml").c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        return true;
    }
    if (stat((dirPath + "/mimetype").c_str(), &st) == 0 && S_ISREG(st.st_mode)) {
        return true;
    }
    DIR *dir = opendir(dirPath.c_str());
    if (!dir) return false;
    bool found = false;
    while (auto entry = readdir(dir)) {
        const char *n = entry->d_name;
        if (!n || n[0] == '.') continue;
        const size_t len = std::strlen(n);
        if (strcasecmp(n, "META-INF") == 0 ||
            (len > 4 && strcasecmp(n + len - 4, ".opf") == 0)) {
            found = true;
            break;
        }
    }
    closedir(dir);
    return found;
}

bool Book::scanPackageDirectory(const std::string &relDir, int maxDepth) {
    struct PendingDir {
        std::string rel;
        int depth;
    };
    std::vector<PendingDir> queue;
    queue.push_back({relDir, 0});

    for (size_t qi = 0; qi < queue.size() && entries_.size() < 4096; ++qi) {
        const std::string curRel = queue[qi].rel;
        const int depth = queue[qi].depth;
        const std::string fullDir = curRel.empty() ? baseDir_ : (baseDir_ + "/" + curRel);
        DIR *dir = opendir(fullDir.c_str());
        if (!dir) continue;

        while (auto entry = readdir(dir)) {
            std::string name(entry->d_name);
            if (name.empty() || name[0] == '.') continue;
            const std::string childRel = curRel.empty() ? name : (curRel + "/" + name);
            const std::string childFull = baseDir_ + "/" + childRel;
            struct stat st{};
            if (stat(childFull.c_str(), &st) != 0) continue;
            if (S_ISDIR(st.st_mode)) {
                if (depth < maxDepth && queue.size() < 512) {
                    queue.push_back({childRel, depth + 1});
                }
            } else if (S_ISREG(st.st_mode)) {
                if (entries_.size() >= 4096) break;
                const uint32_t sz = st.st_size > 0
                                        ? static_cast<uint32_t>(std::min<int64_t>(st.st_size, UINT32_MAX))
                                        : 0u;
                entries_.push_back({childRel, 0, sz, sz, 0});
            }
        }
        closedir(dir);
    }
    return !entries_.empty();
}

bool Book::parseZipDirectory() {
    if (std::fseek(file_, 0, SEEK_END) != 0) return false;
    const long fileSize = std::ftell(file_);
    if (fileSize < 22) return false;

    const size_t tailSize = static_cast<size_t>(std::min<long>(fileSize, 65557));
    std::vector<uint8_t> tail(tailSize);
    if (std::fseek(file_, fileSize - static_cast<long>(tailSize), SEEK_SET) != 0) return false;
    if (std::fread(tail.data(), 1, tailSize, file_) != tailSize) return false;

    // Locate End of Central Directory (PK\x05\x06) scanning backward.
    long eocdIdx = -1;
    for (long i = static_cast<long>(tailSize) - 22; i >= 0; --i) {
        if (tail[i] == 0x50 && tail[i + 1] == 0x4b &&
            tail[i + 2] == 0x05 && tail[i + 3] == 0x06) {
            const uint16_t commentLen = readLE16(tail.data() + i + 20);
            if (static_cast<size_t>(i + 22 + commentLen) <= tailSize) {
                eocdIdx = i;
                break;
            }
        }
    }
    if (eocdIdx < 0) return false;

    const uint16_t totalEntries = readLE16(tail.data() + eocdIdx + 10);
    const uint32_t cdSize = readLE32(tail.data() + eocdIdx + 12);
    const uint32_t cdOffset = readLE32(tail.data() + eocdIdx + 16);
    if (totalEntries == 0 || cdSize == 0 ||
        static_cast<long>(cdOffset) + static_cast<long>(cdSize) > fileSize) {
        return false;
    }

    // Stream central directory entries so huge archives don't need one giant allocation.
    if (std::fseek(file_, static_cast<long>(cdOffset), SEEK_SET) != 0) return false;
    entries_.clear();
    entries_.reserve(std::min<uint16_t>(totalEntries, 2048));

    uint32_t consumed = 0;
    for (uint16_t idx = 0; idx < totalEntries && consumed + 46 <= cdSize; ++idx) {
        uint8_t hdr[46];
        if (std::fread(hdr, 1, 46, file_) != 46) return false;
        if (readLE32(hdr) != 0x02014b50u) return false;

        const uint16_t method = readLE16(hdr + 10);
        const uint32_t compSize = readLE32(hdr + 20);
        const uint32_t uncompSize = readLE32(hdr + 24);
        const uint16_t nameLen = readLE16(hdr + 28);
        const uint16_t extraLen = readLE16(hdr + 30);
        const uint16_t commentLen = readLE16(hdr + 32);
        const uint32_t localOff = readLE32(hdr + 42);

        std::string name(nameLen, '\0');
        if (nameLen > 0 && std::fread(&name[0], 1, nameLen, file_) != nameLen) return false;
        if (extraLen + commentLen > 0) {
            if (std::fseek(file_, static_cast<long>(extraLen + commentLen), SEEK_CUR) != 0) {
                return false;
            }
        }
        consumed += 46u + nameLen + extraLen + commentLen;

        if (!name.empty() && name.back() != '/') {
            std::replace(name.begin(), name.end(), '\\', '/');
            while (name.size() >= 2 && name[0] == '.' && name[1] == '/') name.erase(0, 2);
            while (!name.empty() && name[0] == '/') name.erase(0, 1);
            if (!name.empty()) {
                entries_.push_back({std::move(name), method, compSize, uncompSize, localOff});
            }
        }
    }
    return !entries_.empty();
}

const ZipEntry *Book::findEntry(const std::string &path) const {
    const std::string clean = resolveRelativePath("", path);
    for (const auto &e : entries_) {
        if (e.name == clean) return &e;
    }
    const std::string low = toLowerAscii(clean);
    for (const auto &e : entries_) {
        if (toLowerAscii(e.name) == low) return &e;
    }
    return nullptr;
}

bool Book::readEntry(const std::string &entryPath, std::vector<uint8_t> &out,
                     size_t maxBytes) const {
    out.clear();
    if (!file_ && !isDir_) return false;
    const ZipEntry *e = findEntry(entryPath);
    if (!e || e->uncompSize > maxBytes || e->compSize > maxBytes) return false;

    if (isDir_) {
        const std::string fullPath = baseDir_ + "/" + e->name;
        FILE *f = std::fopen(fullPath.c_str(), "rb");
        if (!f) return false;
        out.resize(e->uncompSize);
        const bool ok = (e->uncompSize == 0) ||
                        (std::fread(out.data(), 1, e->uncompSize, f) == e->uncompSize);
        std::fclose(f);
        if (!ok) out.clear();
        return ok;
    }

    if (e->method != 0 && e->method != 8) return false;

    if (std::fseek(file_, static_cast<long>(e->localHeaderOffset), SEEK_SET) != 0) return false;
    uint8_t lhdr[30];
    if (std::fread(lhdr, 1, 30, file_) != 30) return false;
    if (readLE32(lhdr) != 0x04034b50u) return false;
    const uint16_t nameLen = readLE16(lhdr + 26);
    const uint16_t extraLen = readLE16(lhdr + 28);
    if (std::fseek(file_, static_cast<long>(nameLen + extraLen), SEEK_CUR) != 0) return false;

    if (e->method == 0) {
        out.resize(e->uncompSize);
        if (e->uncompSize > 0 && std::fread(out.data(), 1, e->uncompSize, file_) != e->uncompSize) {
            out.clear();
            return false;
        }
        return true;
    }

    // Method 8: raw DEFLATE via uzlib one-shot inflate.
    if (!g_uzlibReady) {
        uzlib_init();
        g_uzlibReady = true;
    }

    std::vector<uint8_t> comp(e->compSize);
    if (e->compSize > 0 && std::fread(comp.data(), 1, e->compSize, file_) != e->compSize) {
        return false;
    }

    out.resize(e->uncompSize);
    if (e->uncompSize == 0) return true;

    auto d = std::make_unique<TINF_DATA>();
    uzlib_uncompress_init(d.get(), nullptr, 0);
    d->source = comp.data();
    d->source_limit = comp.data() + comp.size();
    d->source_read_cb = nullptr;
    d->dest_start = out.data();
    d->dest = out.data();
    d->dest_limit = out.data() + out.size();

    int res = TINF_OK;
    while (res == TINF_OK) {
        res = uzlib_uncompress(d.get());
        if (res == TINF_DONE) break;
        if (res < 0) {
            out.clear();
            return false;
        }
        if (d->dest >= d->dest_limit) break;
    }
    const size_t produced = static_cast<size_t>(d->dest - out.data());
    out.resize(produced);
    return true;
}

bool Book::parseContainer(std::string &opfPath) const {
    std::vector<uint8_t> raw;
    if (!readEntry("META-INF/container.xml", raw, 64 * 1024)) return false;
    const std::string xml(reinterpret_cast<const char *>(raw.data()), raw.size());
    size_t pos = 0;
    while ((pos = xml.find('<', pos)) != std::string::npos) {
        const size_t end = xml.find('>', pos);
        if (end == std::string::npos) break;
        const std::string tag = xml.substr(pos, end - pos + 1);
        bool isClose = false, isSelf = false;
        const std::string name = parseTagName(tag, isClose, isSelf);
        if (!isClose && name == "rootfile") {
            const std::string fp = getAttr(tag, "full-path");
            if (!fp.empty()) {
                opfPath = resolveRelativePath("", fp);
                return true;
            }
        }
        pos = end + 1;
    }
    return false;
}

bool Book::parseOpf(const std::string &opfPath, std::string &ncxPath, std::string &navPath) {
    std::vector<uint8_t> raw;
    if (!readEntry(opfPath, raw, 512 * 1024)) return false;

    const std::string xml(reinterpret_cast<const char *>(raw.data()), raw.size());
    const std::string opfDir = dirOf(opfPath);

    struct ManifestItem {
        std::string path;
        std::string mediaType;
    };
    std::unordered_map<std::string, ManifestItem> manifest;
    std::vector<std::string> spineIdrefs;
    std::vector<std::string> nonLinearIdrefs;
    std::string metaCoverId;
    std::string spineTocId;

    bool inTitle = false;
    bool inCreator = false;
    std::string titleAccum;
    std::string creatorAccum;

    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t lt = xml.find('<', pos);
        if (lt == std::string::npos) break;

        if (lt > pos) {
            const std::string text = xml.substr(pos, lt - pos);
            if (inTitle) titleAccum += text;
            else if (inCreator) creatorAccum += text;
        }

        // Skip XML comments.
        if (xml.compare(lt, 4, "<!--") == 0) {
            const size_t ce = xml.find("-->", lt + 4);
            pos = (ce == std::string::npos) ? xml.size() : ce + 3;
            continue;
        }

        const size_t gt = xml.find('>', lt);
        if (gt == std::string::npos) break;
        const std::string tag = xml.substr(lt, gt - lt + 1);
        pos = gt + 1;

        bool isClose = false, isSelf = false;
        const std::string name = parseTagName(tag, isClose, isSelf);

        if (name == "title") {
            if (isClose) {
                inTitle = false;
                if (title_.empty()) title_ = trimWhitespace(decodeEntities(titleAccum));
                titleAccum.clear();
            } else if (!isSelf && title_.empty()) {
                inTitle = true;
                titleAccum.clear();
            }
        } else if (name == "creator") {
            if (isClose) {
                inCreator = false;
                if (author_.empty()) author_ = trimWhitespace(decodeEntities(creatorAccum));
                creatorAccum.clear();
            } else if (!isSelf && author_.empty()) {
                inCreator = true;
                creatorAccum.clear();
            }
        } else if (!isClose && name == "meta") {
            const std::string mname = toLowerAscii(getAttr(tag, "name"));
            if (mname == "cover") {
                const std::string content = getAttr(tag, "content");
                if (!content.empty()) metaCoverId = content;
            }
        } else if (!isClose && name == "item") {
            const std::string id = getAttr(tag, "id");
            const std::string href = getAttr(tag, "href");
            const std::string mt = getAttr(tag, "media-type");
            const std::string props = getAttr(tag, "properties");
            if (!id.empty() && !href.empty()) {
                const std::string resolved = resolveRelativePath(opfDir, href);
                manifest[id] = {resolved, mt};
                if (containsWord(props, "nav") && navPath.empty()) {
                    navPath = resolved;
                }
                if (containsWord(props, "cover-image") && coverPath_.empty() && isImageMediaType(mt)) {
                    coverPath_ = resolved;
                }
                if (ncxPath.empty() && toLowerAscii(mt) == "application/x-dtbncx+xml") {
                    ncxPath = resolved;
                }
            }
        } else if (!isClose && name == "spine") {
            const std::string tocAttr = getAttr(tag, "toc");
            if (!tocAttr.empty()) spineTocId = tocAttr;
        } else if (!isClose && name == "itemref") {
            const std::string idref = getAttr(tag, "idref");
            const std::string linear = toLowerAscii(getAttr(tag, "linear"));
            if (!idref.empty()) {
                if (linear != "no") spineIdrefs.push_back(idref);
                else nonLinearIdrefs.push_back(idref);
            }
        }
    }

    if (coverPath_.empty() && !metaCoverId.empty()) {
        auto it = manifest.find(metaCoverId);
        if (it != manifest.end() && isImageMediaType(it->second.mediaType)) {
            coverPath_ = it->second.path;
        } else {
            // Some EPUBs put the image href directly in meta content.
            const std::string resolved = resolveRelativePath(opfDir, metaCoverId);
            if (findEntry(resolved)) coverPath_ = resolved;
        }
    }

    if (!spineTocId.empty()) {
        auto it = manifest.find(spineTocId);
        if (it != manifest.end()) ncxPath = it->second.path;
    }

    if (spineIdrefs.empty() && !nonLinearIdrefs.empty()) {
        spineIdrefs = nonLinearIdrefs;
    }

    spine_.clear();
    totalSpineBytes_ = 0;
    for (const auto &idref : spineIdrefs) {
        auto it = manifest.find(idref);
        if (it == manifest.end()) continue;
        const ZipEntry *ze = findEntry(it->second.path);
        if (!ze) continue;
        SpineItem si{};
        si.path = ze->name;
        si.uncompSize = std::max<uint32_t>(1, ze->uncompSize);
        si.cumulativeOffset = totalSpineBytes_;
        totalSpineBytes_ += si.uncompSize;
        spine_.push_back(std::move(si));
    }

    return !spine_.empty();
}

int Book::findSpineIndex(const std::string &resolvedPath) const {
    for (size_t i = 0; i < spine_.size(); ++i) {
        if (spine_[i].path == resolvedPath) return static_cast<int>(i);
    }
    const std::string low = toLowerAscii(resolvedPath);
    for (size_t i = 0; i < spine_.size(); ++i) {
        if (toLowerAscii(spine_[i].path) == low) return static_cast<int>(i);
    }
    return -1;
}

void Book::parseNavToc(const std::string &navPath) {
    std::vector<uint8_t> raw;
    if (!readEntry(navPath, raw, 256 * 1024)) return;

    const std::string xml(reinterpret_cast<const char *>(raw.data()), raw.size());
    const std::string navDir = dirOf(navPath);

    bool inTocNav = false;
    int navDepth = 0;
    bool inAnchor = false;
    std::string curHref;
    std::string curLabel;

    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t lt = xml.find('<', pos);
        if (lt == std::string::npos) break;
        if (inAnchor && lt > pos) {
            curLabel += xml.substr(pos, lt - pos);
        }
        if (xml.compare(lt, 4, "<!--") == 0) {
            const size_t ce = xml.find("-->", lt + 4);
            pos = (ce == std::string::npos) ? xml.size() : ce + 3;
            continue;
        }
        const size_t gt = xml.find('>', lt);
        if (gt == std::string::npos) break;
        const std::string tag = xml.substr(lt, gt - lt + 1);
        pos = gt + 1;

        bool isClose = false, isSelf = false;
        const std::string name = parseTagName(tag, isClose, isSelf);

        if (name == "nav") {
            if (!isClose && !isSelf) {
                const std::string etype = toLowerAscii(getAttr(tag, "epub:type"));
                const std::string typeAttr = toLowerAscii(getAttr(tag, "type"));
                const std::string idAttr = toLowerAscii(getAttr(tag, "id"));
                if (!inTocNav && (containsWord(etype, "toc") || containsWord(typeAttr, "toc") ||
                                  idAttr == "toc" || toc_.empty())) {
                    inTocNav = true;
                    navDepth = 1;
                } else if (inTocNav) {
                    ++navDepth;
                }
            } else if (isClose && inTocNav) {
                if (--navDepth <= 0) {
                    inTocNav = false;
                    if (!toc_.empty()) break;
                }
            }
        } else if (inTocNav && name == "a") {
            if (!isClose && !isSelf) {
                curHref = getAttr(tag, "href");
                curLabel.clear();
                inAnchor = !curHref.empty();
            } else if (isClose && inAnchor) {
                inAnchor = false;
                const std::string label = trimWhitespace(decodeEntities(curLabel));
                const int spIdx = findSpineIndex(resolveRelativePath(navDir, curHref));
                if (!label.empty() && spIdx >= 0) {
                    toc_.push_back({label, static_cast<uint32_t>(spIdx)});
                }
            }
        }
    }
}

void Book::parseNcxToc(const std::string &ncxPath) {
    std::vector<uint8_t> raw;
    if (!readEntry(ncxPath, raw, 512 * 1024)) return;

    const std::string xml(reinterpret_cast<const char *>(raw.data()), raw.size());
    const std::string ncxDir = dirOf(ncxPath);

    bool inNavMap = false;
    bool inText = false;
    std::string curLabel;
    std::string textAccum;

    size_t pos = 0;
    while (pos < xml.size()) {
        const size_t lt = xml.find('<', pos);
        if (lt == std::string::npos) break;
        if (inText && lt > pos) textAccum += xml.substr(pos, lt - pos);
        if (xml.compare(lt, 4, "<!--") == 0) {
            const size_t ce = xml.find("-->", lt + 4);
            pos = (ce == std::string::npos) ? xml.size() : ce + 3;
            continue;
        }
        const size_t gt = xml.find('>', lt);
        if (gt == std::string::npos) break;
        const std::string tag = xml.substr(lt, gt - lt + 1);
        pos = gt + 1;

        bool isClose = false, isSelf = false;
        const std::string name = parseTagName(tag, isClose, isSelf);

        if (name == "navmap") {
            inNavMap = !isClose;
        } else if (inNavMap && name == "navpoint" && !isClose) {
            curLabel.clear();
        } else if (inNavMap && name == "text") {
            if (!isClose && !isSelf) {
                inText = true;
                textAccum.clear();
            } else if (isClose) {
                inText = false;
                curLabel = trimWhitespace(decodeEntities(textAccum));
            }
        } else if (inNavMap && name == "content" && !isClose) {
            const std::string src = getAttr(tag, "src");
            if (!src.empty() && !curLabel.empty()) {
                const int spIdx = findSpineIndex(resolveRelativePath(ncxDir, src));
                if (spIdx >= 0) {
                    toc_.push_back({curLabel, static_cast<uint32_t>(spIdx)});
                }
                curLabel.clear();
            }
        }
    }
}

void Book::finalizeToc() {
    // Collapse consecutive duplicate TOC items pointing to the same spine chapter with same title.
    std::vector<TocItem> clean;
    clean.reserve(toc_.size());
    for (auto &item : toc_) {
        std::string t = stripXmlTags(item.title);
        if (t.empty()) continue;
        if (!clean.empty() && clean.back().spineIndex == item.spineIndex &&
            clean.back().title == t) {
            continue;
        }
        clean.push_back({std::move(t), item.spineIndex});
    }
    toc_.swap(clean);

    // If no TOC entries were found, synthesize one entry per spine chapter.
    if (toc_.empty()) {
        for (size_t i = 0; i < spine_.size(); ++i) {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "第 %u 节", static_cast<unsigned>(i + 1));
            toc_.push_back({buf, static_cast<uint32_t>(i)});
        }
    }
}

struct TocCacheHeader {
    char magic[4];
    uint16_t version;
    uint16_t reserved;
    int64_t size;
    int64_t mtime;
    uint64_t totalSpineBytes;
    uint32_t spineCount;
    uint32_t tocCount;
};

bool writeCachedStr(FILE *f, const std::string &s) {
    const uint16_t len = static_cast<uint16_t>(std::min<size_t>(s.size(), 1024));
    if (std::fwrite(&len, sizeof(len), 1, f) != 1) return false;
    return len == 0 || std::fwrite(s.data(), 1, len, f) == len;
}

bool readCachedStr(FILE *f, std::string &s) {
    uint16_t len = 0;
    if (std::fread(&len, sizeof(len), 1, f) != 1 || len > 1024) return false;
    s.resize(len);
    return len == 0 || std::fread(&s[0], 1, len, f) == len;
}

bool hasValidTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime) {
    FILE *f = std::fopen(cachePath.c_str(), "rb");
    if (!f) return false;
    TocCacheHeader hdr{};
    const bool ok = std::fread(&hdr, 1, sizeof(hdr), f) == sizeof(hdr) &&
                    std::memcmp(hdr.magic, "ETOC", 4) == 0 &&
                    hdr.version == 1 &&
                    hdr.size == fileSize && hdr.mtime == fileMtime &&
                    hdr.spineCount <= 4096 && hdr.tocCount <= 4096;
    std::fclose(f);
    return ok;
}

bool writeNegativeTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime) {
    if (cachePath.empty()) return false;
    FILE *f = std::fopen(cachePath.c_str(), "wb");
    if (!f) return false;
    TocCacheHeader hdr{};
    std::memcpy(hdr.magic, "ETOC", 4);
    hdr.version = 1;
    hdr.reserved = 0;
    hdr.size = fileSize;
    hdr.mtime = fileMtime;
    hdr.totalSpineBytes = 0;
    hdr.spineCount = 0;
    hdr.tocCount = 0;
    const bool ok = std::fwrite(&hdr, sizeof(hdr), 1, f) == 1 && !std::ferror(f);
    std::fclose(f);
    if (!ok) std::remove(cachePath.c_str());
    return ok;
}

bool Book::saveTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime) const {
    if (cachePath.empty() || spine_.empty()) return false;
    FILE *f = std::fopen(cachePath.c_str(), "wb");
    if (!f) return false;

    TocCacheHeader hdr{};
    std::memcpy(hdr.magic, "ETOC", 4);
    hdr.version = 1;
    hdr.reserved = 0;
    hdr.size = fileSize;
    hdr.mtime = fileMtime;
    hdr.totalSpineBytes = totalSpineBytes_;
    hdr.spineCount = static_cast<uint32_t>(std::min<size_t>(spine_.size(), 4096));
    hdr.tocCount = static_cast<uint32_t>(std::min<size_t>(toc_.size(), 4096));

    bool ok = std::fwrite(&hdr, sizeof(hdr), 1, f) == 1 &&
              writeCachedStr(f, title_) &&
              writeCachedStr(f, author_) &&
              writeCachedStr(f, coverPath_);
    for (uint32_t i = 0; ok && i < hdr.spineCount; ++i) {
        const auto &si = spine_[i];
        ok = writeCachedStr(f, si.path) &&
             std::fwrite(&si.uncompSize, sizeof(si.uncompSize), 1, f) == 1 &&
             std::fwrite(&si.cumulativeOffset, sizeof(si.cumulativeOffset), 1, f) == 1;
    }
    for (uint32_t i = 0; ok && i < hdr.tocCount; ++i) {
        const auto &ti = toc_[i];
        ok = writeCachedStr(f, ti.title) &&
             std::fwrite(&ti.spineIndex, sizeof(ti.spineIndex), 1, f) == 1;
    }
    if (std::ferror(f)) ok = false;
    std::fclose(f);
    if (!ok) std::remove(cachePath.c_str());
    return ok;
}

bool Book::loadTocCache(const std::string &cachePath, int64_t fileSize, int64_t fileMtime) {
    if (cachePath.empty()) return false;
    FILE *f = std::fopen(cachePath.c_str(), "rb");
    if (!f) return false;

    TocCacheHeader hdr{};
    if (std::fread(&hdr, 1, sizeof(hdr), f) != sizeof(hdr) ||
        std::memcmp(hdr.magic, "ETOC", 4) != 0 ||
        hdr.version != 1 ||
        hdr.size != fileSize || hdr.mtime != fileMtime ||
        hdr.spineCount == 0 || hdr.spineCount > 4096 || hdr.tocCount > 4096) {
        std::fclose(f);
        return false;
    }

    std::string title, author, cover;
    if (!readCachedStr(f, title) || !readCachedStr(f, author) || !readCachedStr(f, cover)) {
        std::fclose(f);
        return false;
    }

    std::vector<SpineItem> spine;
    spine.reserve(hdr.spineCount);
    for (uint32_t i = 0; i < hdr.spineCount; ++i) {
        SpineItem si{};
        if (!readCachedStr(f, si.path) ||
            std::fread(&si.uncompSize, sizeof(si.uncompSize), 1, f) != 1 ||
            std::fread(&si.cumulativeOffset, sizeof(si.cumulativeOffset), 1, f) != 1) {
            std::fclose(f);
            return false;
        }
        spine.push_back(std::move(si));
    }

    std::vector<TocItem> toc;
    toc.reserve(hdr.tocCount);
    for (uint32_t i = 0; i < hdr.tocCount; ++i) {
        TocItem ti{};
        if (!readCachedStr(f, ti.title) ||
            std::fread(&ti.spineIndex, sizeof(ti.spineIndex), 1, f) != 1 ||
            ti.spineIndex >= hdr.spineCount) {
            std::fclose(f);
            return false;
        }
        toc.push_back(std::move(ti));
    }

    std::fclose(f);
    title_ = std::move(title);
    author_ = std::move(author);
    coverPath_ = std::move(cover);
    spine_ = std::move(spine);
    toc_ = std::move(toc);
    totalSpineBytes_ = hdr.totalSpineBytes;
    return true;
}

bool Book::open(const std::string &filePath, const std::string &tocCachePath) {
    close();
    struct stat st{};
    if (stat(filePath.c_str(), &st) != 0) return false;

    if (S_ISDIR(st.st_mode)) {
        isDir_ = true;
        baseDir_ = filePath;
        while (baseDir_.size() > 1 && baseDir_.back() == '/') baseDir_.pop_back();
        if (!scanPackageDirectory("", 8)) {
            close();
            return false;
        }
    } else {
        file_ = std::fopen(filePath.c_str(), "rb");
        if (!file_) return false;
        if (!parseZipDirectory()) {
            close();
            return false;
        }
    }

    if (!tocCachePath.empty() && loadTocCache(tocCachePath, st.st_size, st.st_mtime)) {
        return true;
    }

    std::string opfPath;
    if (!parseContainer(opfPath)) {
        close();
        return false;
    }

    std::string ncxPath, navPath;
    if (!parseOpf(opfPath, ncxPath, navPath)) {
        close();
        return false;
    }

    if (!navPath.empty()) parseNavToc(navPath);
    if (toc_.empty() && !ncxPath.empty()) parseNcxToc(ncxPath);
    finalizeToc();
    if (!tocCachePath.empty()) {
        saveTocCache(tocCachePath, st.st_size, st.st_mtime);
    }
    return true;
}

bool Book::readCover(std::vector<uint8_t> &outBytes, size_t maxBytes) const {
    if (coverPath_.empty()) return false;
    return readEntry(coverPath_, outBytes, maxBytes);
}

void extractChapterText(const char *xhtml, size_t len, std::string &out) {
    out.clear();
    out.reserve(len / 2 + 64);

    bool skipHead = false;
    bool skipStyle = false;
    bool skipScript = false;
    bool skipSvg = false;
    bool inHeading = false;
    bool pendingNewline = false;
    bool pendingSpace = false;
    bool pendingSpaceFromNewline = false;
    int imgCount = 0;

    auto emitNewline = [&]() {
        if (!out.empty() && out.back() != '\n') {
            out.push_back('\n');
        }
        pendingNewline = false;
        pendingSpace = false;
        pendingSpaceFromNewline = false;
    };

    auto pushTextChar = [&](uint32_t cp) {
        if (cp == '\r' || cp == '\n' || cp == '\t' || cp == ' ') {
            if (!out.empty() && out.back() != '\n' && out.back() != kHeadingMarker) {
                if (!pendingSpace) {
                    pendingSpace = true;
                    pendingSpaceFromNewline = (cp == '\r' || cp == '\n');
                } else if (cp == '\r' || cp == '\n') {
                    pendingSpaceFromNewline = true;
                }
            }
            return;
        }
        if (pendingNewline) {
            emitNewline();
        }
        if (inHeading && (out.empty() || out.back() == '\n')) {
            out.push_back(kHeadingMarker);
        }
        if (pendingSpace) {
            // Drop HTML source line-wrap whitespace between adjacent CJK characters,
            // while preserving explicit spaces (e.g. "第一章 科学边界").
            const bool nextIsNonAscii = cp >= 0x80;
            const bool prevIsNonAscii = lastCharNonAscii(out);
            const bool dropCjkWrap = pendingSpaceFromNewline && prevIsNonAscii && nextIsNonAscii;
            if (!dropCjkWrap &&
                !out.empty() && out.back() != '\n' && out.back() != kHeadingMarker) {
                out.push_back(' ');
            }
            pendingSpace = false;
            pendingSpaceFromNewline = false;
        }
        appendUtf8(out, cp);
    };

    size_t i = 0;
    while (i < len) {
        if (xhtml[i] == '<') {
            // Comments: <!-- ... -->
            if (i + 4 <= len && std::memcmp(xhtml + i, "<!--", 4) == 0) {
                size_t end = i + 4;
                while (end + 2 < len &&
                       !(xhtml[end] == '-' && xhtml[end + 1] == '-' && xhtml[end + 2] == '>')) {
                    ++end;
                }
                i = (end + 2 < len) ? (end + 3) : len;
                continue;
            }
            // CDATA: <![CDATA[ ... ]]>
            if (i + 9 <= len && std::memcmp(xhtml + i, "<![CDATA[", 9) == 0) {
                size_t end = i + 9;
                while (end + 2 < len &&
                       !(xhtml[end] == ']' && xhtml[end + 1] == ']' && xhtml[end + 2] == '>')) {
                    ++end;
                }
                i = (end + 2 < len) ? (end + 3) : len;
                continue;
            }

            size_t gt = i + 1;
            while (gt < len && xhtml[gt] != '>') ++gt;
            if (gt >= len) break;

            const std::string tag(xhtml + i, gt - i + 1);
            i = gt + 1;

            bool isClose = false, isSelf = false;
            const std::string name = parseTagName(tag, isClose, isSelf);

            if (name == "head") { skipHead = !isClose && !isSelf; continue; }
            if (name == "style") { skipStyle = !isClose && !isSelf; continue; }
            if (name == "script") { skipScript = !isClose && !isSelf; continue; }
            if (name == "svg") {
                if (!isClose && !isSelf) { skipSvg = true; ++imgCount; }
                else if (isClose) skipSvg = false;
                continue;
            }
            if (skipHead || skipStyle || skipScript || skipSvg) continue;

            if (name == "h1" || name == "h2" || name == "h3") {
                if (!isClose && !isSelf) {
                    emitNewline();
                    inHeading = true;
                } else if (isClose) {
                    inHeading = false;
                    pendingNewline = true;
                }
            } else if (name == "br" || name == "hr") {
                emitNewline();
            } else if (name == "p" || name == "div" || name == "blockquote" ||
                       name == "li" || name == "tr" || name == "dt" || name == "dd" ||
                       name == "h4" || name == "h5" || name == "h6" ||
                       name == "section" || name == "article" || name == "header") {
                if (isClose) {
                    pendingNewline = true;
                } else if (!isSelf && !out.empty() && out.back() != '\n') {
                    pendingNewline = true;
                }
            } else if (!isClose && name == "img") {
                ++imgCount;
            }
            continue;
        }

        if (skipHead || skipStyle || skipScript || skipSvg) {
            ++i;
            continue;
        }

        if (xhtml[i] == '&') {
            size_t semi = i + 1;
            while (semi < len && semi - i <= 12 && xhtml[semi] != ';' && xhtml[semi] != '<') {
                ++semi;
            }
            if (semi < len && xhtml[semi] == ';') {
                const uint32_t cp = decodeEntityCodepoint(xhtml + i + 1, semi - i - 1);
                if (cp != 0) {
                    pushTextChar(cp);
                    i = semi + 1;
                    continue;
                }
            }
        }

        // Decode UTF-8 byte sequence from XHTML text node.
        const uint8_t b0 = static_cast<uint8_t>(xhtml[i++]);
        if (b0 < 0x80) {
            pushTextChar(b0);
        } else {
            const int tails = (b0 >= 0xf0 && b0 <= 0xf4) ? 3 :
                              (b0 >= 0xe0 && b0 < 0xf0) ? 2 :
                              (b0 >= 0xc2 && b0 < 0xe0) ? 1 : 0;
            if (!tails) {
                pushTextChar(0xfffd);
            } else {
                uint32_t cp = b0 & (0x7fu >> (tails + 1));
                bool ok = true;
                for (int t = 0; t < tails; ++t) {
                    if (i >= len || (static_cast<uint8_t>(xhtml[i]) & 0xc0) != 0x80) {
                        ok = false;
                        break;
                    }
                    cp = (cp << 6) | (static_cast<uint8_t>(xhtml[i++]) & 0x3fu);
                }
                pushTextChar(ok ? cp : 0xfffd);
            }
        }
    }

    // Trim trailing whitespace/newlines.
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) {
        out.pop_back();
    }
    if (out.empty() && imgCount > 0) {
        out = "[插图页]";
    }
}

bool Book::loadChapterText(size_t spineIndex, std::string &outText) const {
    outText.clear();
    if (spineIndex >= spine_.size()) return false;
    std::vector<uint8_t> raw;
    if (!readEntry(spine_[spineIndex].path, raw, 2 * 1024 * 1024)) return false;
    extractChapterText(reinterpret_cast<const char *>(raw.data()), raw.size(), outText);
    return true;
}

bool extractMetadataAndCover(const std::string &filePath, std::string &outTitle,
                             std::vector<uint8_t> &outCoverBytes,
                             size_t maxCoverBytes) {
    outTitle.clear();
    outCoverBytes.clear();
    Book b;
    if (!b.open(filePath)) return false;
    outTitle = b.title();
    b.readCover(outCoverBytes, maxCoverBytes);
    return true;
}

} // namespace epub
