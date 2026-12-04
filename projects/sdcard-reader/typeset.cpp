#include "typeset.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace typeset {
namespace {

enum class CharKind : uint8_t {
    cjk,
    latinWord,
    space,
    breakAfterDash,
    softHyphen,
    closeFullPunct,
    openFullPunct,
    otherNoStart,
    otherNoEnd,
    other,
};

struct Item {
    uint32_t cp;
    long byteStart;
    long byteEnd;
    font::Glyph glyph;
    int baseAdvance;
    int advance;      // after punctuation kerning & CJK-Latin spacing
    int inkRight;     // visual ink right edge within cell (scaled)
    int inkLeft;      // visual ink left edge within cell (scaled)
    CharKind kind;
    bool noStart;
    bool noEnd;
};

bool isCloseFullPunct(uint32_t c) {
    switch (c) {
    case 0x3001: // 、
    case 0x3002: // 。
    case 0x3009: // 〉
    case 0x300b: // 》
    case 0x300d: // 」
    case 0x300f: // 』
    case 0x3011: // 】
    case 0x3015: // 〕
    case 0x3017: // 〗
    case 0x2019: // ’
    case 0x201d: // ”
    case 0xff01: // ！
    case 0xff09: // ）
    case 0xff0c: // ，
    case 0xff0e: // ．
    case 0xff1a: // ：
    case 0xff1b: // ；
    case 0xff1f: // ？
    case 0xff3d: // ］
    case 0xff5d: // ｝
        return true;
    default:
        return false;
    }
}

bool isOpenFullPunct(uint32_t c) {
    switch (c) {
    case 0x3008: // 〈
    case 0x300a: // 《
    case 0x300c: // 「
    case 0x300e: // 『
    case 0x3010: // 【
    case 0x3014: // 〔
    case 0x3016: // 〖
    case 0x2018: // ‘
    case 0x201c: // “
    case 0xff08: // （
    case 0xff3b: // ［
    case 0xff5b: // ｛
        return true;
    default:
        return false;
    }
}

bool isNoLineStart(uint32_t c) {
    if (isCloseFullPunct(c)) return true;
    switch (c) {
    case 0x2026: // …
    case 0x2014: // —
    case 0x2013: // –
    case 0x2015: // ―
    case 0x00b7: // ·
    case 0x2022: // •
    case 0xff5e: // ～
    case 0x00bb: // »
    case ',':
    case '.':
    case ';':
    case ':':
    case '!':
    case '?':
    case ')':
    case ']':
    case '}':
    case '%':
    case '-':
    case '/':
        return true;
    default:
        return false;
    }
}

bool isNoLineEnd(uint32_t c) {
    if (isOpenFullPunct(c)) return true;
    switch (c) {
    case '(':
    case '[':
    case '{':
    case '$':
    case 0x00a3: // £
    case 0x20ac: // €
    case 0x00a5: // ¥
    case 0xffe5: // ￥
    case 0x00ab: // «
        return true;
    default:
        return false;
    }
}

bool isLatinLetter(uint32_t c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z')) return true;
    if (c >= 0x00c0 && c <= 0x00ff && c != 0x00d7 && c != 0x00f7) return true;
    if (c >= 0x0100 && c <= 0x017f) return true;
    return false;
}

bool isBreakAfterDash(uint32_t c) {
    return c == '-' || c == '/' || c == 0x2010 || c == 0x2013 || c == 0x2014;
}

bool isLatinWordChar(uint32_t c) {
    if (isLatinLetter(c) || (c >= '0' && c <= '9')) return true;
    return c == '\'' || c == '_' || c == '+';
}

bool isCjkChar(uint32_t c) {
    return (c >= 0x4e00 && c <= 0x9fff) ||
           (c >= 0x3400 && c <= 0x4dbf) ||
           (c >= 0x3040 && c <= 0x30ff) ||
           (c >= 0xf900 && c <= 0xfaff);
}

bool isLeadingWhitespace(uint32_t c) {
    return c == ' ' || c == '\t' || c == 0x3000 || c == 0xfeff;
}

bool isAsciiVowel(char c) {
    switch (c) {
    case 'a': case 'e': case 'i': case 'o': case 'u': case 'y':
        return true;
    default:
        return false;
    }
}

bool isDigraph(char a, char b) {
    return (a == 't' && b == 'h') || (a == 'c' && b == 'h') ||
           (a == 's' && b == 'h') || (a == 'p' && b == 'h') ||
           (a == 'w' && b == 'h') || (a == 'q' && b == 'u') ||
           (a == 'c' && b == 'k') || (a == 'n' && b == 'g') ||
           (a == 'g' && b == 'h') || (a == 't' && b == 'r') ||
           (a == 'd' && b == 'r') || (a == 'p' && b == 'r') ||
           (a == 'b' && b == 'r') || (a == 'c' && b == 'r') ||
           (a == 'g' && b == 'r') || (a == 'f' && b == 'r') ||
           (a == 's' && (b == 't' || b == 'p' || b == 'c' || b == 'k'));
}

// Lightweight English hyphenation splitter for long alphabetic words (>= 8 letters).
// Returns candidate character offsets (within word[0..len]) where a hyphen may be inserted.
void findEnglishHyphenPoints(const std::vector<Item> &buf, size_t wordStart, size_t wordEnd,
                             std::vector<size_t> &splits) {
    splits.clear();
    const size_t len = wordEnd - wordStart;
    if (len < 8 || len > 40) return;

    char w[44];
    for (size_t i = 0; i < len; ++i) {
        const uint32_t cp = buf[wordStart + i].cp;
        if (cp >= 'A' && cp <= 'Z') w[i] = static_cast<char>(cp + 32);
        else if (cp >= 'a' && cp <= 'z') w[i] = static_cast<char>(cp);
        else return; // Only auto-hyphenate pure ASCII alphabetic words.
    }
    w[len] = '\0';

    bool ok[44]{};

    // Common English prefixes (min 3 letters left, min 3 right).
    static constexpr const char *prefixes[] = {
        "counter", "inter", "trans", "under", "super", "after", "over",
        "anti", "auto", "down", "fore", "mega", "meta", "micro", "multi",
        "semi", "sub", "pre", "pro", "con", "com", "dis", "mis", "non", "out",
    };
    for (const char *p : prefixes) {
        const size_t pl = std::strlen(p);
        if (pl >= 3 && len >= pl + 3 && std::memcmp(w, p, pl) == 0) {
            ok[pl] = true;
        }
    }

    // Common English suffixes.
    static constexpr const char *suffixes[] = {
        "ation", "ition", "tion", "sion", "ment", "ness", "able", "ible",
        "less", "ally", "ical", "ward", "ship", "hood", "ance", "ence",
        "ful", "ing", "ous", "ive", "ity", "ize", "ise",
    };
    for (const char *s : suffixes) {
        const size_t sl = std::strlen(s);
        if (sl >= 3 && len >= sl + 3 && std::memcmp(w + len - sl, s, sl) == 0) {
            ok[len - sl] = true;
        }
    }

    // VC-CV syllable boundary rule (e.g., "dif-fer", "hap-pen", "con-sid-er").
    for (size_t i = 3; i + 3 <= len; ++i) {
        const bool vPrev = isAsciiVowel(w[i - 2]);
        const bool cLeft = !isAsciiVowel(w[i - 1]);
        const bool cRight = !isAsciiVowel(w[i]);
        const bool vNext = isAsciiVowel(w[i + 1]);
        if (vPrev && cLeft && cRight && vNext && !isDigraph(w[i - 1], w[i])) {
            ok[i] = true;
        }
    }

    // Ensure both sides of every split contain at least one vowel.
    for (size_t i = 3; i + 3 <= len; ++i) {
        if (!ok[i]) continue;
        bool leftV = false, rightV = false;
        for (size_t a = 0; a < i; ++a) if (isAsciiVowel(w[a])) { leftV = true; break; }
        for (size_t b = i; b < len; ++b) if (isAsciiVowel(w[b])) { rightV = true; break; }
        if (leftV && rightV) splits.push_back(wordStart + i);
    }
}

CharKind classify(uint32_t c) {
    if (c == ' ' || c == '\t') return CharKind::space;
    if (c == 0x00ad) return CharKind::softHyphen;
    if (isBreakAfterDash(c)) return CharKind::breakAfterDash;
    if (isCloseFullPunct(c)) return CharKind::closeFullPunct;
    if (isOpenFullPunct(c)) return CharKind::openFullPunct;
    if (isNoLineStart(c)) return CharKind::otherNoStart;
    if (isNoLineEnd(c)) return CharKind::otherNoEnd;
    if (isLatinWordChar(c)) return CharKind::latinWord;
    if (isCjkChar(c)) return CharKind::cjk;
    return CharKind::other;
}

const font::Pack *selectPack(const FontSet &fonts, int fontSize) {
    if (fonts.custom) return fonts.custom;
    if (fontSize <= 24 && fonts.ui24) return fonts.ui24;
    if (fonts.body30) return fonts.body30;
    return fonts.ui24;
}

font::Glyph resolveGlyph(const font::Pack *pack, uint32_t cp) {
    font::Glyph g{};
    if (!pack) return g;
    if (font::lookup(*pack, cp, g)) return g;
    if (font::lookup(*pack, 0x25a1, g)) return g; // □
    font::lookup(*pack, '?', g);
    return g;
}

// Unified byte stream for FILE* (large TXT files) and in-memory UTF-8 chapter buffers (EPUB).
struct TextSource {
    FILE *file = nullptr;
    const uint8_t *mem = nullptr;
    size_t memLen = 0;
    size_t memPos = 0;

