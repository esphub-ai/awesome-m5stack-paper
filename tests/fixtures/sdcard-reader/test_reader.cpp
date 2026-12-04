#include "epub.h"
#include "font.h"
#include "panel.h"
#include "typeset.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
int g_fbW = 540;
int g_fbH = 960;
size_t g_pixelsDrawn = 0;

void recordPixel(int x, int y, uint8_t, uint8_t *fb) {
    assert(fb != nullptr);
    if (x >= 0 && x < g_fbW && y >= 0 && y < g_fbH) {
        const size_t idx = static_cast<size_t>(y) * static_cast<size_t>(g_fbW) + static_cast<size_t>(x);
        assert((idx >> 1) < static_cast<size_t>(540 * 960 / 2));
        fb[idx >> 1] = 0x55;
        ++g_pixelsDrawn;
    }
}
} // namespace

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t *fb) { recordPixel(x, y, color, fb); }
void epd_draw_hline(int x, int y, int length, uint8_t color, uint8_t *fb) {
    for (int i = 0; i < length; ++i) recordPixel(x + i, y, color, fb);
}
void epd_draw_vline(int x, int y, int length, uint8_t color, uint8_t *fb) {
    for (int i = 0; i < length; ++i) recordPixel(x, y + i, color, fb);
}
void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color, uint8_t *fb) {
    recordPixel(x0, y0, color, fb);
    recordPixel(x1, y1, color, fb);
}
void epd_draw_rect(EpdRect r, uint8_t color, uint8_t *fb) {
    epd_draw_hline(r.x, r.y, r.width, color, fb);
    epd_draw_hline(r.x, r.y + r.height - 1, r.width, color, fb);
    epd_draw_vline(r.x, r.y, r.height, color, fb);
    epd_draw_vline(r.x + r.width - 1, r.y, r.height, color, fb);
}
void epd_fill_rect(EpdRect r, uint8_t color, uint8_t *fb) {
    for (int dy = 0; dy < r.height; ++dy) {
        for (int dx = 0; dx < r.width; ++dx) {
            recordPixel(r.x + dx, r.y + dy, color, fb);
        }
    }
}
void epd_draw_circle(int x, int y, int r, uint8_t color, uint8_t *fb) {
    recordPixel(x - r, y, color, fb);
    recordPixel(x + r, y, color, fb);
}
void epd_fill_circle(int x, int y, int r, uint8_t color, uint8_t *fb) {
    epd_draw_circle(x, y, r, color, fb);
}

namespace {

std::vector<uint8_t> readFile(const std::string &path) {
    std::ifstream in(path, std::ios::binary);
    assert(in.good());
    return std::vector<uint8_t>((std::istreambuf_iterator<char>(in)),
                                std::istreambuf_iterator<char>());
}

void writeFile(const std::string &path, const void *data, size_t len) {
    FILE *f = std::fopen(path.c_str(), "wb");
    assert(f != nullptr);
    if (len > 0) assert(std::fwrite(data, 1, len, f) == len);
    std::fclose(f);
}

void appendLE16(std::vector<uint8_t> &v, uint16_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xff));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xff));
}
void appendLE32(std::vector<uint8_t> &v, uint32_t x) {
    v.push_back(static_cast<uint8_t>(x & 0xff));
    v.push_back(static_cast<uint8_t>((x >> 8) & 0xff));
    v.push_back(static_cast<uint8_t>((x >> 16) & 0xff));
    v.push_back(static_cast<uint8_t>((x >> 24) & 0xff));
}

struct ZipSpec {
    std::string name;
    std::string data;
    uint16_t method = 0; // 0 = stored, 8 = raw deflate (supply already-deflated bytes)
    uint32_t uncompSize = 0;
};

