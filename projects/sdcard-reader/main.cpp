#include <M5GFX.h>
#include "lgfx/v1/touch/Touch_GT911.hpp"
#include "epdiy.h"
#include "driver/gpio.h"
#include "papers3_refresh.h"
#include "eh_agent.h"
#include "cover.h"
#include "epub.h"
#include "fast_test.h"
#include "font.h"
#include "orientation.h"
#include "panel.h"
#include "remote.h"
#include "screensaver.h"
#include "status.h"
#include "storage.h"
#include "typeset.h"
#include "driver/sdspi_host.h"
#include "esp_heap_caps.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_vfs_fat.h"
#include "sdmmc_cmd.h"
#include <dirent.h>
#include <cmath>
#include <cstring>
#include <sys/stat.h>
#include "nvs.h"
#include "esp_log.h"
#include <strings.h>
#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace {
constexpr int margin = 24;
constexpr size_t framebufferBytes = 540 * 960 / 2;
// Logical page size for the current rotation.
int width = 540, height = 960;
EpdRotation rotation = EPD_ROT_INVERTED_PORTRAIT;
constexpr int shelfFooterH = 56;
constexpr int headerFontSize = 19;
constexpr gpio_num_t powerHoldPin = GPIO_NUM_44;
extern const uint8_t embeddedBody30[] asm("_binary_font_body30_bin_start");
extern const uint8_t embeddedUi24[] asm("_binary_font_ui24_bin_start");
extern const uint8_t embeddedUiAscii[] asm("_binary_ui_ascii_bin_start");
font::Pack body30Pack;
font::Pack ui24Pack;
font::Pack uiAsciiPack;
font::Pack customFontPack;
uint8_t *customFontBuf;
bool hasCustomFont;
std::string selectedFontFile;
std::vector<std::string> availableFontFiles;
std::vector<std::string> fontDisplayLabels{"默认（霞鹜文楷）"};
size_t fontPage;
typeset::ReadingStyle readingStyle{};
int currentProgressPermille;
sdmmc_card_t *card;
bool busReady;
FILE *book;
bool isEpubBook;
epub::Book epubBook;
size_t epubChapter;
std::string epubChapterText;
size_t tocPage;
struct ShelfEntry {
    std::string name;
    bool isDir;
    bool isEpub;
    int64_t size;
    int64_t modified;
    int64_t lastRead;
    uint64_t readSeq;
};
std::vector<ShelfEntry> files;
enum class View { shelf, reading, error, fastTest };
enum class Issue { card, empty, file };
View view = View::shelf;
View returnView = View::shelf;
Issue issue;
panel::Overlay overlay = panel::Overlay::none;
std::string directory = storage::booksDir, path;
struct Bookmark {
    uint32_t chapter;
    uint32_t page;
    long offset;
    int64_t size, modified;
};
fast_test::Result fastResult{};
struct stat fileInfo{};
nvs_handle_t store;
size_t basePage;
size_t shelfPage, page;
std::vector<long> offsets;
bool hasNext;
bool sleeping;
bool rotationLocked;
constexpr int fastRefreshesPerClean = 10;
int fastRefreshesSinceClean;
uint8_t *paper;
lgfx::Touch_GT911 touchPanel;

void closeBook();

std::string stripFontExt(const std::string &name) {
    if (name.size() > 4 && !strcasecmp(name.c_str() + name.size() - 4, ".bin")) {
        return name.substr(0, name.size() - 4);
    }
    return name;
}

void freeCustomFontBuffer() {
    hasCustomFont = false;
    if (customFontBuf) {
        heap_caps_free(customFontBuf);
        customFontBuf = nullptr;
    }
}

void refreshFontInventory() {
    availableFontFiles = storage::listCustomFonts();
    fontDisplayLabels.clear();
    fontDisplayLabels.push_back("默认（霞鹜文楷）");
    for (const auto &f : availableFontFiles) {
        fontDisplayLabels.push_back(stripFontExt(f));
    }
}

void applySelectedFont() {
    freeCustomFontBuffer();
    if (selectedFontFile.empty() || !card) return;
    size_t customSize = 0;
    customFontBuf = storage::loadCustomFontByName(selectedFontFile, &customSize);
    if (!customFontBuf) return;
    if (font::initPack(customFontBuf, customSize, customFontPack)) {
        hasCustomFont = true;
    } else {
        freeCustomFontBuffer();
    }
}

size_t activeFontIndex() {
    if (!hasCustomFont || selectedFontFile.empty()) return 0;
    for (size_t i = 0; i < availableFontFiles.size(); ++i) {
        if (availableFontFiles[i] == selectedFontFile) return i + 1;
    }
    return 0;
}

std::string activeFontShortLabel() {
    if (!hasCustomFont || selectedFontFile.empty()) return "文楷";
    return stripFontExt(selectedFontFile);
}

void unmountCard(bool freeCustomFont = true) {
    closeBook();
    cover::clearCache();
    if (freeCustomFont) {
        freeCustomFontBuffer();
        availableFontFiles.clear();
        fontDisplayLabels.assign(1, "默认（霞鹜文楷）");
    }
    if (card) {
        esp_vfs_fat_sdcard_unmount("/sd", card);
        card = nullptr;
    }
}

bool mountCard() {
    if (card) return true;
    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    auto port = static_cast<spi_host_device_t>(host.slot);
    if (!busReady) {
        spi_bus_config_t bus{};
        bus.mosi_io_num = 38;
        bus.miso_io_num = 40;
        bus.sclk_io_num = 39;
        bus.quadwp_io_num = bus.quadhd_io_num = -1;
        busReady = spi_bus_initialize(port, &bus, SDSPI_DEFAULT_DMA) == ESP_OK;
        if (!busReady) return false;
    }
    sdspi_device_config_t slot = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot.host_id = port;
    slot.gpio_cs = GPIO_NUM_47;
    esp_vfs_fat_sdmmc_mount_config_t config{};
    config.max_files = 8;
    if (esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &config, &card) != ESP_OK) {
        // Retry once after a brief delay (recovers SD cards left mid-transfer across SW resets).
        vTaskDelay(pdMS_TO_TICKS(100));
        if (esp_vfs_fat_sdspi_mount("/sd", &host, &slot, &config, &card) != ESP_OK) return false;
    }
    storage::ensureDirectories();
    refreshFontInventory();
    if (!customFontBuf) applySelectedFont();
    return true;
}

void initEmbeddedFonts() {
    font::initPack(embeddedBody30, 0, body30Pack);
    font::initPack(embeddedUi24, 0, ui24Pack);
    font::initPack(embeddedUiAscii, 0, uiAsciiPack);
}

typeset::FontSet activeFontSet() {
    typeset::FontSet fs{};
    fs.body30 = &body30Pack;
    fs.ui24 = &ui24Pack;
    fs.custom = hasCustomFont ? &customFontPack : nullptr;
    return fs;
}

void plotPaperPixel(int x, int y, uint8_t gray4, void *) {
    epd_draw_pixel(x, y, static_cast<uint8_t>(gray4 << 4), paper);
}

void fillPaperRect(int x, int y, int w, int h, uint8_t gray8, void *) {
    epd_fill_rect({x, y, w, h}, gray8, paper);
}

font::Glyph lookupUiGlyph(unsigned code) {
    font::Glyph g{};
    if (code >= 32 && code < 127 && font::lookup(uiAsciiPack, code, g)) return g;
    if (font::lookup(ui24Pack, code, g)) return g;
    if (font::lookup(ui24Pack, 0x25a1, g)) return g;
    font::lookup(uiAsciiPack, '?', g);
    return g;
}

font::Glyph lookupCoverGlyph(unsigned code) {
    font::Glyph g{};
    if (font::lookup(body30Pack, code, g)) return g;
    if (font::lookup(ui24Pack, code, g)) return g;
    if (font::lookup(uiAsciiPack, code, g)) return g;
    font::lookup(uiAsciiPack, '?', g);
    return g;
}

template<class Read, class Undo>
int readChar(Read read, Undo undo) {
    int c = read();
    if (c < 128) return c;
    int tails = c >= 0xf0 && c <= 0xf4 ? 3 : c >= 0xe0 && c < 0xf0 ? 2 :
                c >= 0xc2 && c < 0xe0 ? 1 : 0;
    if (!tails) return 0xfffd;
    unsigned code = c & (0x7f >> (tails + 1));
    for (int i = 0; i < tails; ++i) {
        c = read();
        if (c < 0 || (c & 0xc0) != 0x80) {
            if (c >= 0) undo(c);
            return 0xfffd;
        }
        code = (code << 6) | (c & 63);
    }
    return code;
}

int measureText(const std::string &text) {
    int w = 0;
    size_t at = 0;
    while (at < text.size()) {
        const auto g = lookupUiGlyph(readChar(
            [&] { return at < text.size() ? int(uint8_t(text[at++])) : EOF; },
            [&](int) { --at; }));
        w += g.advance;
    }
    return w;
}