    void clearErr() {
        if (file) std::clearerr(file);
    }

    bool seek(long pos) {
        if (pos < 0) return false;
        if (file) return std::fseek(file, pos, SEEK_SET) == 0;
        memPos = std::min(static_cast<size_t>(pos), memLen);
        return true;
    }

    long tell() const {
        if (file) return std::ftell(file);
        return static_cast<long>(memPos);
    }

    int getByte() {
        if (file) return std::fgetc(file);
        if (memPos >= memLen) return EOF;
        return static_cast<int>(mem[memPos++]);
    }

    void ungetByte(int c) {
        if (c == EOF) return;
        if (file) std::ungetc(c, file);
        else if (memPos > 0) --memPos;
    }

    bool readExact(unsigned char *dst, size_t n) {
        if (file) return std::fread(dst, 1, n, file) == n;
        if (memPos + n > memLen) return false;
        std::memcpy(dst, mem + memPos, n);
        memPos += n;
        return true;
    }

    bool hasError() const {
        return file ? (std::ferror(file) != 0) : false;
    }

    int readUtf8() {
        int c = getByte();
        if (c < 128) return c;
        const int tails = (c >= 0xf0 && c <= 0xf4) ? 3 :
                          (c >= 0xe0 && c < 0xf0) ? 2 :
                          (c >= 0xc2 && c < 0xe0) ? 1 : 0;
        if (!tails) return 0xfffd;
        unsigned code = static_cast<unsigned>(c) & (0x7fu >> (tails + 1));
        for (int i = 0; i < tails; ++i) {
            c = getByte();
            if (c < 0 || (c & 0xc0) != 0x80) {
                if (c >= 0) ungetByte(c);
                return 0xfffd;
            }
            code = (code << 6) | static_cast<unsigned>(c & 0x3f);
        }
        return static_cast<int>(code);
    }
};

// Detect whether startOffset begins a new paragraph (start of file, right after BOM,
// or preceded only by optional horizontal whitespace after CR/LF).
bool isParagraphStartOffset(TextSource &src, long startOffset) {
    if (startOffset <= 0) return true;
    long probe = startOffset;
    int steps = 0;
    while (probe > 0 && steps < 64) {
        if (probe == 3) {
            if (src.seek(0)) {
                unsigned char b[3]{};
                if (src.readExact(b, 3) &&
                    b[0] == 0xef && b[1] == 0xbb && b[2] == 0xbf) {
                    return true;
                }
            }
        }
        if (!src.seek(probe - 1)) return false;
        const int prev = src.getByte();
        if (prev == '\n' || prev == '\r') return true;
        if (prev == ' ' || prev == '\t') {
            --probe;
            ++steps;
            continue;
        }
        // Check for UTF-8 ideographic space U+3000 (E3 80 80).
        if (prev == 0x80 && probe >= 3) {
            if (src.seek(probe - 3)) {
                unsigned char u[3]{};
                if (src.readExact(u, 3) &&
                    u[0] == 0xe3 && u[1] == 0x80 && u[2] == 0x80) {
                    probe -= 3;
                    ++steps;
                    continue;
                }
            }
        }
        return false;
    }
    return probe == 0;
}

// Lightweight chapter heading detector for standalone short lines (<= 36 codepoints).
bool looksLikeChapterHeading(const std::vector<Item> &items) {
    if (items.empty() || items.size() > 36) return false;
    // Do not treat lines ending with normal sentence punctuation as headings.
    const uint32_t last = items.back().cp;
    if (last == 0x3002 || last == 0xff0c || last == 0xff1b || last == ',' || last == ';') {
        return false;
    }

    // Check "第 ... 章/回/节/卷/部/篇/幕/集/话"
    if (items[0].cp == 0x7b2c) { // 第
        const size_t limit = std::min<size_t>(items.size(), 12);
        for (size_t i = 1; i < limit; ++i) {
            const uint32_t c = items[i].cp;
            if (c == 0x7ae0 || c == 0x56de || c == 0x8282 || c == 0x5377 ||
                c == 0x90e8 || c == 0x7bc7 || c == 0x5e55 || c == 0x96c6 || c == 0x8bdd) {
                return true;
            }
        }
    }

    // Check English chapter/section labels.
    auto startsAscii = [&](const char *prefix) -> bool {
        const size_t n = std::strlen(prefix);
        if (items.size() < n) return false;
        for (size_t i = 0; i < n; ++i) {
            uint32_t a = items[i].cp;
            if (a >= 'A' && a <= 'Z') a += 32;
            uint32_t b = static_cast<unsigned char>(prefix[i]);
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) return false;
        }
        return true;
    };
    if (startsAscii("chapter ") || startsAscii("part ") || startsAscii("section ") ||
        startsAscii("book ") || startsAscii("prologue") || startsAscii("epilogue") ||
        startsAscii("preface") || startsAscii("foreword") || startsAscii("afterword") ||
        startsAscii("introduction")) {
        return true;
    }