std::vector<uint8_t> makeZip(const std::vector<ZipSpec> &specs) {
    std::vector<uint8_t> out;
    std::vector<uint32_t> offsets;
    for (const auto &s : specs) {
        offsets.push_back(static_cast<uint32_t>(out.size()));
        const uint32_t compSz = static_cast<uint32_t>(s.data.size());
        const uint32_t uncompSz = s.method == 0 ? compSz : s.uncompSize;
        appendLE32(out, 0x04034b50u);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, s.method);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, 0);
        appendLE32(out, compSz);
        appendLE32(out, uncompSz);
        appendLE16(out, static_cast<uint16_t>(s.name.size()));
        appendLE16(out, 0);
        out.insert(out.end(), s.name.begin(), s.name.end());
        out.insert(out.end(), s.data.begin(), s.data.end());
    }
    const uint32_t cdOff = static_cast<uint32_t>(out.size());
    for (size_t i = 0; i < specs.size(); ++i) {
        const auto &s = specs[i];
        const uint32_t compSz = static_cast<uint32_t>(s.data.size());
        const uint32_t uncompSz = s.method == 0 ? compSz : s.uncompSize;
        appendLE32(out, 0x02014b50u);
        appendLE16(out, 20);
        appendLE16(out, 20);
        appendLE16(out, 0);
        appendLE16(out, s.method);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, 0);
        appendLE32(out, compSz);
        appendLE32(out, uncompSz);
        appendLE16(out, static_cast<uint16_t>(s.name.size()));
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE16(out, 0);
        appendLE32(out, 0);
        appendLE32(out, offsets[i]);
        out.insert(out.end(), s.name.begin(), s.name.end());
    }
    const uint32_t cdSize = static_cast<uint32_t>(out.size()) - cdOff;
    appendLE32(out, 0x06054b50u);
    appendLE16(out, 0);
    appendLE16(out, 0);
    appendLE16(out, static_cast<uint16_t>(specs.size()));
    appendLE16(out, static_cast<uint16_t>(specs.size()));
    appendLE32(out, cdSize);
    appendLE32(out, cdOff);
    appendLE16(out, 0);
    return out;
}

void testFonts(const std::string &assetsDir, font::Pack &body30, font::Pack &ui24, font::Pack &uiAscii,
               std::vector<uint8_t> &bodyBuf, std::vector<uint8_t> &uiBuf, std::vector<uint8_t> &asciiBuf) {
    bodyBuf = readFile(assetsDir + "/font_body30.bin");
    uiBuf = readFile(assetsDir + "/font_ui24.bin");
    asciiBuf = readFile(assetsDir + "/ui_ascii.bin");

    assert(font::validateBuffer(bodyBuf.data(), bodyBuf.size()));
    assert(font::validateBuffer(uiBuf.data(), uiBuf.size()));
    assert(font::validateBuffer(asciiBuf.data(), asciiBuf.size()));

    assert(font::initPack(bodyBuf.data(), bodyBuf.size(), body30));
    assert(font::initPack(uiBuf.data(), uiBuf.size(), ui24));
    assert(font::initPack(asciiBuf.data(), asciiBuf.size(), uiAscii));

    // Truncated/corrupt custom RFNT pack must never read OOB under ASan.
    std::vector<uint8_t> trunc(16 + 12 + 2, 0xff);
    std::memcpy(trunc.data(), "RFNT", 4);
    trunc[4] = 2; trunc[5] = 0;   // ver 2
    trunc[6] = 30; trunc[7] = 0;  // nominal 30
    trunc[8] = 38; trunc[9] = 0;  // lineHeight 38
    trunc[10] = 29; trunc[11] = 0;
    trunc[12] = 1; trunc[13] = 0; trunc[14] = 0; trunc[15] = 0; // count 1
    // Record for 'A' (0x0041), advance=20, w=30, h=30, offset=28 (only 2 bytes left!)
    trunc[16] = 'A'; trunc[17] = 0;
    trunc[18] = 20; trunc[19] = 30; trunc[20] = 30;
    trunc[21] = 0; trunc[22] = 0; trunc[23] = 0;
    trunc[24] = 28; trunc[25] = 0; trunc[26] = 0; trunc[27] = 0;

    font::Pack badPack{};
    assert(font::initPack(trunc.data(), trunc.size(), badPack));
    font::Glyph g{};
    assert(font::lookup(badPack, 'A', g));
    size_t plotted = 0;
    auto plot = [](int, int, uint8_t, void *ctx) { ++(*static_cast<size_t *>(ctx)); };
    font::draw1x(g, 0, 0, false, plot, &plotted);
    font::drawScaled(g, 0, 0, 38, false, plot, &plotted);
    font::drawScaledCentered(g, 0, 0, 120, 160, 200, plot, &plotted);
    assert(plotted > 0);
}

