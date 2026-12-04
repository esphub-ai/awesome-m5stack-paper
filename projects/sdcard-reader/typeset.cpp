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
    case 0x2015: // ―
    case 0x00b7: // ·
    case 0x2022: // •
    case 0xff5e: // ～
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
    case 0x00a5: // ¥
    case 0xffe5: // ￥
        return true;
    default:
        return false;
    }
}

bool isLatinWordChar(uint32_t c) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) return true;
    return c == '\'' || c == '-' || c == '_' || c == '+';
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

CharKind classify(uint32_t c) {
    if (c == ' ' || c == '\t') return CharKind::space;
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

// Lightweight chapter heading detector for standalone short lines (<= 28 codepoints).
bool looksLikeChapterHeading(const std::vector<Item> &items) {
    if (items.empty() || items.size() > 28) return false;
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

    // Check "Chapter " / "CHAPTER " / "Section " / "Part "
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
        startsAscii("prologue") || startsAscii("epilogue")) {
        return true;
    }

    // Check common short Chinese section titles ("序言", "前言", "引子", "楔子", "尾声", "后记", "目录", "番外")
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

    src.clearErr();
    bool atParaStart = isParagraphStartOffset(src, startOffset);
    if (!src.seek(startOffset)) return -1;

    int y = m.marginTop;
    int linesPainted = 0;
    long cursor = startOffset;
    bool hitEof = false;

    std::vector<Item> buf;
    buf.reserve(96);

    while (y + m.cellHeight <= maxY) {
        if (!src.seek(cursor)) return -1;
        const long lineRawStart = cursor;
        bool explicitHeading = false;

        // When starting a paragraph, collapse empty lines and skip messy leading indentation
        // so every paragraph gets clean, uniform 2-em typography.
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
                // Found the first visible character of this paragraph.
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
        const int readWidthCap = m.contentWidth + m.fontSize * 6;

        while (buf.size() < 96 && accumWidth < readWidthCap) {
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
            it.glyph = resolveGlyph(pack, cp);
            it.baseAdvance = font::scaledAdvance(it.glyph, m.fontSize);
            if (cp == ' ') {
                it.baseAdvance = std::max(it.baseAdvance, (m.fontSize * 30 + 50) / 100);
            }
            it.advance = it.baseAdvance;
            it.kind = classify(cp);
            it.noStart = isNoLineStart(cp);
            it.noEnd = isNoLineEnd(cp);

            const float scale = static_cast<float>(m.fontSize) /
                                static_cast<float>(std::max<uint16_t>(1, it.glyph.nominalSize));
            if (it.glyph.width > 0) {
                it.inkLeft = static_cast<int>(it.glyph.xOffset * scale);
                it.inkRight = static_cast<int>((it.glyph.xOffset + it.glyph.width) * scale + 0.5f);
            } else {
                it.inkLeft = 0;
                it.inkRight = it.baseAdvance;
            }

            accumWidth += it.baseAdvance;
            buf.push_back(it);
        }

        if (buf.empty()) {
            if (reachedEof) {
                hitEof = true;
                break;
            }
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

        // Apply consecutive full-width punctuation kerning & CJK-Latin micro-spacing.
        for (size_t i = 0; i + 1 < buf.size(); ++i) {
            const CharKind a = buf[i].kind;
            const CharKind b = buf[i + 1].kind;
            if (a == CharKind::closeFullPunct &&
                (b == CharKind::closeFullPunct || b == CharKind::openFullPunct)) {
                const int minTight = std::max(buf[i].inkRight + 2, (buf[i].baseAdvance * 55) / 100);
                buf[i].advance = std::min(buf[i].baseAdvance,
                                          std::max(minTight, (buf[i].baseAdvance * 62) / 100));
            } else if ((a == CharKind::cjk && b == CharKind::latinWord) ||
                       (a == CharKind::latinWord && b == CharKind::cjk)) {
                buf[i].advance = buf[i].baseAdvance + cjkLatinGap;
            }
        }

        // Check for standalone short chapter heading (explicit EPUB <h1>-<h3> or TXT heuristic).
        const bool isHeading = atParaStart && (reachedNewline || reachedEof) &&
                               (explicitHeading ? (buf.size() <= 32) : looksLikeChapterHeading(buf));
        if (isHeading) {
            const int preGap = linesPainted > 0 ? (m.fontSize / 3) : 0;
            // Orphan heading protection: ensure at least one body line can fit after the heading.
            if (linesPainted > 0 &&
                y + preGap + m.linePitch + m.paraGap + m.cellHeight > maxY) {
                cursor = lineRawStart;
                break;
            }
            y += preGap;
            if (paint && draw.plot) {
                if (draw.fillRect) {
                    const int barH = std::max(18, (m.fontSize * 92) / 100);
                    const int barY = y + std::max(0, (m.cellHeight - barH) / 2 - 2);
                    draw.fillRect(m.marginX, barY, 4, barH, 0x10, draw.ctx);
                }
                int penX = m.marginX + 14;
                for (size_t i = 0; i < buf.size(); ++i) {
                    if (penX + buf[i].baseAdvance > width - m.marginX) break;
                    font::drawScaled(buf[i].glyph, penX, y, m.fontSize, !buf[i].glyph.compressed,
                                     draw.plot, draw.ctx);
                    penX += buf[i].advance;
                }
            }
            y += m.linePitch + m.paraGap;
            ++linesPainted;
            cursor = afterNewline;
            atParaStart = true;
            if (reachedEof) { hitEof = true; break; }
            continue;
        }

        // Standard prose line layout.
        const int indent = atParaStart ? (m.fontSize * 2) : 0;
        const int lineLeft = m.marginX + indent;
        const int availWidth = m.contentWidth - indent;

        // Slight optical pull-left when a line begins with an opening full-width bracket/quote.
        int opticalLeadPull = 0;
        if (buf[0].kind == CharKind::openFullPunct && buf[0].inkLeft > 4) {
            opticalLeadPull = std::min(buf[0].inkLeft / 2, m.fontSize / 4);
        }

        auto measureCount = [&](size_t n) -> int {
            if (n == 0) return 0;
            int w = -opticalLeadPull;
            for (size_t i = 0; i + 1 < n; ++i) w += buf[i].advance;
            // Last item uses baseAdvance (no trailing CJK-Latin gap at line end);
            // for trailing closeFullPunct, align optically so the right margin looks flush.
            const Item &last = buf[n - 1];
            if (last.kind == CharKind::closeFullPunct && last.inkRight < last.baseAdvance) {
                const int trailBlank = last.baseAdvance - last.inkRight;
                w += last.baseAdvance - (trailBlank * 55) / 100;
            } else {
                w += last.baseAdvance;
            }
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

        if (!isParaEnd) {
            // 1. Atomic English/number word wrap: never split mid-word if avoidable.
            if (count < buf.size() &&
                buf[count - 1].kind == CharKind::latinWord &&
                buf[count].kind == CharKind::latinWord) {
                size_t wordStart = count - 1;
                while (wordStart > 0 && buf[wordStart - 1].kind == CharKind::latinWord) {
                    --wordStart;
                }
                if (wordStart > 0) count = wordStart;
            }

            // 2. Line-start kinsoku: keep closing/separator punctuation off the start of next line.
            if (count < buf.size() && buf[count].noStart) {
                const Item &nextItem = buf[count];
                const int wWithNext = measureCount(count + 1);
                // Prefer gentle squeeze/hanging for a single closing fullwidth punctuation mark.
                const bool canSqueeze = (nextItem.kind == CharKind::closeFullPunct ||
                                         nextItem.kind == CharKind::otherNoStart) &&
                                        wWithNext <= availWidth + (m.fontSize * 38) / 100;
                if (canSqueeze) {
                    ++count;
                } else {
                    // Otherwise pull the preceding character onto the next line with the punctuation.
                    int pulls = 0;
                    while (count > 1 && pulls < 2 && buf[count].noStart) {
                        --count;
                        ++pulls;
                    }
                    // If pulling back landed inside a Latin word, pull back to word start.
                    if (count > 1 && count < buf.size() &&
                        buf[count - 1].kind == CharKind::latinWord &&
                        buf[count].kind == CharKind::latinWord) {
                        size_t ws = count - 1;
                        while (ws > 0 && buf[ws - 1].kind == CharKind::latinWord) --ws;
                        if (ws > 0) count = ws;
                    }
                }
            }

            // 3. Line-end kinsoku: never strand an opening quote/bracket at the end of a line.
            while (count > 1 && buf[count - 1].noEnd) {
                --count;
            }

            // Check if squeezing brought us to paragraph end.
            if (count == buf.size() && (reachedNewline || reachedEof)) {
                isParaEnd = true;
            }
        }

        // Advance past any single trailing ASCII space on a soft-wrapped line.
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
        const int lineWidth = measureCount(drawCount);
        int slack = availWidth - lineWidth;

        // Identify expandable/compressible gaps between items i and i+1.
        int gapCount = 0;
        bool gapEligible[96]{};
        if (!isParaEnd && drawCount >= 2) {
            for (size_t i = 0; i + 1 < drawCount; ++i) {
                const CharKind a = buf[i].kind;
                const CharKind b = buf[i + 1].kind;
                // Never stretch inside a Latin word, right after an opening punct, or right before a closing punct.
                const bool insideLatin = (a == CharKind::latinWord && b == CharKind::latinWord);
                const bool tightPunct = (a == CharKind::openFullPunct) ||
                                        (b == CharKind::closeFullPunct);
                if (!insideLatin && !tightPunct) {
                    gapEligible[i] = true;
                    ++gapCount;
                }
            }
        }

        int justifyDelta = 0;
        if (!isParaEnd && gapCount > 0) {
            if (slack > 0) {
                // Cap stretching so an early English word-wrap doesn't create awkward gaps.
                const int maxStretch = std::max(m.fontSize * 2, gapCount * (m.fontSize / 3));
                if (slack <= maxStretch) {
                    justifyDelta = slack;
                }
            } else if (slack < 0) {
                // Gently compress gaps when a hanging punctuation was squeezed onto the line.
                const int maxShrink = gapCount * std::max(2, m.fontSize / 12);
                justifyDelta = -std::min(-slack, maxShrink);
            }
        }

        if (paint && draw.plot) {
            int penX = lineLeft - opticalLeadPull;
            int gapIdx = 0;
            for (size_t i = 0; i < drawCount; ++i) {
                const Item &it = buf[i];
                if (it.cp != ' ') {
                    font::drawScaled(it.glyph, penX, y, m.fontSize, !it.glyph.compressed,
                                     draw.plot, draw.ctx);
                }
                int adv = (i + 1 < drawCount) ? it.advance : it.baseAdvance;
                if (i + 1 < drawCount && gapEligible[i] && justifyDelta != 0) {
                    // Integer Bresenham distribution across eligible gaps.
                    const int d0 = (justifyDelta * gapIdx) / gapCount;
                    const int d1 = (justifyDelta * (gapIdx + 1)) / gapCount;
                    adv += (d1 - d0);
                    ++gapIdx;
                }
                penX += adv;
            }
        }

        y += m.linePitch;
        if (isParaEnd) y += m.paraGap;
        ++linesPainted;
        cursor = nextCursor;
        atParaStart = isParaEnd;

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