    // Check standalone Roman numerals (I, II, III, IV, ... up to 7 chars, optional dot).
    if (items.size() <= 8) {
        bool allRoman = true;
        int romanCount = 0;
        for (size_t i = 0; i < items.size(); ++i) {
            const uint32_t c = items[i].cp;
            if (c == 'I' || c == 'V' || c == 'X' || c == 'L' || c == 'C') {
                ++romanCount;
            } else if (c == '.' && i + 1 == items.size() && romanCount > 0) {
                continue;
            } else {
                allRoman = false;
                break;
            }
        }
        if (allRoman && romanCount > 0) return true;
    }

    // Check common short Chinese section titles.
    if (items.size() <= 12 && items.size() >= 2) {
        const uint32_t c0 = items[0].cp, c1 = items[1].cp;
        if ((c0 == 0x5e8f && (c1 == 0x8a00 || c1 == 0x5e55)) || // 序言 / 序幕
            (c0 == 0x524d && c1 == 0x8a00) ||                   // 前言
            (c0 == 0x5f15 && c1 == 0x5b50) ||                   // 引子
            (c0 == 0x6954 && c1 == 0x5b50) ||                   // 楔子
            (c0 == 0x5c3e && c1 == 0x58f0) ||                   // 尾声
            (c0 == 0x540e && c1 == 0x8bb0) ||                   // 后记
            (c0 == 0x76ee && c1 == 0x5f55) ||                   // 目录
            (c0 == 0x756a && c1 == 0x5916)) {                   // 番外
            return true;
        }
    }
    return false;
}

} // namespace