void testTypeset(const font::Pack &body30, const font::Pack &ui24) {
    typeset::FontSet fs{&body30, &ui24, nullptr};
    size_t plotted = 0;
    typeset::DrawCallbacks cb{
        [](int, int, uint8_t, void *ctx) { ++(*static_cast<size_t *>(ctx)); },
        [](int, int, int, int, uint8_t, void *) {},
        &plotted,
    };

    const std::string mixed =
        "\xef\xbb\xbf"
        "\x1e第一章 科学边界\n"
        "　　“汪淼觉得，这简直不可思议。”他说，英文单词 internationalization 和 counterrevolution 在断行测试里应当正常处理。\n\n"
        "Chapter 1 The Beginning\n"
        "In the extraordinarily long internationalized paragraph of English prose, hyphenation and justification must never overflow buffers or loop indefinitely.\n";

    for (uint8_t sz = 0; sz < 4; ++sz) {
        for (uint8_t sp = 0; sp < 3; ++sp) {
            typeset::ReadingStyle st{sz, sp, (sz & 1) != 0};
            for (int rot = 0; rot < 2; ++rot) {
                const int w = rot == 0 ? 540 : 960;
                const int h = rot == 0 ? 960 : 540;
                long off = 0;
                int pages = 0;
                while (pages < 64) {
                    const long next = typeset::layoutMemory(mixed.data(), mixed.size(), off, w, h, st, fs, true, cb);
                    assert(next >= 0);
                    ++pages;
                    if (next == 0) break;
                    assert(next > off);
                    off = next;
                }
                assert(pages >= 1 && pages < 64);
            }
        }
    }

    // Edge cases: empty, whitespace-only, BOM-only.
    typeset::ReadingStyle defStyle{};
    assert(typeset::layoutMemory("", 0, 0, 540, 960, defStyle, fs, false, cb) == 0);
    const std::string ws = "\xef\xbb\xbf   \n\r\n\t  ";
    assert(typeset::layoutMemory(ws.data(), ws.size(), 0, 540, 960, defStyle, fs, false, cb) == 0);
}