int measureSmallText(const std::string &text) {
    int w = 0;
    size_t at = 0;
    while (at < text.size()) {
        const auto g = lookupUiGlyph(readChar(
            [&] { return at < text.size() ? int(uint8_t(text[at++])) : EOF; },
            [&](int) { --at; }));
        w += font::scaledAdvance(g, headerFontSize);
    }
    return w;
}

void label(const std::string &s, int x, int y) {
    size_t at = 0;
    while (at < s.size()) {
        const auto g = lookupUiGlyph(readChar(
            [&] { return at < s.size() ? int(uint8_t(s[at++])) : EOF; },
            [&](int) { --at; }));
        if (x + g.advance > width - margin) break;
        font::draw1x(g, x, y, false, plotPaperPixel, nullptr);
        x += g.advance;
    }
}

void drawTextUnclipped(const std::string &s, int x, int y) {
    size_t at = 0;
    while (at < s.size()) {
        const auto g = lookupUiGlyph(readChar(
            [&] { return at < s.size() ? int(uint8_t(s[at++])) : EOF; },
            [&](int) { --at; }));
        if (x + g.advance > width) break;
        font::draw1x(g, x, y, false, plotPaperPixel, nullptr);
        x += g.advance;
    }
}

void drawSmallText(const std::string &s, int x, int y) {
    size_t at = 0;
    while (at < s.size()) {
        const auto g = lookupUiGlyph(readChar(
            [&] { return at < s.size() ? int(uint8_t(s[at++])) : EOF; },
            [&](int) { --at; }));
        const int adv = font::scaledAdvance(g, headerFontSize);
        if (x + adv > width) break;
        font::drawScaled(g, x, y, headerFontSize, false, plotPaperPixel, nullptr);
        x += adv;
    }
}

const panel::TextRenderer panelText{drawTextUnclipped, measureText, drawSmallText, measureSmallText};

void beginPage() {
    std::memset(paper, 0xff, framebufferBytes);
}

void centered(const std::string &text, int y) {
    const int w = measureText(text);
    label(text, std::max(margin, (width - w) / 2), y);
}

void button(const std::string &text, int y) {
    epd_draw_rect({margin, y, width-2*margin, 72}, 0, paper);
    centered(text, y+21);
}

bool hasExtension(const std::string &name, const char *ext) {
    const size_t elen = std::strlen(ext);
    return name.size() > elen && !strcasecmp(name.c_str() + name.size() - elen, ext);
}

std::string stripName(const std::string &entry) {
    if (!entry.empty() && entry.back() == '/') return entry.substr(0, entry.size() - 1);
    if (hasExtension(entry, ".txt")) return entry.substr(0, entry.size() - 4);
    if (hasExtension(entry, ".epub")) return entry.substr(0, entry.size() - 5);
    return entry;
}

unsigned firstCoverCodepoint(const std::string &title) {
    size_t at = 0;
    unsigned fallback = 0;
    while (at < title.size()) {
        const unsigned c = static_cast<unsigned>(readChar(
            [&] { return at < title.size() ? int(uint8_t(title[at++])) : EOF; },
            [&](int) { --at; }));
        if (!fallback) fallback = c;
        // Skip leading whitespace or book-title brackets so 《笑傲江湖》 shows 笑.
        if (c == ' ' || c == '\t' || c == '[' || c == '(' ||
            c == 0x300a || c == 0x3010 || c == 0xff08 || c == 0x300c)
            continue;
        return c;
    }
    return fallback ? fallback : '?';
}

std::string truncateText(const std::string &text, int maxWidth) {
    if (measureText(text) <= maxWidth) return text;
    const int dotsW = measureText("...");
    int used = 0;
    size_t at = 0, cut = 0;
    while (at < text.size()) {
        const size_t before = at;
        const int adv = lookupUiGlyph(readChar(
            [&] { return at < text.size() ? int(uint8_t(text[at++])) : EOF; },
            [&](int) { --at; })).advance;
        if (used + adv + dotsW > maxWidth) {
            cut = before;
            break;
        }
        used += adv;
        cut = at;
    }
    return text.substr(0, cut) + "...";
}

struct ShelfGrid {
    int cols, rows;
    int top, colGap, rowGap;
    int cellW, cellH;
    bool landscape;
};

ShelfGrid shelfGrid() {
    const bool landscape = width > height;
    const bool inSubdir = directory != storage::booksDir;
    ShelfGrid g{};
    g.landscape = landscape;
    g.cols = landscape ? 5 : 3;
    g.rows = landscape ? 2 : 3;
    g.top = panel::statusBarHeight + (inSubdir ? (landscape ? 44 : 52) : (landscape ? 14 : 18));
    g.colGap = landscape ? 18 : 20;
    g.rowGap = landscape ? 10 : 14;
    g.cellW = (width - 2 * margin - (g.cols - 1) * g.colGap) / g.cols;
    g.cellH = (height - shelfFooterH - g.top - (g.rows - 1) * g.rowGap) / g.rows;
    return g;
}

size_t pageItems() {
    const ShelfGrid g = shelfGrid();
    return static_cast<size_t>(g.cols * g.rows);
}

// The error layout spans 342 px and stays centred below the status bar in every rotation.
int errorTop() { return panel::statusBarHeight + (height - panel::statusBarHeight - 342) / 2; }

void drawErrorContent(const status::Snapshot &snap) {
    beginPage();
    panel::drawStatusBar(paper, width, snap, panelText);
    const int top = errorTop();
    epd_draw_rect({width/2-25, top, 50, 55}, 0, paper);
    centered("!", top+13);
    centered(issue == Issue::card ? "无法读取 SD 卡" :
             issue == Issue::empty ?
             (directory == storage::booksDir ? "books 目录没有电子书" : "此目录没有电子书") :
             "文件读取失败", top+92);
    button(issue == Issue::empty && directory != storage::booksDir ? "返回上一级" : "重新读取", top+174);
    if (issue == Issue::file) button("返回目录", top+270);
}

// Route every screen update through one refresh policy gate:
// - Explicit Update::clean always performs a forced clean refresh and resets the counter.
// - Non-clean fast refreshes promote to Update::clean on every 10th refresh unless
//   allowAutoClean is false (e.g. entering a book from the shelf).
bool refreshScreen(papers3::Update update,
                   papers3::BandTiming timing = papers3::BandTiming::paired,
                   bool allowAutoClean = true) {
    papers3::Update effective = update;
    if (effective != papers3::Update::clean && allowAutoClean &&
        fastRefreshesSinceClean >= fastRefreshesPerClean - 1) {
        effective = papers3::Update::clean;
    }
    const bool ok = papers3::refresh(effective, timing);
    if (ok) {
        if (effective == papers3::Update::clean) {
            fastRefreshesSinceClean = 0;
        } else {
            ++fastRefreshesSinceClean;
        }
    }
    return ok;
}

void errorPage(Issue which, papers3::Update update = papers3::Update::normal) {
    issue = which;
    view = View::error;
    overlay = panel::Overlay::none;
    drawErrorContent(status::read());
    refreshScreen(update, papers3::BandTiming::staggered);
    papers3::releasePower();
}