PageMetrics computeMetrics(int width, int height, const ReadingStyle &style) {
    const bool landscape = width > height;
    const int fontSize = style.fontSize();
    const uint8_t sp = style.spacingIndex < 3 ? style.spacingIndex : kDefaultSpacingIndex;

    PageMetrics m{};
    m.fontSize = fontSize;
    m.marginX = landscape ? 44 : 30;
    m.headerHeight = style.showHeader ? 46 : 0;
    m.marginTop = style.showHeader ? (landscape ? 62 : 68) : (landscape ? 30 : 34);
    m.marginBottom = landscape ? 26 : 32;
    m.cellHeight = (fontSize * 38 + 15) / 30;
    m.contentWidth = width - 2 * m.marginX;

    if (sp == 0) {
        m.linePitch = (fontSize * 155 + 50) / 100;
        m.paraGap = (fontSize * 20 + 50) / 100;
    } else if (sp == 2) {
        m.linePitch = fontSize * 2;
        m.paraGap = (fontSize * 44 + 50) / 100;
    } else {
        m.linePitch = (fontSize * 175 + 50) / 100;
        m.paraGap = (fontSize * 32 + 50) / 100;
    }
    return m;
}

int readUtf8File(FILE *f) {
    int c = std::fgetc(f);
    if (c < 128) return c;
    const int tails = (c >= 0xf0 && c <= 0xf4) ? 3 :
                      (c >= 0xe0 && c < 0xf0) ? 2 :
                      (c >= 0xc2 && c < 0xe0) ? 1 : 0;
    if (!tails) return 0xfffd;
    unsigned code = static_cast<unsigned>(c) & (0x7fu >> (tails + 1));
    for (int i = 0; i < tails; ++i) {
        c = std::fgetc(f);
        if (c < 0 || (c & 0xc0) != 0x80) {
            if (c >= 0) std::ungetc(c, f);
            return 0xfffd;
        }
        code = (code << 6) | static_cast<unsigned>(c & 0x3f);
    }
    return static_cast<int>(code);
}