void testEpub(const std::string &tmpDir) {
    const std::string containerXml =
        "<?xml version=\"1.0\"?><container version=\"1.0\">"
        "<rootfiles><rootfile full-path=\"OEBPS/content.opf\"/></rootfiles></container>";
    const std::string opfXml =
        "<?xml version=\"1.0\"?><package><metadata>"
        "<dc:title>Test &amp; Book</dc:title><dc:creator>Author</dc:creator>"
        "<meta name=\"cover\" content=\"cov\"/></metadata>"
        "<manifest>"
        "<item id=\"cov\" href=\"cover.bmp\" media-type=\"image/bmp\"/>"
        "<item id=\"nav\" href=\"nav.xhtml\" media-type=\"application/xhtml+xml\" properties=\"nav\"/>"
        "<item id=\"ch1\" href=\"ch1.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "<item id=\"ch2\" href=\"ch2.xhtml\" media-type=\"application/xhtml+xml\"/>"
        "</manifest>"
        "<spine><itemref idref=\"ch1\"/><itemref idref=\"ch2\"/></spine></package>";
    const std::string navXml =
        "<html><body><nav epub:type=\"toc\"><ol>"
        "<li><a href=\"ch1.xhtml\">One</a></li>"
        "<li><a href=\"ch2.xhtml\">Two</a></li>"
        "</ol></nav></body></html>";
    const std::string ch1 =
        "<html><head><title>x</title><style>p{}</style></head><body>"
        "<h1>Chapter One</h1><p>Hello &mdash; world!</p><!-- comment --></body></html>";
    // Stored-block raw deflate for "<html><body><p>Deflated</p></body></html>" (41 bytes)
    const std::string ch2Plain = "<html><body><p>Deflated</p></body></html>";
    std::string ch2Deflate;
    ch2Deflate.push_back(static_cast<char>(0x01)); // final stored block
    const uint16_t len = static_cast<uint16_t>(ch2Plain.size());
    const uint16_t nlen = static_cast<uint16_t>(~len);
    ch2Deflate.push_back(static_cast<char>(len & 0xff));
    ch2Deflate.push_back(static_cast<char>(len >> 8));
    ch2Deflate.push_back(static_cast<char>(nlen & 0xff));
    ch2Deflate.push_back(static_cast<char>(nlen >> 8));
    ch2Deflate += ch2Plain;

    const std::vector<uint8_t> zipBytes = makeZip({
        {"META-INF/container.xml", containerXml, 0, 0},
        {"OEBPS/content.opf", opfXml, 0, 0},
        {"OEBPS/nav.xhtml", navXml, 0, 0},
        {"OEBPS/cover.bmp", "BM012345678901234567890123456789", 0, 0},
        {"OEBPS/ch1.xhtml", ch1, 0, 0},
        {"OEBPS/ch2.xhtml", ch2Deflate, 8, static_cast<uint32_t>(ch2Plain.size())},
    });
    const std::string epubPath = tmpDir + "/sample.epub";
    const std::string tocCachePath = tmpDir + "/sample.toc";
    writeFile(epubPath, zipBytes.data(), zipBytes.size());

    epub::Book book;
    assert(book.open(epubPath, tocCachePath));
    assert(book.title() == "Test & Book");
    assert(book.spine().size() == 2);
    assert(book.toc().size() == 2);

    struct stat epubSt{};
    assert(stat(epubPath.c_str(), &epubSt) == 0);
    assert(epub::hasValidTocCache(tocCachePath, epubSt.st_size, epubSt.st_mtime));
    assert(!epub::hasValidTocCache(tocCachePath, epubSt.st_size + 1, epubSt.st_mtime));

    std::string text1, text2;
    assert(book.loadChapterText(0, text1));
    assert(text1.find("Chapter One") != std::string::npos);
    assert(text1.find("Hello") != std::string::npos);
    assert(book.loadChapterText(1, text2));
    assert(text2.find("Deflated") != std::string::npos);

    std::vector<uint8_t> cov;
    assert(book.readCover(cov));
    assert(cov.size() == 32);
    book.close();
    assert(!book.isOpen());

    // Reopen strictly from the saved TOC/spine cache and verify identical metadata + chapter reads.
    assert(book.open(epubPath, tocCachePath));
    assert(book.title() == "Test & Book");
    assert(book.spine().size() == 2);
    assert(book.toc().size() == 2);
    assert(book.toc()[0].title == "One");
    assert(book.toc()[1].title == "Two");
    assert(book.loadChapterText(1, text2));
    assert(text2.find("Deflated") != std::string::npos);
    book.close();

    // Corrupt TOC cache file must fall back cleanly to full EPUB parsing without UB/leak.
    writeFile(tocCachePath, "ETOC\x01\x00\x00\x00" "bad", 11);
    assert(!epub::hasValidTocCache(tocCachePath, epubSt.st_size, epubSt.st_mtime));
    assert(book.open(epubPath, tocCachePath));
    assert(book.title() == "Test & Book");
    assert(epub::hasValidTocCache(tocCachePath, epubSt.st_size, epubSt.st_mtime));
    book.close();

    // Negative TOC cache marker must satisfy hasValidTocCache (skipping boot rescan)
    // while still refusing to load a zero-spine book from cache.
    const std::string negTocPath = tmpDir + "/neg.toc";
    assert(epub::writeNegativeTocCache(negTocPath, epubSt.st_size, epubSt.st_mtime));
    assert(epub::hasValidTocCache(negTocPath, epubSt.st_size, epubSt.st_mtime));
    assert(book.open(epubPath, negTocPath));
    assert(book.spine().size() == 2);
    book.close();

    // Corrupt deflate stream must fail cleanly without crash/leak/UB.
    const std::vector<uint8_t> badZip = makeZip({
        {"META-INF/container.xml", containerXml, 0, 0},
        {"OEBPS/content.opf", opfXml, 0, 0},
        {"OEBPS/ch1.xhtml", "\xff\xff\xff\xff", 8, 1024},
    });
    const std::string badPath = tmpDir + "/bad.epub";
    writeFile(badPath, badZip.data(), badZip.size());
    assert(book.open(badPath));
    std::string badOut;
    assert(!book.loadChapterText(0, badOut));
    book.close();

    // Unpacked .epub directory bundle.
    const std::string dirBook = tmpDir + "/unpacked.epub";
    assert(mkdir(dirBook.c_str(), 0755) == 0);
    assert(mkdir((dirBook + "/META-INF").c_str(), 0755) == 0);
    assert(mkdir((dirBook + "/OEBPS").c_str(), 0755) == 0);
    writeFile(dirBook + "/META-INF/container.xml", containerXml.data(), containerXml.size());
    writeFile(dirBook + "/OEBPS/content.opf", opfXml.data(), opfXml.size());
    writeFile(dirBook + "/OEBPS/nav.xhtml", navXml.data(), navXml.size());
    writeFile(dirBook + "/OEBPS/ch1.xhtml", ch1.data(), ch1.size());
    assert(epub::isEpubPackageDir(dirBook));
    assert(book.open(dirBook));
    assert(book.spine().size() == 1);
    assert(book.loadChapterText(0, text1));
    book.close();
}