void drawBookCard(int cx, int cy, int cellW, int cellH, bool landscape,
                  const ShelfEntry &entry) {
    std::string title = stripName(entry.name);
    const int titleY = cy + cellH - 34;
    const int availH = cellH - 42;
    int coverW = std::min(cellW - 14, (availH * 72) / 100);
    int coverH = std::min(availH - 6, (coverW * 138) / 100);
    coverW = std::max(60, coverW);
    coverH = std::max(80, coverH);
    const int coverX = cx + (cellW - coverW) / 2;
    const int coverY = cy + (availH - coverH) / 2;

    bool drewRealCover = false;
    if (entry.isEpub) {
        if (const cover::Thumbnail *thumb =
                cover::loadOrBuildEpubCover(directory + "/" + entry.name, entry.size, entry.modified)) {
            if (!thumb->title.empty()) title = thumb->title;
            if (thumb->hasImage()) {
                epd_fill_rect({coverX + 4, coverY + 4, coverW, coverH}, 0xb0, paper);
                epd_fill_rect({coverX, coverY, coverW, coverH}, 0xff, paper);
                cover::drawThumbnail(paper, coverX + 1, coverY + 1, coverW - 2, coverH - 2, *thumb);
                epd_draw_rect({coverX, coverY, coverW, coverH}, 0x20, paper);
                drewRealCover = true;
            }
        }
    }

    if (!drewRealCover) {
        const font::Glyph bigGlyph = lookupCoverGlyph(firstCoverCodepoint(title));
        const int scalePct = landscape ? 195 : 245;

        if (entry.isDir) {
            const int tabW = (coverW * 42) / 100;
            const int tabH = 14;
            // Folder shadow & silhouette.
            epd_fill_rect({coverX + 3, coverY + tabH + 3, coverW, coverH - tabH}, 0xb0, paper);
            epd_fill_rect({coverX, coverY, tabW, tabH + 2}, 0xd0, paper);
            epd_draw_rect({coverX, coverY, tabW, tabH + 2}, 0x30, paper);
            epd_fill_rect({coverX, coverY + tabH, coverW, coverH - tabH}, 0xe0, paper);
            epd_draw_rect({coverX, coverY + tabH, coverW, coverH - tabH}, 0x20, paper);
            epd_draw_hline(coverX + 1, coverY + tabH, tabW - 2, 0xe0, paper);
            font::drawScaledCentered(bigGlyph, coverX, coverY + tabH, coverW, coverH - tabH,
                                     scalePct, plotPaperPixel, nullptr);
        } else {
            // Book cover shadow, spine band, inner frame, and large first character.
            constexpr int spineW = 14;
            epd_fill_rect({coverX + 4, coverY + 4, coverW, coverH}, 0xb0, paper);
            epd_fill_rect({coverX, coverY, coverW, coverH}, 0xff, paper);
            epd_fill_rect({coverX + 1, coverY + 1, spineW, coverH - 2}, 0xe0, paper);
            epd_draw_vline(coverX + spineW, coverY + 1, coverH - 2, 0x60, paper);
            epd_draw_rect({coverX, coverY, coverW, coverH}, 0x20, paper);
            epd_draw_rect({coverX + spineW + 8, coverY + 10,
                           coverW - spineW - 16, coverH - 20}, 0xb0, paper);
            font::drawScaledCentered(bigGlyph, coverX + spineW + 8, coverY + 10,
                                     coverW - spineW - 16, coverH - 20, scalePct,
                                     plotPaperPixel, nullptr);
            if (entry.isEpub) {
                const int tagW = measureSmallText("EPUB") + 8;
                const int tagX = coverX + coverW - tagW - 6;
                const int tagY = coverY + coverH - 26;
                epd_fill_rect({tagX, tagY, tagW, 20}, 0xf0, paper);
                epd_draw_rect({tagX, tagY, tagW, 20}, 0x70, paper);
                drawSmallText("EPUB", tagX + 4, tagY - 1);
            }
        }
    }

    const std::string display = truncateText(title, cellW);
    const int tw = measureText(display);
    drawTextUnclipped(display, cx + std::max(0, (cellW - tw) / 2), titleY);
}

void drawShelfContent(const status::Snapshot &snap) {
    beginPage();
    panel::drawStatusBar(paper, width, snap, panelText);
    const ShelfGrid g = shelfGrid();
    if (directory != storage::booksDir) {
        const size_t prefixLen = std::strlen(storage::booksDir) + 1;
        const std::string rel = directory.size() > prefixLen ? directory.substr(prefixLen) : "";
        label("< 返回上级  " + rel, margin, panel::statusBarHeight + (g.landscape ? 8 : 12));
    }
    const size_t perPage = static_cast<size_t>(g.cols * g.rows);
    for (size_t i = 0; i < perPage && shelfPage * perPage + i < files.size(); ++i) {
        esp_task_wdt_reset();
        const int r = static_cast<int>(i) / g.cols;
        const int c = static_cast<int>(i) % g.cols;
        const int cx = margin + c * (g.cellW + g.colGap);
        const int cy = g.top + r * (g.cellH + g.rowGap);
        drawBookCard(cx, cy, g.cellW, g.cellH, g.landscape, files[shelfPage * perPage + i]);
        vTaskDelay(1);
    }
    const size_t totalPages = (files.size() + perPage - 1) / perPage;
    if (totalPages > 1) {
        const int dotY = height - shelfFooterH / 2;
        if (totalPages <= 9) {
            constexpr int spacing = 18;
            const int startX = (width - static_cast<int>(totalPages - 1) * spacing) / 2;
            for (size_t p = 0; p < totalPages; ++p) {
                const int dx = startX + static_cast<int>(p) * spacing;
                if (p == shelfPage) epd_fill_circle(dx, dotY, 4, 0x10, paper);
                else epd_draw_circle(dx, dotY, 4, 0x70, paper);
            }
        } else {
            char pageBuf[24];
            std::snprintf(pageBuf, sizeof(pageBuf), "%u / %u",
                          static_cast<unsigned>(shelfPage + 1), static_cast<unsigned>(totalPages));
            centered(pageBuf, height - 42);
        }
    }
}

void shelf(papers3::Update update = papers3::Update::normal) {
    view = View::shelf;
    drawShelfContent(status::read());
    refreshScreen(update, papers3::BandTiming::paired);
    papers3::releasePower();
}

void sortShelfEntries() {
    // Strict weak ordering: recently read books first (readSeq desc, then lastRead desc),
    // then folders, then unread books alphabetically.
    std::sort(files.begin(), files.end(), [](const ShelfEntry &a, const ShelfEntry &b) {
        const auto tier = [](const ShelfEntry &e) -> int {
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
    });
}

void mapTouch(int &x, int &y);
bool touchSampled();

bool inSkipButton(int x, int y) {
    const int top = height - 128;
    return x >= margin && x < width - margin && y >= top && y < top + 72;
}

bool skipButtonTapped() {
    lgfx::touch_point_t t{};
    if (touchPanel.getTouchRaw(&t, 1) <= 0) return false;
    int tx = t.x, ty = t.y;
    mapTouch(tx, ty);
    return inSkipButton(tx, ty);
}

void drawCacheLoadingScreen(size_t done, size_t total, const std::string &currentName) {
    beginPage();
    panel::drawStatusBar(paper, width, status::read(), panelText);
    const int centerY = panel::statusBarHeight + (height - panel::statusBarHeight - 128) / 2 - 70;
    centered("正在建立书库缓存...", centerY);

    const int barX = margin + 16;
    const int barW = width - 2 * barX;
    const int barY = centerY + 54;
    constexpr int barH = 22;
    epd_draw_rect({barX, barY, barW, barH}, 0x20, paper);
    if (total > 0 && done > 0) {
        const int fillW = static_cast<int>((static_cast<uint64_t>(barW - 4) * done) / total);
        if (fillW > 0) {
            epd_fill_rect({barX + 2, barY + 2, std::min(barW - 4, fillW), barH - 4}, 0x20, paper);
        }
    }

    char countBuf[48];
    std::snprintf(countBuf, sizeof(countBuf), "%u / %u",
                  static_cast<unsigned>(done), static_cast<unsigned>(total));
    centered(countBuf, barY + 38);

    if (!currentName.empty()) {
        centered(truncateText(stripName(currentName), width - 2 * margin), barY + 80);
    }
    button("跳过", height - 128);
}

bool warmMissingBookCaches() {
    const auto catalog = storage::loadCatalogCache(directory);
    std::unordered_map<std::string, storage::CatalogStamp> nextCatalog;
    std::vector<size_t> missing;
    bool catalogChanged = false;

    for (size_t i = 0; i < files.size(); ++i) {
        if ((i % 16) == 0) {
            esp_task_wdt_reset();
            vTaskDelay(1);
        }
        const auto &e = files[i];
        if (!e.isEpub) continue;
        const auto it = catalog.find(e.name);
        if (it != catalog.end() && it->second.size == e.size && it->second.modified == e.modified) {
            nextCatalog[e.name] = it->second;
            continue;
        }
        catalogChanged = true;
        const std::string full = directory + "/" + e.name;
        const std::string tocPath = storage::cacheBasePath(full) + ".toc";
        if (cover::hasValidDiskCache(full, e.size, e.modified) &&
            epub::hasValidTocCache(tocPath, e.size, e.modified)) {
            nextCatalog[e.name] = {e.size, e.modified};
        } else {
            missing.push_back(i);
        }
    }
    if (missing.empty()) {
        if (catalogChanged || nextCatalog.size() != catalog.size()) {
            storage::saveCatalogCache(directory, nextCatalog);
        }
        return false;
    }

    ESP_LOGI("reader", "Building SD cover/TOC cache for %u/%u books (dram=%lu psram=%lu)",
             static_cast<unsigned>(missing.size()), static_cast<unsigned>(files.size()),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));

    drawCacheLoadingScreen(0, missing.size(), files[missing[0]].name);
    refreshScreen(papers3::Update::normal, papers3::BandTiming::staggered, false);
    TickType_t lastUiTick = xTaskGetTickCount();

    size_t built = 0;
    for (size_t k = 0; k < missing.size(); ++k) {
        esp_task_wdt_reset();
        vTaskDelay(1);
        if (skipButtonTapped()) {
            ESP_LOGI("reader", "Cache build skipped at %u/%u",
                     static_cast<unsigned>(k), static_cast<unsigned>(missing.size()));
            for (int w = 0; w < 25 && touchSampled(); ++w) {
                esp_task_wdt_reset();
                vTaskDelay(pdMS_TO_TICKS(20));
            }
            break;
        }
        const auto &e = files[missing[k]];
        const std::string full = directory + "/" + e.name;
        const std::string tocPath = storage::cacheBasePath(full) + ".toc";
        const bool needCover = !cover::hasValidDiskCache(full, e.size, e.modified);

        epub::Book b;
        if (b.open(full, tocPath)) {
            if (needCover) {
                cover::buildDiskCacheFromBook(full, e.size, e.modified, b);
            }
            b.close();
        } else {
            // Persist negative cache markers so unreadable EPUBs never re-trigger boot loading.
            epub::writeNegativeTocCache(tocPath, e.size, e.modified);
            cover::writeNegativeDiskCache(full, e.size, e.modified);
        }
        nextCatalog[e.name] = {e.size, e.modified};
        ++built;

        const TickType_t now = xTaskGetTickCount();
        if (built == missing.size() || (built % 10) == 0 ||
            now - lastUiTick >= pdMS_TO_TICKS(2000)) {
            const std::string &nextName =
                (k + 1 < missing.size()) ? files[missing[k + 1]].name : e.name;
            drawCacheLoadingScreen(built, missing.size(), nextName);
            refreshScreen(papers3::Update::normal, papers3::BandTiming::staggered, false);
            lastUiTick = xTaskGetTickCount();
        }
    }
    storage::saveCatalogCache(directory, nextCatalog);
    ESP_LOGI("reader", "SD cache build done %u/%u (dram=%lu psram=%lu)",
             static_cast<unsigned>(built), static_cast<unsigned>(missing.size()),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)));
    return true;
}