long layoutSource(TextSource &src, long startOffset, int width, int height,
                  const ReadingStyle &style, const FontSet &fonts,
                  bool paint, const DrawCallbacks &draw) {
    const font::Pack *pack = selectPack(fonts, style.fontSize());
    if (!pack) return -1;

    const PageMetrics m = computeMetrics(width, height, style);
    const int maxY = height - m.marginBottom;
    const int cjkLatinGap = std::max(3, (m.fontSize * 15 + 50) / 100);
    const font::Glyph hyphenGlyph = resolveGlyph(pack, '-');
    const int hyphenAdvance = font::scaledAdvance(hyphenGlyph, m.fontSize);

    // Slightly tighter book-like leading for pure English prose paragraphs.
    const uint8_t sp = style.spacingIndex < 3 ? style.spacingIndex : kDefaultSpacingIndex;
    const int englishLinePitch = (sp == 0) ? ((m.fontSize * 138 + 50) / 100)
                               : (sp == 2) ? ((m.fontSize * 174 + 50) / 100)
                                           : ((m.fontSize * 154 + 50) / 100);
    const int englishParaGap = (sp == 0) ? ((m.fontSize * 18 + 50) / 100)
                             : (sp == 2) ? ((m.fontSize * 38 + 50) / 100)
                                         : ((m.fontSize * 26 + 50) / 100);

    src.clearErr();
    bool atParaStart = isParagraphStartOffset(src, startOffset);
    bool prevWasHeading = false;
    if (!src.seek(startOffset)) return -1;

    int y = m.marginTop;
    int linesPainted = 0;
    long cursor = startOffset;
    bool hitEof = false;

    std::vector<Item> buf;
    buf.reserve(128);
    std::vector<size_t> hyphSplits;
    hyphSplits.reserve(8);

    while (y + m.cellHeight <= maxY) {
        if (!src.seek(cursor)) return -1;
        const long lineRawStart = cursor;
        bool explicitHeading = false;

        // When starting a paragraph, collapse empty lines and skip messy leading indentation
        // so every paragraph gets clean, uniform typography.
        if (atParaStart) {
            for (;;) {
                const long pos = src.tell();
                int c = src.readUtf8();
                if (c == EOF) {
                    hitEof = true;
                    cursor = pos;
                    break;
                }
                if (c == '\r') {
                    int nxt = src.getByte();
                    if (nxt != EOF && nxt != '\n') src.ungetByte(nxt);
                    continue;
                }
                if (c == 0x1e) {
                    explicitHeading = true;
                    continue;
                }
                if (c == '\n' || isLeadingWhitespace(static_cast<uint32_t>(c))) {
                    if (c == '\n') explicitHeading = false;
                    continue;
                }
                cursor = pos;
                if (!src.seek(cursor)) return -1;
                break;
            }
            if (hitEof) break;
        }

        // Read candidate items for one visual line (up to newline, EOF, or generous width cap).
        buf.clear();
        bool reachedNewline = false;
        bool reachedEof = false;
        long afterNewline = cursor;
        int accumWidth = 0;
        const int readWidthCap = m.contentWidth + m.fontSize * 8;

        while (buf.size() < 128 && accumWidth < readWidthCap) {
            const long charStart = src.tell();
            int c = src.readUtf8();
            if (c == EOF) {
                reachedEof = true;
                afterNewline = charStart;
                break;
            }
            if ((c == 0xfeff && charStart == 0) || c == 0x1e) continue;
            if (c == '\r') {
                int nxt = src.getByte();
                if (nxt != EOF && nxt != '\n') src.ungetByte(nxt);
                reachedNewline = true;
                afterNewline = src.tell();
                break;
            }
            if (c == '\n') {
                reachedNewline = true;
                afterNewline = src.tell();
                break;
            }
            const long charEnd = src.tell();
            const uint32_t cp = static_cast<uint32_t>(c == '\t' ? ' ' : c);

            // Collapse repeated ASCII spaces inside prose to a single space.
            if (cp == ' ' && !buf.empty() && buf.back().kind == CharKind::space) {
                buf.back().byteEnd = charEnd;
                continue;
            }

            Item it{};
            it.cp = cp;
            it.byteStart = charStart;
            it.byteEnd = charEnd;
            it.kind = classify(cp);
            it.noStart = isNoLineStart(cp);
            it.noEnd = isNoLineEnd(cp);

            if (it.kind == CharKind::softHyphen) {
                it.baseAdvance = 0;
                it.advance = 0;
                it.inkLeft = 0;
                it.inkRight = 0;
            } else {
                it.glyph = resolveGlyph(pack, cp);
                it.baseAdvance = font::scaledAdvance(it.glyph, m.fontSize);
                if (cp == ' ') {
                    it.baseAdvance = std::max(it.baseAdvance, (m.fontSize * 27 + 50) / 100);
                }
                it.advance = it.baseAdvance;
                const float scale = static_cast<float>(m.fontSize) /
                                    static_cast<float>(std::max<uint16_t>(1, it.glyph.nominalSize));
                if (it.glyph.width > 0) {
                    it.inkLeft = static_cast<int>(it.glyph.xOffset * scale);
                    it.inkRight = static_cast<int>((it.glyph.xOffset + it.glyph.width) * scale + 0.5f);
                } else {
                    it.inkLeft = 0;
                    it.inkRight = it.baseAdvance;
                }
            }

            accumWidth += it.baseAdvance;
            buf.push_back(it);
        }

        if (buf.empty()) {
            if (reachedEof) { hitEof = true; break; }
            cursor = afterNewline;
            atParaStart = true;
            continue;
        }

        // Trim trailing whitespace before newline on paragraph end.
        if (reachedNewline || reachedEof) {
            while (!buf.empty() && buf.back().kind == CharKind::space) {
                buf.pop_back();
            }
            if (buf.empty()) {
                if (reachedEof) { hitEof = true; break; }
                cursor = afterNewline;
                atParaStart = true;
                continue;
            }
        }

        // Detect whether this line/paragraph is pure English/Latin prose (no CJK characters).
        int cjkCount = 0, latinCount = 0;
        for (const auto &it : buf) {
            if (it.kind == CharKind::cjk) ++cjkCount;
            else if (isLatinLetter(it.cp)) ++latinCount;
        }
        const bool isEnglishLine = (cjkCount == 0 && latinCount >= 3);

        // Apply consecutive full-width punctuation kerning & CJK-Latin micro-spacing.
        for (size_t i = 0; i + 1 < buf.size(); ++i) {
            const CharKind a = buf[i].kind;
            const CharKind b = buf[i + 1].kind;
            if (!isEnglishLine && a == CharKind::closeFullPunct &&
                (b == CharKind::closeFullPunct || b == CharKind::openFullPunct)) {
                const int minTight = std::max(buf[i].inkRight + 2, (buf[i].baseAdvance * 55) / 100);
                buf[i].advance = std::min(buf[i].baseAdvance,
                                          std::max(minTight, (buf[i].baseAdvance * 62) / 100));
            } else if ((a == CharKind::cjk && b == CharKind::latinWord) ||
                       (a == CharKind::latinWord && b == CharKind::cjk)) {
                buf[i].advance = buf[i].baseAdvance + cjkLatinGap;
            }
        }

        // Check for standalone short chapter heading (explicit EPUB <h1>-<h3> or heuristic).
        const bool isHeading = atParaStart && (reachedNewline || reachedEof) &&
                               (explicitHeading ? (buf.size() <= 64) : looksLikeChapterHeading(buf));
        if (isHeading) {
            const int preGap = linesPainted > 0 ? (m.fontSize / 3) : 0;
            const int headingMaxW = std::max(m.fontSize * 4, m.contentWidth - 14);
            const int headingPitch = (m.fontSize * 135 + 50) / 100;

            // Wrap long headings cleanly at word/dash boundaries (up to 3 lines).
            struct HeadingSpan { size_t start, end; };
            std::vector<HeadingSpan> hLines;
            size_t pos = 0;
            while (pos < buf.size() && hLines.size() < 3) {
                while (pos < buf.size() && buf[pos].kind == CharKind::space) ++pos;
                if (pos >= buf.size()) break;
                int w = 0;
                size_t end = pos;
                size_t lastBreak = pos;
                while (end < buf.size()) {
                    const int adv = buf[end].advance;
                    if (end > pos && w + adv > headingMaxW) break;
                    w += adv;
                    ++end;
                    if (buf[end - 1].kind == CharKind::space ||
                        buf[end - 1].kind == CharKind::breakAfterDash ||
                        buf[end - 1].kind == CharKind::cjk) {
                        lastBreak = end;
                    }
                }
                if (end < buf.size() && lastBreak > pos && hLines.size() + 1 < 3) {
                    end = lastBreak;
                }
                size_t trimEnd = end;
                while (trimEnd > pos && buf[trimEnd - 1].kind == CharKind::space) --trimEnd;
                hLines.push_back({pos, trimEnd});
                pos = end;
            }
            const int numHLines = std::max(1, static_cast<int>(hLines.size()));
            const int headingTotalH = (numHLines - 1) * headingPitch + m.cellHeight;

            // Orphan heading protection: ensure at least one body line can fit after the heading.
            if (linesPainted > 0 &&
                y + preGap + headingTotalH + m.paraGap + m.cellHeight > maxY) {
                cursor = lineRawStart;
                break;
            }
            y += preGap;
            if (paint && draw.plot) {
                if (draw.fillRect) {
                    const int singleBarH = std::max(18, (m.fontSize * 92) / 100);
                    const int barY = y + std::max(0, (m.cellHeight - singleBarH) / 2 - 2);
                    const int barH = (numHLines - 1) * headingPitch + singleBarH;
                    draw.fillRect(m.marginX, barY, 4, barH, 0x10, draw.ctx);
                }
                for (size_t ln = 0; ln < hLines.size(); ++ln) {
                    const int ly = y + static_cast<int>(ln) * headingPitch;
                    int penX = m.marginX + 14;
                    for (size_t i = hLines[ln].start; i < hLines[ln].end; ++i) {
                        if (buf[i].kind == CharKind::softHyphen) continue;
                        if (penX + buf[i].baseAdvance > width - m.marginX) break;
                        font::drawScaled(buf[i].glyph, penX, ly, m.fontSize, !buf[i].glyph.compressed,
                                         draw.plot, draw.ctx);
                        penX += buf[i].advance;
                    }
                }
            }
            y += (numHLines - 1) * headingPitch + m.linePitch + m.paraGap;
            linesPainted += numHLines;
            cursor = afterNewline;
            atParaStart = true;
            prevWasHeading = true;
            if (reachedEof) { hitEof = true; break; }
            continue;
        }

        // Standard prose line layout.
        // Western books: no indent immediately after chapter heading, ~1.25em on subsequent paragraphs.
        // Chinese books: uniform 2em paragraph indent.
        int indent = 0;
        if (atParaStart) {
            if (isEnglishLine) {
                indent = prevWasHeading ? 0 : ((m.fontSize * 125 + 50) / 100);
            } else {
                indent = m.fontSize * 2;
            }
        }
        const int lineLeft = m.marginX + indent;
        const int availWidth = m.contentWidth - indent;

        // Slight optical pull-left when a CJK line begins with an opening full-width bracket/quote.
        int opticalLeadPull = 0;
        if (!isEnglishLine && buf[0].kind == CharKind::openFullPunct && buf[0].inkLeft > 4) {
            opticalLeadPull = std::min(buf[0].inkLeft / 2, m.fontSize / 4);
        }

        auto measureCount = [&](size_t n, bool appendHyphen = false) -> int {
            if (n == 0) return appendHyphen ? hyphenAdvance : 0;
            int w = -opticalLeadPull;
            for (size_t i = 0; i + 1 < n; ++i) w += buf[i].advance;
            const Item &last = buf[n - 1];
            if (!appendHyphen && !isEnglishLine &&
                last.kind == CharKind::closeFullPunct && last.inkRight < last.baseAdvance) {
                const int trailBlank = last.baseAdvance - last.inkRight;
                w += last.baseAdvance - (trailBlank * 55) / 100;
            } else {
                w += last.baseAdvance;
            }
            if (appendHyphen) w += hyphenAdvance;
            return w;
        };

        // Greedy fit.
        size_t count = 0;
        while (count < buf.size()) {
            const int wNext = measureCount(count + 1);
            if (count > 0 && wNext > availWidth) break;
            ++count;
        }

        bool isParaEnd = (count == buf.size()) && (reachedNewline || reachedEof);
        bool drawTrailingHyphen = false;

        if (!isParaEnd) {
            // 1. Atomic English/Latin word wrap (respecting soft hyphens, explicit hyphens/dashes,
            //    and automatic long-word hyphenation).
            auto isWordPart = [&](size_t idx) -> bool {
                const CharKind k = buf[idx].kind;
                return k == CharKind::latinWord || k == CharKind::softHyphen;
            };
            if (count < buf.size() && isWordPart(count - 1) && isWordPart(count)) {
                size_t wordStart = count - 1;
                while (wordStart > 0 && isWordPart(wordStart - 1)) --wordStart;
                size_t wordEnd = count;
                while (wordEnd < buf.size() && isWordPart(wordEnd)) ++wordEnd;

                // First preference: break at an explicit soft hyphen (U+00AD) inside the word.
                size_t softSplit = 0;
                for (size_t k = count; k > wordStart; --k) {
                    if (buf[k - 1].kind == CharKind::softHyphen &&
                        measureCount(k, true) <= availWidth) {
                        softSplit = k;
                        break;
                    }
                }
                if (softSplit > 0) {
                    count = softSplit;
                    drawTrailingHyphen = true;
                } else {
                    // Check whether wrapping the whole word leaves excessive slack (> 22% of line).
                    size_t fallbackCount = wordStart;
                    while (fallbackCount > 1 && buf[fallbackCount - 1].kind == CharKind::space) {
                        --fallbackCount;
                    }
                    const int slackIfWrapped = (wordStart > 0) ? (availWidth - measureCount(fallbackCount))
                                                               : availWidth;
                    bool hyphenated = false;
                    if (isEnglishLine && slackIfWrapped > (availWidth * 22) / 100) {
                        findEnglishHyphenPoints(buf, wordStart, wordEnd, hyphSplits);
                        for (auto it = hyphSplits.rbegin(); it != hyphSplits.rend(); ++it) {
                            const size_t spIdx = *it;
                            if (spIdx <= count && measureCount(spIdx, true) <= availWidth) {
                                count = spIdx;
                                drawTrailingHyphen = true;
                                hyphenated = true;
                                break;
                            }
                        }
                    }
                    if (!hyphenated && wordStart > 0) {
                        count = wordStart;
                    }
                }
            }

            // Keep multi-dash runs (e.g. "——") together as an indivisible unit.
            if (!drawTrailingHyphen && count > 1 && count < buf.size() &&
                buf[count - 1].kind == CharKind::breakAfterDash &&
                buf[count].kind == CharKind::breakAfterDash &&
                buf[count - 1].cp == buf[count].cp) {
                size_t dashStart = count - 1;
                while (dashStart > 0 && buf[dashStart - 1].cp == buf[count].cp) --dashStart;
                if (dashStart > 0) count = dashStart;
            }

            // 2. Line-start kinsoku: keep closing/separator punctuation off the start of next line.
            if (!drawTrailingHyphen && count < buf.size() && buf[count].noStart) {
                const Item &nextItem = buf[count];
                const int wWithNext = measureCount(count + 1);
                const bool canSqueeze = !isEnglishLine &&
                                        (nextItem.kind == CharKind::closeFullPunct ||
                                         nextItem.kind == CharKind::otherNoStart) &&
                                        wWithNext <= availWidth + (m.fontSize * 38) / 100;
                if (canSqueeze) {
                    ++count;
                } else {
                    int pulls = 0;
                    while (count > 1 && pulls < 2 && buf[count].noStart) {
                        --count;
                        ++pulls;
                    }
                    // If pulling back landed inside a Latin word, pull back to word start.
                    if (count > 1 && count < buf.size() &&
                        isWordPart(count - 1) && isWordPart(count)) {
                        size_t ws = count - 1;
                        while (ws > 0 && isWordPart(ws - 1)) --ws;
                        if (ws > 0) count = ws;
                    }
                }
            }

            // 3. Line-end kinsoku: never strand an opening quote/bracket at the end of a line.
            if (!drawTrailingHyphen) {
                while (count > 1 && buf[count - 1].noEnd) {
                    --count;
                }
            }

            if (count == buf.size() && (reachedNewline || reachedEof)) {
                isParaEnd = true;
                drawTrailingHyphen = false;
            }
        }

        // Advance past any trailing ASCII spaces on a soft-wrapped line.
        size_t drawCount = count;
        long nextCursor = 0;
        if (isParaEnd) {
            nextCursor = afterNewline;
        } else {
            size_t consumeCount = count;
            while (consumeCount < buf.size() && buf[consumeCount].kind == CharKind::space) {
                ++consumeCount;
            }
            nextCursor = (consumeCount < buf.size()) ? buf[consumeCount].byteStart
                                                     : buf[consumeCount - 1].byteEnd;
            while (drawCount > 1 && buf[drawCount - 1].kind == CharKind::space) {
                --drawCount;
            }
        }

        // Compute horizontal justification adjustments for non-final lines.
        const int lineWidth = measureCount(drawCount, drawTrailingHyphen);
        const int slack = availWidth - lineWidth;

        int gapCount = 0;
        bool gapEligible[128]{};
        if (!isParaEnd && drawCount >= 2) {
            if (isEnglishLine) {
                // English typography: justify strictly at word spaces (and after em/en-dashes),
                // never pulling apart letters or detaching punctuation from words.
                for (size_t i = 0; i + 1 < drawCount; ++i) {
                    if (buf[i].kind == CharKind::space ||
                        (buf[i].kind == CharKind::breakAfterDash &&
                         (buf[i].cp == 0x2014 || buf[i].cp == 0x2013))) {
                        gapEligible[i] = true;
                        ++gapCount;
                    }
                }
            } else {
                for (size_t i = 0; i + 1 < drawCount; ++i) {
                    const CharKind a = buf[i].kind;
                    const CharKind b = buf[i + 1].kind;
                    const bool insideLatin = (a == CharKind::latinWord && b == CharKind::latinWord);
                    const bool attachedAsciiPunct =
                        (a == CharKind::latinWord && b == CharKind::otherNoStart) ||
                        (a == CharKind::otherNoEnd && b == CharKind::latinWord);
                    const bool tightPunct = (a == CharKind::openFullPunct) ||
                                            (b == CharKind::closeFullPunct);
                    if (!insideLatin && !attachedAsciiPunct && !tightPunct) {
                        gapEligible[i] = true;
                        ++gapCount;
                    }
                }
            }
        }

        int justifyDelta = 0;
        if (!isParaEnd && gapCount > 0) {
            if (slack > 0) {
                const int maxStretch = isEnglishLine
                                           ? std::max(m.fontSize * 3, gapCount * ((m.fontSize * 4) / 5))
                                           : std::max(m.fontSize * 2, gapCount * (m.fontSize / 3));
                if (slack <= maxStretch) {
                    justifyDelta = slack;
                }
            } else if (slack < 0 && !isEnglishLine) {
                const int maxShrink = gapCount * std::max(2, m.fontSize / 12);
                justifyDelta = -std::min(-slack, maxShrink);
            }
        }

        if (paint && draw.plot) {
            int penX = lineLeft - opticalLeadPull;
            int gapIdx = 0;
            for (size_t i = 0; i < drawCount; ++i) {
                const Item &it = buf[i];
                if (it.cp != ' ' && it.kind != CharKind::softHyphen) {
                    font::drawScaled(it.glyph, penX, y, m.fontSize, !it.glyph.compressed,
                                     draw.plot, draw.ctx);
                }
                int adv = (i + 1 < drawCount) ? it.advance : it.baseAdvance;
                if (i + 1 < drawCount && gapEligible[i] && justifyDelta != 0) {
                    const int d0 = (justifyDelta * gapIdx) / gapCount;
                    const int d1 = (justifyDelta * (gapIdx + 1)) / gapCount;
                    adv += (d1 - d0);
                    ++gapIdx;
                }
                penX += adv;
            }
            if (drawTrailingHyphen) {
                font::drawScaled(hyphenGlyph, penX, y, m.fontSize, !hyphenGlyph.compressed,
                                 draw.plot, draw.ctx);
            }
        }

        y += isEnglishLine ? englishLinePitch : m.linePitch;
        if (isParaEnd) y += isEnglishLine ? englishParaGap : m.paraGap;
        ++linesPainted;
        cursor = nextCursor;
        atParaStart = isParaEnd;
        prevWasHeading = false;

        if (isParaEnd && reachedEof) {
            hitEof = true;
            break;
        }
    }

    if (src.hasError()) return -1;
    if (hitEof) return 0;

    // Peek ahead: if only trailing whitespace/newlines remain before EOF, treat as last page.
    if (!src.seek(cursor)) return -1;
    for (;;) {
        int c = src.readUtf8();
        if (c == EOF) return 0;
        if (c != '\r' && c != '\n' && c != 0x1e && !isLeadingWhitespace(static_cast<uint32_t>(c))) {
            return cursor;
        }
    }
}

long layoutPage(FILE *book, long startOffset, int width, int height,
                const ReadingStyle &style, const FontSet &fonts,
                bool paint, const DrawCallbacks &draw) {
    if (!book) return -1;
    TextSource src{};
    src.file = book;
    return layoutSource(src, startOffset, width, height, style, fonts, paint, draw);
}

long layoutMemory(const char *data, size_t len, long startOffset, int width, int height,
                  const ReadingStyle &style, const FontSet &fonts,
                  bool paint, const DrawCallbacks &draw) {
    if (!data && len > 0) return -1;
    TextSource src{};
    src.mem = reinterpret_cast<const uint8_t *>(data);
    src.memLen = len;
    return layoutSource(src, startOffset, width, height, style, fonts, paint, draw);
}

} // namespace typeset