void testPanel() {
    std::vector<uint8_t> fb(540 * 960 / 2, 0xff);
    panel::TextRenderer tr{
        [](const std::string &, int, int) {},
        [](const std::string &s) { return static_cast<int>(s.size()) * 12; },
        [](const std::string &, int, int) {},
        [](const std::string &s) { return static_cast<int>(s.size()) * 9; },
    };
    status::Snapshot snap{};
    std::strcpy(snap.timeText, "17:45");
    snap.timeValid = true;
    snap.wifiEnabled = true;
    snap.wifiConnected = true;
    snap.batteryPct = 82;

    std::vector<epub::TocItem> toc{{"Ch 1", 0}, {"Ch 2", 1}};
    std::vector<std::string> fonts{"默认（霞鹜文楷）", "CustomFont"};
    panel::ReadingContext ctx{};
    ctx.active = true;
    ctx.bookTitle = "Sample Book";
    ctx.pageNumber = 12;
    ctx.progressPermille = 456;
    ctx.hasToc = true;
    ctx.toc = &toc;
    ctx.fontList = &fonts;
    ctx.activeFontLabel = "文楷";

    const panel::Overlay overlays[] = {
        panel::Overlay::control, panel::Overlay::powerDrawer,
        panel::Overlay::debugDrawer, panel::Overlay::tocDrawer,
        panel::Overlay::fontDrawer,
    };
    for (int rot = 0; rot < 2; ++rot) {
        g_fbW = rot == 0 ? 540 : 960;
        g_fbH = rot == 0 ? 960 : 540;
        panel::drawStatusBar(fb.data(), g_fbW, snap, tr);
        panel::drawReadingHeader(fb.data(), g_fbW, 18, snap, "Sample", 500, tr);
        for (panel::Overlay ov : overlays) {
            panel::drawOverlay(fb.data(), g_fbW, g_fbH, ov, snap, false, ctx, tr);
            (void)panel::hitTest(10, 10, g_fbW, g_fbH, ov, true, true);
            (void)panel::hitTest(g_fbW / 2, g_fbH - 20, g_fbW, g_fbH, ov, true, true);
        }
    }
    assert(g_pixelsDrawn > 0);
}

void testShelfSortStrictWeakOrder() {
    struct Entry {
        std::string name;
        bool isDir;
        int64_t lastRead;
        uint64_t readSeq;
    };
    auto cmp = [](const Entry &a, const Entry &b) {
        const auto tier = [](const Entry &e) -> int {
            if (!e.isDir && (e.readSeq > 0 || e.lastRead > 0)) return 0;
            return e.isDir ? 1 : 2;
        };
        const int ta = tier(a), tb = tier(b);
        if (ta != tb) return ta < tb;
        if (ta == 0) {
            if (a.readSeq != b.readSeq) return a.readSeq > b.readSeq;
            if (a.lastRead != b.lastRead) return a.lastRead > b.lastRead;
        }
        return a.name < b.name;
    };
    std::vector<Entry> items{
        {"a.epub", false, 0, 5},
        {"b.epub", false, 1796370000, 6},
        {"c.epub", false, 1796375000, 3},
        {"d.txt", false, 0, 0},
        {"sub/", true, 0, 0},
        {"e.epub", false, 1796370000, 0},
        {"f.epub", false, 0, 5},
    };
    // Verify irreflexivity, asymmetry, and transitivity on all triples.
    for (const auto &x : items) {
        assert(!cmp(x, x));
        for (const auto &y : items) {
            if (cmp(x, y)) assert(!cmp(y, x));
            for (const auto &z : items) {
                if (cmp(x, y) && cmp(y, z)) assert(cmp(x, z));
            }
        }
    }
    std::sort(items.begin(), items.end(), cmp);
    assert(items[0].name == "b.epub");
    assert(items[1].name == "a.epub");
    assert(items[2].name == "f.epub");
    assert(items[3].name == "c.epub");
    assert(items[4].name == "e.epub");
    assert(items[5].name == "sub/");
    assert(items[6].name == "d.txt");
}

} // namespace

int main(int argc, char **argv) {
    assert(argc >= 3);
    const std::string assetsDir = argv[1];
    const std::string tmpDir = argv[2];

    font::Pack body30{}, ui24{}, uiAscii{};
    std::vector<uint8_t> bodyBuf, uiBuf, asciiBuf;
    testFonts(assetsDir, body30, ui24, uiAscii, bodyBuf, uiBuf, asciiBuf);
    testTypeset(body30, ui24);
    testEpub(tmpDir);
    testPanel();
    testShelfSortStrictWeakOrder();
    std::puts("sdcard-reader host sanitizer suite OK");
    return 0;
}