void scan(size_t requestedPage = 0, papers3::Update update = papers3::Update::normal) {
    files.clear();
    shelfPage = 0;
    DIR *dir = mountCard() ? opendir(directory.c_str()) : nullptr;
    if (!dir) {
        unmountCard(true);
        directory = storage::booksDir;
        errorPage(Issue::card, update);
        return;
    }
    const bool hadRecentIdx = storage::hasRecentIndex();
    auto recent = hadRecentIdx
                      ? storage::loadRecentIndex()
                      : std::unordered_map<std::string, storage::RecentInfo>{};
    auto lookupRecent = [&](const std::string &fullPath) -> storage::RecentInfo {
        if (hadRecentIdx) {
            const auto it = recent.find(fullPath);
            return it != recent.end() ? it->second : storage::RecentInfo{};
        }
        const storage::BookRecord rec = storage::loadRecord(fullPath);
        if (rec.found) {
            const storage::RecentInfo info{rec.lastRead, rec.readSeq};
            recent[fullPath] = info;
            return info;
        }
        return {};
    };
    size_t scanned = 0;
    while (auto entry = readdir(dir)) {
        if ((++scanned % 8) == 0) {
            esp_task_wdt_reset();
            vTaskDelay(1);
        }
        std::string name(entry->d_name);
        if (name.empty() || name[0] == '.') continue;
        const std::string full = directory + "/" + name;
        bool isDir = (entry->d_type == DT_DIR);
        struct stat st{};
        bool haveStat = false;
        if (entry->d_type == DT_UNKNOWN) {
            if (stat(full.c_str(), &st) == 0) {
                haveStat = true;
                isDir = S_ISDIR(st.st_mode);
            }
        }
        if (isDir) {
            // macOS / Apple Books exports .epub as an unpacked directory bundle.
            if (hasExtension(name, ".epub") && epub::isEpubPackageDir(full)) {
                if (!haveStat) stat(full.c_str(), &st);
                const storage::RecentInfo rec = lookupRecent(full);
                files.push_back({std::move(name), false, true, st.st_size, st.st_mtime,
                                 rec.lastRead, rec.readSeq});
            } else {
                files.push_back({name + "/", true, false, 0, 0, 0, 0});
            }
        } else if (hasExtension(name, ".txt") || hasExtension(name, ".epub")) {
            const bool isEpub = hasExtension(name, ".epub");
            if (!haveStat) stat(full.c_str(), &st);
            const storage::RecentInfo rec = lookupRecent(full);
            files.push_back({std::move(name), false, isEpub, st.st_size, st.st_mtime,
                             rec.lastRead, rec.readSeq});
        }
    }
    closedir(dir);
    if (!hadRecentIdx) {
        storage::saveRecentIndex(recent);
    }
    sortShelfEntries();
    if (files.empty()) {
        errorPage(Issue::empty, update);
        return;
    }
    const bool builtCaches = warmMissingBookCaches();
    shelfPage = std::min(requestedPage, (files.size()-1)/pageItems());
    shelf(builtCaches ? papers3::Update::clean : update);
}

void closeBook() {
    if (book) { fclose(book); book = nullptr; }
    if (isEpubBook) {
        epubBook.close();
        std::string().swap(epubChapterText);
        epubChapter = 0;
        isEpubBook = false;
    }
    std::vector<long>().swap(offsets);
}

// Layout is shared by painting and lazy reconstruction of earlier page offsets.
long layout(long offset, bool paint) {
    const typeset::DrawCallbacks cb{plotPaperPixel, fillPaperRect, nullptr};
    if (isEpubBook) {
        return typeset::layoutMemory(epubChapterText.data(), epubChapterText.size(),
                                     offset, width, height, readingStyle,
                                     activeFontSet(), paint, cb);
    }
    return typeset::layoutPage(book, offset, width, height, readingStyle,
                               activeFontSet(), paint, cb);
}

std::string currentBookTitle() {
    if (isEpubBook && !epubBook.title().empty()) return epubBook.title();
    if (path.empty()) return "";
    const size_t slash = path.rfind('/');
    const std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
    return stripName(base);
}

Bookmark loadProgress() {
    const storage::BookRecord rec = storage::loadRecord(path);
    if (rec.found) return {rec.chapter, rec.page, rec.offset, rec.size, rec.modified};
    return {};
}

void saveProgress() {
    storage::BookRecord rec{};
    rec.chapter = isEpubBook ? static_cast<uint32_t>(epubChapter) : 0;
    rec.page = static_cast<uint32_t>(page);
    rec.offset = offsets[page - basePage];
    rec.size = fileInfo.st_size;
    rec.modified = fileInfo.st_mtime;
    if (!storage::saveRecord(path, rec)) {
        ESP_LOGW("reader", "Unable to persist reading position to SD");
    }
}

void loadRotationLock() {
    if (!store) return;
    uint8_t val = 0;
    if (nvs_get_u8(store, "rotlock", &val) == ESP_OK) rotationLocked = val != 0;
}

void saveRotationLock() {
    if (!store) return;
    nvs_set_u8(store, "rotlock", rotationLocked ? 1 : 0);
    nvs_commit(store);
}

void loadReadingStyle() {
    if (!store) return;
    uint8_t v = 0;
    if (nvs_get_u8(store, "fsize", &v) == ESP_OK && v < 4) readingStyle.sizeIndex = v;
    if (nvs_get_u8(store, "lspace", &v) == ESP_OK && v < 3) readingStyle.spacingIndex = v;
    if (nvs_get_u8(store, "rhdr2", &v) == ESP_OK) readingStyle.showHeader = v != 0;
}

void saveReadingStyle() {
    if (!store) return;
    nvs_set_u8(store, "fsize", readingStyle.sizeIndex);
    nvs_set_u8(store, "lspace", readingStyle.spacingIndex);
    nvs_set_u8(store, "rhdr2", readingStyle.showHeader ? 1 : 0);
    nvs_commit(store);
}

void loadSelectedFontName() {
    if (!store) return;
    char buf[96]{};
    size_t len = sizeof(buf);
    if (nvs_get_str(store, "fontname", buf, &len) == ESP_OK) {
        selectedFontFile = buf;
    }
}

void saveSelectedFontName() {
    if (!store) return;
    nvs_set_str(store, "fontname", selectedFontFile.c_str());
    nvs_commit(store);
}

panel::ReadingContext buildReadingContext() {
    panel::ReadingContext ctx{};
    ctx.active = (view == View::reading);
    ctx.style = readingStyle;
    ctx.bookTitle = currentBookTitle();
    ctx.pageNumber = static_cast<uint32_t>(page + 1);
    ctx.progressPermille = currentProgressPermille;
    ctx.hasToc = isEpubBook && !epubBook.toc().empty();
    ctx.toc = ctx.hasToc ? &epubBook.toc() : nullptr;
    ctx.currentSpine = static_cast<uint32_t>(epubChapter);
    ctx.tocPage = tocPage;
    ctx.activeFontLabel = activeFontShortLabel();
    ctx.fontList = &fontDisplayLabels;
    ctx.activeFontIndex = activeFontIndex();
    ctx.fontPage = fontPage;
    return ctx;
}

bool paintReadingContent(const status::Snapshot &snap) {
    beginPage();
    const long curOffset = offsets[page - basePage];
    const long next = layout(curOffset, true);
    if (next < 0) return false;
    hasNext = next > 0;
    if (hasNext && offsets.size() == page - basePage + 1) offsets.push_back(next);

    if (isEpubBook && epubChapter < epubBook.spine().size() && epubBook.totalSpineBytes() > 0) {
        const auto &si = epubBook.spine()[epubChapter];
        const bool isLastChapter = (epubChapter + 1 >= epubBook.spine().size());
        if (isLastChapter && !hasNext) {
            currentProgressPermille = 1000;
        } else {
            const uint64_t chLen = std::max<size_t>(1, epubChapterText.size());
            const uint64_t chDone = hasNext ? static_cast<uint64_t>(next) : chLen;
            const uint64_t bookPos = si.cumulativeOffset + (static_cast<uint64_t>(si.uncompSize) * chDone) / chLen;
            const uint64_t permille = (bookPos * 1000ULL) / epubBook.totalSpineBytes();
            currentProgressPermille = static_cast<int>(std::clamp<uint64_t>(permille, 1, 999));
        }
    } else if (fileInfo.st_size > 0) {
        if (!hasNext) {
            currentProgressPermille = 1000;
        } else {
            const long long num = static_cast<long long>(next) * 1000LL;
            currentProgressPermille = static_cast<int>(
                std::clamp<long long>(num / fileInfo.st_size, 1, 999));
        }
    } else {
        currentProgressPermille = 0;
    }

    if (readingStyle.showHeader) {
        const typeset::PageMetrics pm = typeset::computeMetrics(width, height, readingStyle);
        panel::drawReadingHeader(paper, width, pm.marginX, snap, currentBookTitle(),
                                 currentProgressPermille, panelText);
    }
    return true;
}

bool render(papers3::Update update = papers3::Update::normal, bool allowAutoClean = true) {
    if (!paintReadingContent(status::read())) { errorPage(Issue::file, update); return false; }
    // Paired bands finish page turns sooner with the same per-pixel waveform.
    return refreshScreen(update, papers3::BandTiming::paired, allowAutoClean);
}

int fastTestButtonTop(int idx) {
    return height - 180 + idx * 84;
}

void drawFastTestSummary(const status::Snapshot &snap) {
    beginPage();
    panel::drawStatusBar(paper, width, snap, panelText);
    centered("快刷测试", panel::statusBarHeight + 24);
    epd_draw_hline(margin, panel::statusBarHeight + 66, width - 2 * margin, 0xb0, paper);

    const int contentY = panel::statusBarHeight + 96;
    if (fastResult.ready) {
        char line1[64], line2[64], line3[64];
        std::snprintf(line1, sizeof(line1), "%s  %d 帧  %d.%d FPS",
                      fastResult.isVideo ? "视频播放" : "内置动画",
                      fastResult.frames, fastResult.fpsTenths / 10, fastResult.fpsTenths % 10);
        std::snprintf(line2, sizeof(line2), "平均刷新: %d ms", fastResult.avgMs);
        std::snprintf(line3, sizeof(line3), "最快 %d ms / 最慢 %d ms",
                      fastResult.minMs, fastResult.maxMs);
        centered(line1, contentY);
        centered(line2, contentY + 48);
        centered(line3, contentY + 96);
    }

    button("再测一次", fastTestButtonTop(0));
    button("返回", fastTestButtonTop(1));
}

void present(papers3::Update update = papers3::Update::normal, bool release = false) {
    const status::Snapshot snap = status::read();
    if (view == View::reading) {
        if (!paintReadingContent(snap)) { errorPage(Issue::file, update); return; }
    } else if (view == View::shelf) {
        drawShelfContent(snap);
    } else if (view == View::fastTest) {
        drawFastTestSummary(snap);
    } else {
        drawErrorContent(snap);
    }
    if (overlay != panel::Overlay::none) {
        panel::drawOverlay(paper, width, height, overlay, snap, rotationLocked,
                           buildReadingContext(), panelText);
    }
    refreshScreen(update, papers3::BandTiming::paired);
    if (release) papers3::releasePower();
}

bool touchSampled() {
    lgfx::touch_point_t t{};
    return touchPanel.getTouchRaw(&t, 1) > 0;
}

void runFastRefreshTest() {
    if (view != View::fastTest) returnView = view;
    view = View::fastTest;
    overlay = panel::Overlay::none;
    const bool cardReady = card != nullptr || mountCard();
    fastResult = fast_test::run(paper, rotation, width, height, cardReady, touchSampled, panelText);
    fastRefreshesSinceClean = 0; // fast_test::run finishes with a clean refresh.
    present(papers3::Update::normal, true);
}

bool loadEpubChapterAt(size_t spineIdx, long startOffset, uint32_t startPage) {
    if (!isEpubBook || spineIdx >= epubBook.spine().size()) return false;
    if (!epubBook.loadChapterText(spineIdx, epubChapterText)) return false;
    epubChapter = spineIdx;
    const long clamped = std::clamp<long>(startOffset, 0,
                                          static_cast<long>(epubChapterText.size()));
    basePage = page = startPage;
    offsets.assign(1, clamped);
    return true;
}

void openBook(const std::string &file,
              papers3::Update update = papers3::Update::normal,
              bool allowAutoClean = false) {
    path = file;
    closeBook();
    if (stat(path.c_str(), &fileInfo) != 0) { errorPage(Issue::file, update); return; }
    const Bookmark saved = loadProgress();
    const bool fileUnchanged = saved.size == fileInfo.st_size &&
                               saved.modified == fileInfo.st_mtime && saved.offset >= 0;

    if (hasExtension(path, ".epub")) {
        ESP_LOGI("reader", "Opening EPUB %s", path.c_str());
        const std::string tocCachePath = storage::cacheBasePath(path) + ".toc";
        if (!epubBook.open(path, tocCachePath)) {
            ESP_LOGW("reader", "Failed to open EPUB %s", path.c_str());
            errorPage(Issue::file, update);
            return;
        }
        isEpubBook = true;
        tocPage = 0;
        size_t targetCh = (fileUnchanged && saved.chapter < epubBook.spine().size())
                              ? static_cast<size_t>(saved.chapter)
                              : 0;
        long targetOff = fileUnchanged ? saved.offset : 0;
        uint32_t targetPage = fileUnchanged ? saved.page : 0;

        // When starting a fresh EPUB from chapter 0, skip empty wrapper chapters if chapter 0 has no text.
        if (!fileUnchanged) {
            for (size_t i = 0; i < epubBook.spine().size(); ++i) {
                if (epubBook.loadChapterText(i, epubChapterText) && !epubChapterText.empty()) {
                    targetCh = i;
                    break;
                }
            }
        }
        if (!loadEpubChapterAt(targetCh, targetOff, targetPage)) {
            closeBook();
            errorPage(Issue::file, update);
            return;
        }
        if (targetOff >= static_cast<long>(epubChapterText.size())) {
            basePage = page = 0;
            offsets.assign(1, 0);
        }
    } else {
        book = fopen(path.c_str(), "rb");
        if (!book) { errorPage(Issue::file, update); return; }
        const bool resume = fileUnchanged &&
                            (saved.offset == 0 || saved.offset < fileInfo.st_size);
        basePage = page = resume ? saved.page : 0;
        offsets.assign(1, resume ? saved.offset : 0);
    }

    view = View::reading;
    overlay = panel::Overlay::none;
    // Entering a book from the shelf uses a fast refresh (no clean flash);
    // callers like wake() still pass Update::clean explicitly.
    if (render(update, allowAutoClean)) saveProgress();
}

void goShelf() {
    const bool heapOk = heap_caps_check_integrity_all(true);
    ESP_LOGI("reader", "goShelf start heap_ok=%d dram=%lu psram=%lu stack_hwm=%lu",
             heapOk ? 1 : 0,
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             static_cast<unsigned long>(uxTaskGetStackHighWaterMark(nullptr)));
    closeBook();
    overlay = panel::Overlay::none;
    if (!files.empty() && card) {
        if (!path.empty()) {
            const size_t slash = path.rfind('/');
            const std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
            const storage::BookRecord rec = storage::loadRecord(path);
            for (auto &entry : files) {
                if (!entry.isDir && entry.name == base) {
                    entry.lastRead = rec.lastRead;
                    entry.readSeq = rec.readSeq;
                    break;
                }
            }
            sortShelfEntries();
        }
        shelfPage = 0;
        shelf(papers3::Update::clean);
    } else {
        scan(0, papers3::Update::clean);
    }
    ESP_LOGI("reader", "goShelf done entries=%u dram=%lu stack_hwm=%lu",
             static_cast<unsigned>(files.size()),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(uxTaskGetStackHighWaterMark(nullptr)));
}

// Bands follow native panel rows. Pick the order that sweeps from the logical
// right edge in portrait and from the top edge in landscape when turning forward.
papers3::Update sweep(bool forward) {
    const bool ascending = rotation == EPD_ROT_INVERTED_PORTRAIT || rotation == EPD_ROT_LANDSCAPE;
    return forward == ascending ? papers3::Update::bandsAscending : papers3::Update::bandsDescending;
}

bool turnShelf(bool forward) {
    const size_t perPage = pageItems();
    if (forward ? (shelfPage + 1) * perPage >= files.size() : !shelfPage) return false;
    if (forward) ++shelfPage; else --shelfPage;
    shelf(sweep(forward));
    return true;
}

bool turn(bool forward) {
    if (forward && !hasNext) {
        if (!isEpubBook) return false;
        // Advance to the next non-empty EPUB spine chapter.
        for (size_t nextCh = epubChapter + 1; nextCh < epubBook.spine().size(); ++nextCh) {
            std::string text;
            if (epubBook.loadChapterText(nextCh, text) && !text.empty()) {
                epubChapter = nextCh;
                epubChapterText = std::move(text);
                basePage = page = 0;
                offsets.assign(1, 0);
                if (render(sweep(true))) {
                    saveProgress();
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    if (!forward && !page) {
        if (!isEpubBook || epubChapter == 0) return false;
        // Move to the last page of the previous non-empty EPUB spine chapter.
        for (size_t cand = epubChapter; cand > 0; --cand) {
            const size_t prevCh = cand - 1;
            std::string text;
            if (epubBook.loadChapterText(prevCh, text) && !text.empty()) {
                epubChapter = prevCh;
                epubChapterText = std::move(text);
                std::vector<long> chOffsets{0};
                for (;;) {
                    const long nxt = layout(chOffsets.back(), false);
                    if (nxt <= 0) break;
                    if (nxt <= chOffsets.back()) break;
                    chOffsets.push_back(nxt);
                    if ((chOffsets.size() % 8) == 0) {
                        esp_task_wdt_reset();
                        vTaskDelay(1);
                    }
                }
                basePage = 0;
                page = chOffsets.size() - 1;
                offsets.swap(chOffsets);
                if (render(sweep(false))) {
                    saveProgress();
                    return true;
                }
                return false;
            }
        }
        return false;
    }

    if (!forward && page == basePage) {
        const long anchor = offsets.front();
        if (anchor <= 0) { page = basePage = 0; return false; }
        // Reconstruct backwards from at most 32 KiB before anchor so multi-MB files
        // never stall the UI scanning from byte 0.
        constexpr long maxBackWindow = 32 * 1024;
        long windowStart = 0;
        if (anchor > maxBackWindow) {
            windowStart = anchor - maxBackWindow;
            if (isEpubBook) {
                const size_t nl = epubChapterText.find('\n', static_cast<size_t>(windowStart));
                if (nl != std::string::npos && static_cast<long>(nl + 1) < anchor) {
                    windowStart = static_cast<long>(nl + 1);
                }
            } else if (book && std::fseek(book, windowStart, SEEK_SET) == 0) {
                while (windowStart < anchor) {
                    const int c = std::fgetc(book);
                    ++windowStart;
                    if (c == '\n' || c == EOF) break;
                }
                if (windowStart >= anchor) windowStart = anchor - maxBackWindow;
            }
        }
        std::vector<long> earlier{windowStart};
        for (;;) {
            long next = layout(earlier.back(), false);
            if (next <= earlier.back()) { errorPage(Issue::file); return false; }
            if (next >= anchor) break;
            earlier.push_back(next);
            if ((earlier.size() % 8) == 0) {
                esp_task_wdt_reset();
                vTaskDelay(1);
            }
        }
        const size_t added = earlier.size();
        const size_t newBasePage = (windowStart == 0) ? 0 : (basePage >= added ? basePage - added : 0);
        page = newBasePage + added;
        earlier.insert(earlier.end(), offsets.begin(), offsets.end());
        offsets.swap(earlier);
        basePage = newBasePage;
    }
    const size_t previousPage = page;
    if (forward) ++page; else --page;
    if (render(sweep(forward))) {
        saveProgress();
        return true;
    }
    page = previousPage;
    hasNext = page-basePage+1 < offsets.size();
    return false;
}

void enterSleep();
void enterScreenOff();
void shutdownWithScreensaver();

bool inButton(int x,int y,int top) {
    return x>=margin && x<width-margin && y>=top && y<top+72;
}

void tap(int x,int y) {
    if (view == View::fastTest) {
        if (inButton(x, y, fastTestButtonTop(0))) { runFastRefreshTest(); return; }
        if (inButton(x, y, fastTestButtonTop(1))) {
            view = returnView;
            present(papers3::Update::normal, view != View::reading);
        }
        return;
    }
    if (view == View::error) {
        if (issue == Issue::file && inButton(x,y,errorTop()+270)) { goShelf(); return; }
        if (!inButton(x,y,errorTop()+174)) return;
        if (issue == Issue::file) { openBook(path); return; }
        if (issue == Issue::empty && directory != storage::booksDir) directory.resize(directory.rfind('/'));
        scan();
    } else if (view == View::reading) {
        turn(x>=width/3);
    } else {
        const ShelfGrid g = shelfGrid();
        if (directory != storage::booksDir && y >= panel::statusBarHeight && y < g.top) {
            directory.resize(directory.rfind('/'));
            scan();
        } else if (y >= height - shelfFooterH) {
            if (files.size() > pageItems()) turnShelf(x >= width / 2);
        } else if (y >= g.top) {
            const int stepX = g.cellW + g.colGap;
            const int stepY = g.cellH + g.rowGap;
            const int rx = x - margin;
            const int ry = y - g.top;
            if (rx < 0 || ry < 0) return;
            const int c = rx / stepX;
            const int r = ry / stepY;
            if (c < 0 || c >= g.cols || r < 0 || r >= g.rows) return;
            if ((rx % stepX) >= g.cellW || (ry % stepY) >= g.cellH) return;
            const size_t idx = shelfPage * pageItems() + static_cast<size_t>(r * g.cols + c);
            if (idx >= files.size()) return;
            const std::string file = directory + "/" + files[idx].name;
            if (files[idx].isDir) {
                directory = file.substr(0, file.size() - 1);
                scan();
            } else {
                openBook(file);
            }
        }
    }
}

void reflowCurrentReadingPage() {
    if (view != View::reading || offsets.empty()) return;
    const long anchor = offsets[page - basePage];
    offsets.assign(1, anchor);
    basePage = page;
    present(papers3::Update::normal, true);
}

void turnTocPage(bool forward) {
    if (!isEpubBook || epubBook.toc().empty()) return;
    const size_t perPage = panel::tocPageSize(width, height);
    const size_t totalPages = std::max<size_t>(1, (epubBook.toc().size() + perPage - 1) / perPage);
    if (forward) {
        if (tocPage + 1 >= totalPages) return;
        ++tocPage;
    } else {
        if (tocPage == 0) return;
        --tocPage;
    }
    present(papers3::Update::normal, true);
}

void turnFontPage(bool forward) {
    if (fontDisplayLabels.empty()) return;
    const size_t perPage = panel::fontPageSize(width, height);
    const size_t totalPages = std::max<size_t>(1, (fontDisplayLabels.size() + perPage - 1) / perPage);
    if (forward) {
        if (fontPage + 1 >= totalPages) return;
        ++fontPage;
    } else {
        if (fontPage == 0) return;
        --fontPage;
    }
    present(papers3::Update::normal, true);
}

void handleOverlayTap(int x, int y) {
    const bool readingActive = (view == View::reading);
    const bool hasToc = readingActive && isEpubBook && !epubBook.toc().empty();
    const panel::Hit hit = panel::hitTest(x, y, width, height, overlay, readingActive, hasToc);
    switch (hit) {
    case panel::Hit::none:
        return;
    case panel::Hit::dismiss:
        overlay = panel::Overlay::none;
        present(view == View::reading ? papers3::Update::clean : papers3::Update::normal,
                view != View::reading);
        return;
    case panel::Hit::toggleWifi:
        status::setWifiEnabled(!status::wifiEnabled());
        present(papers3::Update::normal, true);
        return;
    case panel::Hit::toggleRotLock:
        rotationLocked = !rotationLocked;
        saveRotationLock();
        present(papers3::Update::normal, true);
        return;
    case panel::Hit::powerButton:
        overlay = panel::Overlay::powerDrawer;
        present(papers3::Update::normal, true);
        return;
    case panel::Hit::powerScreenOff:
        overlay = panel::Overlay::none;
        enterScreenOff();
        return;
    case panel::Hit::powerShutdown:
        overlay = panel::Overlay::none;
        shutdownWithScreensaver();
        return;
    case panel::Hit::powerSleep:
        overlay = panel::Overlay::none;
        enterSleep();
        return;
    case panel::Hit::debugFastTest:
        overlay = panel::Overlay::none;
        runFastRefreshTest();
        return;
    case panel::Hit::fontSize0:
    case panel::Hit::fontSize1:
    case panel::Hit::fontSize2:
    case panel::Hit::fontSize3: {
        const uint8_t nextSize = static_cast<uint8_t>(
            static_cast<int>(hit) - static_cast<int>(panel::Hit::fontSize0));
        if (readingStyle.sizeIndex != nextSize) {
            readingStyle.sizeIndex = nextSize;
            saveReadingStyle();
            reflowCurrentReadingPage();
        }
        return;
    }
    case panel::Hit::spacing0:
    case panel::Hit::spacing1:
    case panel::Hit::spacing2: {
        const uint8_t nextSp = static_cast<uint8_t>(
            static_cast<int>(hit) - static_cast<int>(panel::Hit::spacing0));
        if (readingStyle.spacingIndex != nextSp) {
            readingStyle.spacingIndex = nextSp;
            saveReadingStyle();
            reflowCurrentReadingPage();
        }
        return;
    }
    case panel::Hit::toggleHeader:
        readingStyle.showHeader = !readingStyle.showHeader;
        saveReadingStyle();
        reflowCurrentReadingPage();
        return;
    case panel::Hit::openToc: {
        if (!hasToc) return;
        const auto &toc = epubBook.toc();
        size_t activeIdx = 0;
        for (size_t i = 0; i < toc.size(); ++i) {
            if (toc[i].spineIndex <= epubChapter) activeIdx = i;
        }
        tocPage = activeIdx / panel::tocPageSize(width, height);
        overlay = panel::Overlay::tocDrawer;
        present(papers3::Update::normal, true);
        return;
    }
    case panel::Hit::tocPrevPage:
        turnTocPage(false);
        return;
    case panel::Hit::tocNextPage:
        turnTocPage(true);
        return;
    case panel::Hit::tocItem: {
        if (!hasToc) return;
        const int idx = panel::tocHitIndex(x, y, width, height, tocPage, epubBook.toc().size());
        if (idx < 0) return;
        const uint32_t targetSpine = epubBook.toc()[static_cast<size_t>(idx)].spineIndex;
        overlay = panel::Overlay::none;
        if (loadEpubChapterAt(targetSpine, 0, 0) && render(papers3::Update::clean)) {
            saveProgress();
        } else {
            errorPage(Issue::file);
        }
        return;
    }
    case panel::Hit::openFont: {
        if (card) refreshFontInventory();
        fontPage = activeFontIndex() / panel::fontPageSize(width, height);
        overlay = panel::Overlay::fontDrawer;
        present(papers3::Update::normal, true);
        return;
    }
    case panel::Hit::fontPrevPage:
        turnFontPage(false);
        return;
    case panel::Hit::fontNextPage:
        turnFontPage(true);
        return;
    case panel::Hit::fontItem: {
        const int idx = panel::fontHitIndex(x, y, width, height, fontPage, fontDisplayLabels.size());
        if (idx < 0) return;
        const std::string nextFile = (idx == 0) ? std::string() : availableFontFiles[static_cast<size_t>(idx - 1)];
        overlay = panel::Overlay::none;
        const bool changed = (nextFile != selectedFontFile) || (idx > 0 && !hasCustomFont);
        if (changed) {
            selectedFontFile = nextFile;
            applySelectedFont();
            saveSelectedFontName();
            if (view == View::reading && !offsets.empty()) {
                const long anchor = offsets[page - basePage];
                offsets.assign(1, anchor);
                basePage = page;
            }
            present(papers3::Update::clean, view != View::reading);
        } else {
            present(view == View::reading ? papers3::Update::clean : papers3::Update::normal,
                    view != View::reading);
        }
        return;
    }
    }
}

void applyRotation(EpdRotation next) {
    rotation = next;
    epd_set_rotation(next);
    width = epd_rotated_display_width();
    height = epd_rotated_display_height();
}

// GT911 reports the default portrait frame. epdiy maps that frame to native
// panel pixels as (y, 539-x); invert the current rotation from there.
void mapTouch(int &x, int &y) {
    const int tx = x, ty = y;
    switch (rotation) {
    case EPD_ROT_LANDSCAPE: x = ty; y = 539 - tx; break;
    case EPD_ROT_PORTRAIT: x = 539 - tx; y = 959 - ty; break;
    case EPD_ROT_INVERTED_LANDSCAPE: x = 959 - ty; y = tx; break;
    case EPD_ROT_INVERTED_PORTRAIT: break;
    }
}

void reorient(EpdRotation next) {
    const size_t firstEntry = shelfPage * pageItems();
    applyRotation(next);
    ESP_LOGI("reader", "Rotated to %d (%dx%d)", static_cast<int>(next), width, height);
    if (view == View::reading) {
        // Keep the first character of the current page at the top of the new layout.
        const long anchor = offsets[page-basePage];
        offsets.assign(1, anchor);
        basePage = page;
        render(papers3::Update::normal);
    } else if (view == View::shelf) {
        shelfPage = firstEntry / pageItems();
        shelf(papers3::Update::normal);
    } else if (view == View::fastTest) {
        present(papers3::Update::normal, true);
    } else {
        errorPage(issue, papers3::Update::normal);
    }
}

bool remoteTurn(bool forward) {
    if (overlay != panel::Overlay::none) return false;
    if (view == View::reading) return turn(forward);
    if (view != View::shelf) return false;
    return turnShelf(forward);
}

void enterSleep() {
    sleeping = true;
    overlay = panel::Overlay::none;
    ESP_LOGI("reader", "Entering screensaver standby");
    const bool cardReady = card != nullptr || mountCard();
    screensaver::render(paper, rotation, width, height, cardReady, centered);
    refreshScreen(papers3::Update::clean, papers3::BandTiming::staggered);
    papers3::releasePower();
    // Unmount SD while sleeping: zero background SPI polling and safe card swap during standby.
    unmountCard(true);
}

void enterScreenOff() {
    sleeping = true;
    overlay = panel::Overlay::none;
    ESP_LOGI("reader", "Clearing screen and entering standby");
    beginPage();
    refreshScreen(papers3::Update::clean, papers3::BandTiming::staggered);
    papers3::releasePower();
    unmountCard(true);
}

void wake() {
    if (!sleeping) return;
    sleeping = false;
    overlay = panel::Overlay::none;
    ESP_LOGI("reader", "Waking from standby");
    if (view == View::reading && !path.empty()) {
        if (!mountCard()) {
            directory = storage::booksDir;
            errorPage(Issue::card, papers3::Update::clean);
            return;
        }
        struct stat st{};
        if (stat(path.c_str(), &st) == 0 &&
            (S_ISREG(st.st_mode) || (S_ISDIR(st.st_mode) && hasExtension(path, ".epub")))) {
            openBook(path, papers3::Update::clean, true);
        } else {
            directory = storage::booksDir;
            scan(0, papers3::Update::clean);
        }
        return;
    }
    if (view == View::shelf || view == View::error) {
        const size_t prevShelfPage = (view == View::shelf) ? shelfPage : 0;
        scan(prevShelfPage, papers3::Update::clean);
        return;
    }
    present(papers3::Update::clean, true);
}

// Lightweight awake-only SD card hot-plug detector (PaperS3 has no hardware CD pin).
// Returns true when a removal or insertion event changed the UI.
bool pollSdHotplug() {
    if (card) {
        if (sdmmc_get_status(card) == ESP_OK) return false;
        // Confirm once after a short debounce to avoid transient SPI hiccups.
        vTaskDelay(pdMS_TO_TICKS(80));
        if (sdmmc_get_status(card) == ESP_OK) return false;
        ESP_LOGW("reader", "SD card removed while awake");
        const bool leavingReading = (view == View::reading);
        unmountCard(true);
        directory = storage::booksDir;
        errorPage(Issue::card, leavingReading ? papers3::Update::clean : papers3::Update::normal);
        return true;
    }

    if (mountCard()) {
        ESP_LOGI("reader", "SD card inserted while awake");
        overlay = panel::Overlay::none;
        directory = storage::booksDir;
        scan(0, papers3::Update::normal);
        return true;
    }
    return false;
}

void powerOff() {
    ESP_LOGI("reader", "Powering off PaperS3");
    esp_task_wdt_delete(nullptr);
    papers3::releasePower();
    unmountCard(false);
    if (store) { nvs_close(store); store = 0; }
    vTaskDelay(pdMS_TO_TICKS(100));
    // PaperS3's power-hold latch requires pulses on GPIO44 to cut battery power.
    gpio_set_direction(powerHoldPin, GPIO_MODE_OUTPUT);
    for (int i = 0; i < 5; ++i) {
        gpio_set_level(powerHoldPin, 0);
        vTaskDelay(pdMS_TO_TICKS(50));
        gpio_set_level(powerHoldPin, 1);
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    esp_deep_sleep_start();
}

void shutdownWithScreensaver() {
    ESP_LOGI("reader", "Manual shutdown with screensaver");
    const bool cardReady = card != nullptr || mountCard();
    screensaver::render(paper, rotation, width, height, cardReady, centered);
    refreshScreen(papers3::Update::clean, papers3::BandTiming::staggered);
    powerOff();
}
}

extern "C" void app_main() {
    ESP_LOGI("reader", "Boot reset_reason=%d free_dram=%lu free_psram=%lu stack_hwm=%lu",
             static_cast<int>(esp_reset_reason()),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL)),
             static_cast<unsigned long>(heap_caps_get_free_size(MALLOC_CAP_SPIRAM)),
             static_cast<unsigned long>(uxTaskGetStackHighWaterMark(nullptr)));
    ESP_ERROR_CHECK(esp_task_wdt_add(nullptr));
    ESP_ERROR_CHECK(eh_agent_start());
    ESP_ERROR_CHECK(eh_manage_wifi());
    paper = papers3::initDisplay();
    esp_task_wdt_reset();
    auto touchConfig = touchPanel.config();
    touchConfig.pin_sda = 41;
    touchConfig.pin_scl = 42;
    touchConfig.pin_int = 48;
    touchConfig.i2c_port = 1;
    touchConfig.freq = 400000;
    touchPanel.config(touchConfig);
    ESP_ERROR_CHECK(touchPanel.init() ? ESP_OK : ESP_FAIL);
    if (orientation::begin()) {
        // Lay out the first page in the pose the reader is held in.
        for (int attempt = 0; attempt < 5; ++attempt) {
            vTaskDelay(pdMS_TO_TICKS(20));
            EpdRotation pose;
            if (orientation::read(pose)) { applyRotation(pose); break; }
        }
    }
    initEmbeddedFonts();
    status::begin(true);
    remote::begin();
    if (nvs_open("sdreader", NVS_READWRITE, &store) != ESP_OK)
        ESP_LOGW("reader", "Unable to open bookmark storage");
    loadRotationLock();
    loadReadingStyle();
    loadSelectedFontName();
    esp_task_wdt_reset();
    scan();
    esp_task_wdt_reset();
    // Stage 1: show screensaver and release EPD rails after 10 minutes idle.
    // Stage 2: power off on battery after 1 hour idle.
    constexpr TickType_t sleepTimeout = pdMS_TO_TICKS(10u * 60u * 1000u);
    constexpr TickType_t powerOffTimeout = pdMS_TO_TICKS(60u * 60u * 1000u);
    constexpr TickType_t longPressTime = pdMS_TO_TICKS(700u);
    constexpr TickType_t stuckTouchTimeout = pdMS_TO_TICKS(4000u);
    TickType_t lastContact = xTaskGetTickCount();
    TickType_t batteryIdleSince = lastContact;
    TickType_t pressStart = 0;
    TickType_t pressedSince = 0;
    bool tracking = false;
    bool ignoreTouchRelease = false;
    int sx = 0, sy = 0, ex = 0, ey = 0, travel = 0;
    TickType_t lastPose = 0;
    TickType_t lastSdPoll = lastContact;
    for (;;) {
        esp_task_wdt_reset();
        // Keep all I2C_NUM_1 access (GT911, BMI270, BM8563) strictly on app_main.
        status::syncRtcIfPending();
        // The GT911 reports 540x960 portrait coordinates directly on PaperS3.
        lgfx::touch_point_t touch{};
        bool pressed = touchPanel.getTouchRaw(&touch, 1) > 0;
        int tx = touch.x, ty = touch.y;
        if (pressed) mapTouch(tx, ty);
        TickType_t now = xTaskGetTickCount();
        if (pressed) {
            if (!pressedSince) pressedSince = now;
            if (now - pressedSince >= stuckTouchTimeout) {
                ESP_LOGW("reader", "Touch stuck for >4s, reinitializing GT911");
                touchPanel.init();
                tracking = false;
                ignoreTouchRelease = false;
                pressedSince = 0;
                pressed = false;
            }
        } else {
            pressedSince = 0;
        }

        if (sleeping) {
            if (status::usbConnected()) batteryIdleSince = now;
            if (pressed) {
                wake();
                now = xTaskGetTickCount();
                lastContact = now;
                batteryIdleSince = now;
                lastPose = now;
                lastSdPoll = now;
                ignoreTouchRelease = true;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            remote::Command command;
            if (remote::receive(command)) {
                wake();
                now = xTaskGetTickCount();
                lastContact = now;
                batteryIdleSince = now;
                lastPose = now;
                lastSdPoll = now;
                remote::reply(command, true);
                while (remote::receive(command)) remote::reply(command, false);
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            if (!status::usbConnected() && now - batteryIdleSince >= powerOffTimeout) {
                powerOff();
            }
            vTaskDelay(pdMS_TO_TICKS(60));
            continue;
        }

        if (ignoreTouchRelease) {
            if (pressed) {
                lastContact = now;
                batteryIdleSince = now;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
            ignoreTouchRelease = false;
        }

        if (pressed) {
            lastContact = now;
            batteryIdleSince = now;
        }
        remote::Command command;
        while (remote::receive(command)) {
            const bool acted = remoteTurn(command.forward);
            now = xTaskGetTickCount();
            lastContact = now;
            batteryIdleSince = now;
            remote::reply(command, acted);
        }
        EpdRotation next;
        if (!tracking && !rotationLocked && overlay == panel::Overlay::none &&
            view != View::fastTest && now - lastPose >= pdMS_TO_TICKS(100)) {
            lastPose = now;
            if (orientation::changed(rotation, next)) {
                reorient(next);
                now = xTaskGetTickCount();
                lastContact = now;
                batteryIdleSince = now;
            }
        }
        if (!tracking && pressed) {
            sx = ex = tx; sy = ey = ty; travel = 0; tracking = true; pressStart = now;
        }
        if (tracking && pressed) {
            ex = tx; ey = ty;
            travel = std::max(travel, std::max(std::abs(ex - sx), std::abs(ey - sy)));
            // Long-press on the Power tile in the control panel opens the bottom Debug drawer.
            if (overlay == panel::Overlay::control && travel <= 24 &&
                panel::inPowerTile(sx, sy, width, height, view == View::reading) &&
                now - pressStart >= longPressTime) {
                tracking = false;
                ignoreTouchRelease = true;
                overlay = panel::Overlay::debugDrawer;
                present(papers3::Update::normal, true);
                now = xTaskGetTickCount();
                lastContact = now;
                batteryIdleSince = now;
                vTaskDelay(pdMS_TO_TICKS(20));
                continue;
            }
        }
        if (tracking && !pressed) {
            tracking = false;
            if (overlay != panel::Overlay::none) {
                if (overlay == panel::Overlay::control &&
                    sy - ey >= 54 && sy - ey > std::abs(ex - sx)) {
                    overlay = panel::Overlay::none;
                    present(view == View::reading ? papers3::Update::clean : papers3::Update::normal,
                            view != View::reading);
                } else if (overlay == panel::Overlay::tocDrawer &&
                           std::abs(ex - sx) >= 54 && std::abs(ex - sx) > std::abs(ey - sy)) {
                    turnTocPage(ex < sx);
                } else if (overlay == panel::Overlay::fontDrawer &&
                           std::abs(ex - sx) >= 54 && std::abs(ex - sx) > std::abs(ey - sy)) {
                    turnFontPage(ex < sx);
                } else if (travel <= 24) {
                    handleOverlayTap(ex, ey);
                    if (touchSampled()) ignoreTouchRelease = true;
                }
            } else if (sy < 72 && ey - sy >= 54 && ey - sy > std::abs(ex - sx)) {
                // Swipe down from the top edge opens the 1/3 control panel (with status bar).
                overlay = panel::Overlay::control;
                present(papers3::Update::normal, true);
            } else if (view == View::reading && sy - ey >= 54 && sy - ey > std::abs(ex - sx)) {
                goShelf();
                if (touchSampled()) ignoreTouchRelease = true;
            } else if (view == View::shelf && std::abs(ex - sx) >= 54 &&
                       std::abs(ex - sx) > std::abs(ey - sy)) {
                // Swipe left for next shelf page, swipe right for previous shelf page.
                turnShelf(ex < sx);
            } else if (travel <= 20) {
                tap(ex, ey);
                if (touchSampled()) ignoreTouchRelease = true;
            }
            now = xTaskGetTickCount();
            lastContact = now;
            batteryIdleSince = now;
        }
        const TickType_t sdPollInterval = card ? pdMS_TO_TICKS(1500) : pdMS_TO_TICKS(2000);
        if (!tracking && !pressed && view != View::fastTest &&
            now - lastSdPoll >= sdPollInterval) {
            lastSdPoll = now;
            if (pollSdHotplug()) {
                now = xTaskGetTickCount();
                lastContact = now;
                batteryIdleSince = now;
                lastSdPoll = now;
                continue;
            }
        }
        if (!sleeping && !tracking && !pressed && now - lastContact >= sleepTimeout) {
            enterSleep();
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
