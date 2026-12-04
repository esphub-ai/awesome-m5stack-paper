#include "panel.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace panel {
namespace {
constexpr int padX = 24;
constexpr int tileGap = 16;

struct Rect {
    int x, y, w, h;
    bool contains(int px, int py) const {
        return px >= x && px < x + w && py >= y && py < y + h;
    }
};

void drawCenteredIn(const std::string &s, int left, int w, int y, const TextRenderer &text) {
    const int tw = text.measure(s);
    const int x = left + std::max(0, (w - tw) / 2);
    text.draw(s, x, y);
}

void drawCenteredSmallIn(const std::string &s, int left, int w, int y, const TextRenderer &text) {
    if (!text.drawSmall || !text.measureSmall) {
        drawCenteredIn(s, left, w, y, text);
        return;
    }
    const int tw = text.measureSmall(s);
    const int x = left + std::max(0, (w - tw) / 2);
    text.drawSmall(s, x, y);
}

std::string truncateSmall(const std::string &s, int maxW, const TextRenderer &text) {
    auto meas = text.measureSmall ? text.measureSmall : text.measure;
    if (meas(s) <= maxW) return s;
    const int dotsW = meas("...");
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        // Advance one UTF-8 codepoint.
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c >= 0xf0) ? 4 : (c >= 0xe0) ? 3 : (c >= 0xc0) ? 2 : 1;
        if (i + len > s.size()) len = s.size() - i;
        std::string next = out + s.substr(i, len);
        if (meas(next) + dotsW > maxW) break;
        out = std::move(next);
        i += len;
    }
    return out + "...";
}

void drawThickRect(const Rect &r, int thickness, uint8_t color, uint8_t *paper) {
    for (int i = 0; i < thickness; ++i) {
        epd_draw_rect({r.x + i, r.y + i, r.w - 2 * i, r.h - 2 * i}, color, paper);
    }
}

void drawArc(int cx, int cy, int r, int degStart, int degEnd, uint8_t color, uint8_t *paper) {
    constexpr double pi = 3.14159265358979323846;
    for (int deg = degStart; deg <= degEnd; deg += 2) {
        const double rad = deg * pi / 180.0;
        const int x = cx + static_cast<int>(std::lround(r * std::cos(rad)));
        const int y = cy + static_cast<int>(std::lround(r * std::sin(rad)));
        epd_draw_pixel(x, y, color, paper);
        epd_draw_pixel(x, y + 1, color, paper);
    }
}

// Vector Wi-Fi icon centered horizontally at cx with bottom dot at bottomY.
void drawWifiIcon(int cx, int bottomY, int scale, bool enabled, bool connected, uint8_t *paper) {
    const uint8_t color = !enabled ? 0x80 : (connected ? 0x10 : 0x60);
    const int dotR = std::max(2, scale / 8);
    epd_fill_circle(cx, bottomY - dotR, dotR, color, paper);
    drawArc(cx, bottomY - dotR, scale * 4 / 10, -135, -45, color, paper);
    drawArc(cx, bottomY - dotR, scale * 7 / 10, -135, -45, color, paper);
    drawArc(cx, bottomY - dotR, scale, -135, -45, color, paper);
    if (!enabled) {
        const int half = scale * 65 / 100;
        epd_draw_line(cx - half, bottomY - scale - 1, cx + half, bottomY + 1, 0x20, paper);
        epd_draw_line(cx - half, bottomY - scale, cx + half, bottomY + 2, 0x20, paper);
    }
}

// Vector Rotation-Lock icon centered at (cx, cy).
void drawRotationIcon(int cx, int cy, int r, bool locked, uint8_t *paper) {
    const uint8_t color = locked ? 0x10 : 0x30;
    drawArc(cx, cy, r, -145, 55, color, paper);
    drawArc(cx, cy, r, 35, 145, color, paper);
    const int ax = cx + static_cast<int>(r * 0.72f);
    const int ay = cy - static_cast<int>(r * 0.68f);
    epd_draw_line(ax, ay, ax - 7, ay - 2, color, paper);
    epd_draw_line(ax, ay, ax - 1, ay - 7, color, paper);
    if (locked) {
        const int bw = 12, bh = 10;
        epd_fill_rect({cx - bw / 2, cy - 1, bw, bh}, 0x20, paper);
        drawArc(cx, cy - 2, 4, -180, 0, 0x20, paper);
    } else {
        epd_draw_circle(cx, cy, 3, 0x50, paper);
    }
}

// Vector IEC Power icon centered at (cx, cy).
void drawPowerIcon(int cx, int cy, int r, uint8_t *paper) {
    drawArc(cx, cy, r, -50, 230, 0x10, paper);
    drawArc(cx, cy, r - 1, -50, 230, 0x10, paper);
    epd_fill_rect({cx - 1, cy - r - 2, 3, r + 3}, 0x10, paper);
}

// Vector battery icon (36x18 body + 3px nub) at (x, y).
void drawBatteryIcon(int x, int y, int pct, bool charging, uint8_t *paper) {
    epd_draw_rect({x, y, 36, 18}, 0x20, paper);
    epd_fill_rect({x + 36, y + 5, 3, 8}, 0x20, paper);
    if (pct >= 0) {
        const int clamped = std::max(0, std::min(100, pct));
        const int fillW = (clamped * 30 + 50) / 100;
        if (fillW > 0) {
            const uint8_t fill = clamped <= 15 ? 0x70 : 0x20;
            epd_fill_rect({x + 3, y + 3, fillW, 12}, fill, paper);
        }
    }
    if (charging) {
        const int cx = x - 9, cy = y + 9;
        epd_draw_hline(cx - 4, cy, 9, 0x10, paper);
        epd_draw_vline(cx, cy - 4, 9, 0x10, paper);
    }
}

// Compact battery icon (28x13 body + 2px nub) for the minimal reading header.
void drawCompactBatteryIcon(int x, int y, int pct, bool charging, uint8_t *paper) {
    epd_draw_rect({x, y, 28, 13}, 0x40, paper);
    epd_fill_rect({x + 28, y + 3, 2, 7}, 0x40, paper);
    if (pct >= 0) {
        const int clamped = std::max(0, std::min(100, pct));
        const int fillW = (clamped * 24 + 50) / 100;
        if (fillW > 0) {
            const uint8_t fill = clamped <= 15 ? 0x80 : 0x30;
            epd_fill_rect({x + 2, y + 2, fillW, 9}, fill, paper);
        }
    }
    if (charging) {
        const int cx = x - 7, cy = y + 6;
        epd_draw_hline(cx - 3, cy, 7, 0x30, paper);
        epd_draw_vline(cx, cy - 3, 7, 0x30, paper);
    }
}

Rect controlTileRect(int index, int width, int height, bool readingActive) {
    const int tileW = (width - 2 * padX - 2 * tileGap) / 3;
    const bool landscape = width > height;
    if (readingActive) {
        if (landscape) {
            return {padX + index * (tileW + tileGap), statusBarHeight + 12, tileW, 74};
        }
        return {padX + index * (tileW + tileGap), statusBarHeight + 14, tileW, 132};
    }
    const int panelH = controlHeight(height, false);
    const int bodyTop = statusBarHeight;
    const int bodyH = panelH - bodyTop;
    const int tileH = landscape ? std::min(92, bodyH - 38) : std::min(176, bodyH - 86);
    const int tileY = bodyTop + (bodyH - tileH) / 2 - (landscape ? 6 : 8);
    return {padX + index * (tileW + tileGap), tileY, tileW, tileH};
}

// Typography controls layout (only visible when readingActive == true).
Rect fontSizeRect(int index, int width, int height) {
    const bool landscape = width > height;
    constexpr int labelW = 68;
    constexpr int gap = 8;
    if (landscape) {
        const int rowY = statusBarHeight + 108;
        const int left = padX + labelW;
        const int btnW = 104;
        return {left + index * (btnW + gap), rowY, btnW, 50};
    }
    const int rowY = statusBarHeight + 178;
    const int left = padX + labelW;
    const int avail = width - padX - left;
    const int btnW = (avail - 3 * gap) / 4;
    return {left + index * (btnW + gap), rowY, btnW, 56};
}

Rect spacingRect(int index, int width, int height) {
    const bool landscape = width > height;
    constexpr int labelW = 68;
    constexpr int gap = 8;
    if (landscape) {
        const int rowY = statusBarHeight + 170;
        const int left = padX + labelW;
        const int btnW = 116;
        return {left + index * (btnW + gap), rowY, btnW, 50};
    }
    const int rowY = statusBarHeight + 248;
    const int left = padX + labelW;
    const int btnW = 84;
    return {left + index * (btnW + gap), rowY, btnW, 56};
}

Rect headerToggleRect(int width, int height) {
    const bool landscape = width > height;
    if (landscape) {
        const int rowY = statusBarHeight + 108;
        const int btnW = 176;
        return {width - padX - btnW, rowY, btnW, 50};
    }
    const int rowY = statusBarHeight + 248;
    const int left = padX + 68 + 3 * 84 + 2 * 8 + 14;
    return {left, rowY, width - padX - left, 56};
}

Rect tocButtonRect(int width, int height) {
    const bool landscape = width > height;
    if (landscape) {
        const int rowY = statusBarHeight + 170;
        const int btnW = 176;
        return {width - padX - btnW, rowY, btnW, 50};
    }
    const int rowY = statusBarHeight + 318;
    const int btnW = (width - 2 * padX - 12) / 2;
    return {padX, rowY, btnW, 52};
}

Rect fontButtonRect(int width, int height, bool hasToc) {
    const bool landscape = width > height;
    if (landscape) {
        const int rowY = statusBarHeight + 108;
        const int btnW = 196;
        return {width - padX - 176 - 12 - btnW, rowY, btnW, 50};
    }
    const int rowY = statusBarHeight + 318;
    if (hasToc) {
        const int tocW = (width - 2 * padX - 12) / 2;
        const int left = padX + tocW + 12;
        return {left, rowY, width - padX - left, 52};
    }
    return {padX, rowY, 212, 52};
}

int tocDrawerTop(int width, int height) {
    return width > height ? statusBarHeight : 176;
}

int tocRowHeight(int width, int height) {
    return width > height ? 60 : 66;
}

int tocListTop(int width, int height) {
    return tocDrawerTop(width, height) + 68;
}

int tocFooterTop(int height) {
    return height - 66;
}

Rect tocPrevRect(int height) {
    return {padX, tocFooterTop(height) + 6, 150, 50};
}

Rect tocNextRect(int width, int height) {
    return {width - padX - 150, tocFooterTop(height) + 6, 150, 50};
}

std::string truncateNormal(const std::string &s, int maxW, const TextRenderer &text) {
    if (text.measure(s) <= maxW) return s;
    const int dotsW = text.measure("...");
    std::string out;
    size_t i = 0;
    while (i < s.size()) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        size_t len = (c >= 0xf0) ? 4 : (c >= 0xe0) ? 3 : (c >= 0xc0) ? 2 : 1;
        if (i + len > s.size()) len = s.size() - i;
        std::string next = out + s.substr(i, len);
        if (text.measure(next) + dotsW > maxW) break;
        out = std::move(next);
        i += len;
    }
    return out + "...";
}

int powerDrawerTop(int width, int height) {
    const bool landscape = width > height;
    const int drawerH = landscape ? 172 : 324;
    return height - drawerH;
}

Rect powerActionRect(int index, int width, int height) {
    const int top = powerDrawerTop(width, height);
    const bool landscape = width > height;
    if (landscape) {
        const int btnW = (width - 2 * padX - 2 * tileGap) / 3;
        return {padX + index * (btnW + tileGap), top + 78, btnW, 74};
    }
    return {padX, top + 78 + index * 80, width - 2 * padX, 68};
}

int debugDrawerTop(int height) {
    return height - 172;
}

Rect debugActionRect(int width, int height) {
    const int top = debugDrawerTop(height);
    return {padX, top + 78, width - 2 * padX, 72};
}

void drawTile(const Rect &r, bool active, bool landscape, const std::string &title,
              int iconKind, const status::Snapshot &snap, bool rotLocked,
              const TextRenderer &text, uint8_t *paper) {
    epd_fill_rect({r.x, r.y, r.w, r.h}, active ? 0xe0 : 0xff, paper);
    drawThickRect(r, active ? 2 : 1, active ? 0x20 : 0x70, paper);

    if (landscape) {
        const int icx = r.x + 54;
        const int icy = r.y + r.h / 2;
        if (iconKind == 0) drawWifiIcon(icx, icy + 10, 20, snap.wifiEnabled, snap.wifiConnected, paper);
        else if (iconKind == 1) drawRotationIcon(icx, icy, 17, rotLocked, paper);
        else drawPowerIcon(icx, icy, 17, paper);
        text.draw(title, r.x + 94, r.y + (r.h - 30) / 2);
    } else {
        const int icx = r.x + r.w / 2;
        const int icy = r.y + (r.h >= 150 ? 58 : 44);
        const int iconScale = r.h >= 150 ? 28 : 24;
        const int iconR = r.h >= 150 ? 23 : 19;
        if (iconKind == 0) drawWifiIcon(icx, icy + iconScale / 2, iconScale, snap.wifiEnabled, snap.wifiConnected, paper);
        else if (iconKind == 1) drawRotationIcon(icx, icy, iconR, rotLocked, paper);
        else drawPowerIcon(icx, icy, iconR, paper);
        const int labelY = r.y + (r.h >= 150 ? 116 : r.h - 42);
        drawCenteredIn(title, r.x, r.w, labelY, text);
    }
}

void drawSegmentButton(const Rect &r, const std::string &label, bool active,
                       const TextRenderer &text, uint8_t *paper) {
    epd_fill_rect({r.x, r.y, r.w, r.h}, active ? 0xe0 : 0xff, paper);
    drawThickRect(r, active ? 2 : 1, active ? 0x20 : 0x80, paper);
    drawCenteredIn(label, r.x, r.w, r.y + (r.h - 30) / 2, text);
}

void drawDrawerFrame(uint8_t *paper, int width, int height, int top,
                     const std::string &title, const TextRenderer &text) {
    epd_draw_hline(0, top - 1, width, 0xa0, paper);
    epd_fill_rect({0, top, width, 2}, 0x20, paper);
    epd_fill_rect({0, top + 2, width, height - top - 2}, 0xff, paper);
    epd_fill_rect({width / 2 - 28, top + 10, 56, 4}, 0x90, paper);
    drawCenteredIn(title, 0, width, top + 24, text);
    epd_draw_hline(padX, top + 64, width - 2 * padX, 0xc0, paper);
}

void drawDrawerButton(const Rect &r, const std::string &label, uint8_t fill,
                      const TextRenderer &text, uint8_t *paper) {
    epd_fill_rect({r.x, r.y, r.w, r.h}, fill, paper);
    drawThickRect(r, 1, 0x30, paper);
    drawCenteredIn(label, r.x, r.w, r.y + (r.h - 30) / 2, text);
}
} // namespace

int controlHeight(int height, bool readingActive, bool hasToc) {
    if (!readingActive) return height / 3;
    if (height <= 600) return 292;
    return hasToc ? 478 : 446;
}

size_t tocPageSize(int width, int height) {
    const int avail = tocFooterTop(height) - tocListTop(width, height);
    const int rh = tocRowHeight(width, height);
    return static_cast<size_t>(std::max(1, avail / rh));
}

int tocHitIndex(int x, int y, int width, int height, size_t tocPage, size_t totalItems) {
    if (x < padX || x >= width - padX) return -1;
    const int listTop = tocListTop(width, height);
    const int footerTop = tocFooterTop(height);
    if (y < listTop || y >= footerTop) return -1;
    const int row = (y - listTop) / tocRowHeight(width, height);
    const size_t perPage = tocPageSize(width, height);
    if (row < 0 || static_cast<size_t>(row) >= perPage) return -1;
    const size_t idx = tocPage * perPage + static_cast<size_t>(row);
    return idx < totalItems ? static_cast<int>(idx) : -1;
}

size_t fontPageSize(int width, int height) {
    return tocPageSize(width, height);
}

int fontHitIndex(int x, int y, int width, int height, size_t fontPage, size_t totalItems) {
    return tocHitIndex(x, y, width, height, fontPage, totalItems);
}

void drawStatusBar(uint8_t *paper, int width, const status::Snapshot &snap,
                   const TextRenderer &text) {
    epd_fill_rect({0, 0, width, statusBarHeight}, 0xff, paper);
    epd_draw_hline(0, statusBarHeight - 1, width, 0xb0, paper);

    // Left: wall-clock time.
    text.draw(snap.timeText, padX, 8);

    // Right: clean icon-only battery and Wi-Fi indicators.
    const int batX = width - padX - 39;
    drawBatteryIcon(batX, 14, snap.batteryPct, snap.charging, paper);

    const int wifiCx = batX - (snap.charging ? 34 : 24);
    drawWifiIcon(wifiCx, 32, 18, snap.wifiEnabled, snap.wifiConnected, paper);
}

void drawReadingHeader(uint8_t *paper, int width, int marginX,
                       const status::Snapshot &snap,
                       const std::string &bookTitle, int progressPermille,
                       const TextRenderer &text) {
    auto drawSm = text.drawSmall ? text.drawSmall : text.draw;
    auto measSm = text.measureSmall ? text.measureSmall : text.measure;

    const int clampedPermille = std::max(0, std::min(1000, progressPermille));
    const int pct = (clampedPermille + 5) / 10;
    const int textY = 12;

    // Left: compact wall-clock time.
    const std::string timeStr = snap.timeText;
    drawSm(timeStr, marginX, textY);
    const int leftEdge = marginX + measSm(timeStr) + 16;

    // Right: compact battery icon + percentage.
    const int batX = width - marginX - 30;
    drawCompactBatteryIcon(batX, 17, snap.batteryPct, snap.charging, paper);

    char pctBuf[16];
    std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", pct);
    const int pctW = measSm(pctBuf);
    const int pctX = batX - (snap.charging ? 18 : 10) - pctW;
    drawSm(pctBuf, pctX, textY);

    // Center: truncated book title.
    const int rightEdge = pctX - 14;
    const int availTitleW = std::max(0, rightEdge - leftEdge);
    if (availTitleW >= 40 && !bookTitle.empty()) {
        const std::string title = truncateSmall(bookTitle, availTitleW, text);
        const int tw = measSm(title);
        int tx = (width - tw) / 2;
        if (tx < leftEdge) tx = leftEdge;
        if (tx + tw > rightEdge) tx = std::max(leftEdge, rightEdge - tw);
        drawSm(title, tx, textY);
    }

    // Hairline progress bar directly beneath the header.
    const int trackX = marginX;
    const int trackW = width - 2 * marginX;
    epd_draw_hline(trackX, 44, trackW, 0xc0, paper);
    const int fillW = (trackW * clampedPermille + 500) / 1000;
    if (fillW > 0) {
        epd_fill_rect({trackX, 43, fillW, 3}, 0x20, paper);
    }
}

void drawOverlay(uint8_t *paper, int width, int height, Overlay overlay,
                 const status::Snapshot &snap, bool rotationLocked,
                 const ReadingContext &readingCtx, const TextRenderer &text) {
    if (overlay == Overlay::none) return;

    if (overlay == Overlay::tocDrawer && readingCtx.toc) {
        drawStatusBar(paper, width, snap, text);
        const auto &toc = *readingCtx.toc;
        const int top = tocDrawerTop(width, height);
        char hdrBuf[64];
        std::snprintf(hdrBuf, sizeof(hdrBuf), "章节目录（%u）", static_cast<unsigned>(toc.size()));
        drawDrawerFrame(paper, width, height, top, hdrBuf, text);

        const size_t perPage = tocPageSize(width, height);
        const size_t totalPages = std::max<size_t>(1, (toc.size() + perPage - 1) / perPage);
        const size_t curPage = std::min(readingCtx.tocPage, totalPages - 1);
        const int listTop = tocListTop(width, height);
        const int rh = tocRowHeight(width, height);

        int activeIdx = -1;
        for (size_t i = 0; i < toc.size(); ++i) {
            if (toc[i].spineIndex <= readingCtx.currentSpine) activeIdx = static_cast<int>(i);
        }

        for (size_t r = 0; r < perPage && curPage * perPage + r < toc.size(); ++r) {
            const size_t idx = curPage * perPage + r;
            const int ry = listTop + static_cast<int>(r) * rh;
            const bool isActive = (static_cast<int>(idx) == activeIdx);
            if (isActive) {
                epd_fill_rect({padX, ry + 2, width - 2 * padX, rh - 4}, 0xe8, paper);
                epd_fill_rect({padX, ry + 8, 4, rh - 16}, 0x10, paper);
            }
            const int tx = padX + 16;
            const std::string label = truncateNormal(toc[idx].title, width - 2 * padX - 28, text);
            text.draw(label, tx, ry + (rh - 30) / 2);
            epd_draw_hline(padX, ry + rh - 1, width - 2 * padX, 0xd8, paper);
        }

        const int ft = tocFooterTop(height);
        epd_draw_hline(padX, ft, width - 2 * padX, 0xb0, paper);
        if (curPage > 0) {
            drawDrawerButton(tocPrevRect(height), "上一页", 0xff, text, paper);
        }
        if (curPage + 1 < totalPages) {
            drawDrawerButton(tocNextRect(width, height), "下一页", 0xff, text, paper);
        }
        char pageBuf[32];
        std::snprintf(pageBuf, sizeof(pageBuf), "%u / %u",
                      static_cast<unsigned>(curPage + 1), static_cast<unsigned>(totalPages));
        drawCenteredSmallIn(pageBuf, 0, width, ft + 20, text);
        return;
    }

    if (overlay == Overlay::fontDrawer && readingCtx.fontList) {
        drawStatusBar(paper, width, snap, text);
        const auto &fonts = *readingCtx.fontList;
        const int top = tocDrawerTop(width, height);
        char hdrBuf[64];
        std::snprintf(hdrBuf, sizeof(hdrBuf), "正文字体（%u）", static_cast<unsigned>(fonts.size()));
        drawDrawerFrame(paper, width, height, top, hdrBuf, text);

        const size_t perPage = fontPageSize(width, height);
        const size_t totalPages = std::max<size_t>(1, (fonts.size() + perPage - 1) / perPage);
        const size_t curPage = std::min(readingCtx.fontPage, totalPages - 1);
        const int listTop = tocListTop(width, height);
        const int rh = tocRowHeight(width, height);
        auto drawSm = text.drawSmall ? text.drawSmall : text.draw;
        auto measSm = text.measureSmall ? text.measureSmall : text.measure;

        for (size_t r = 0; r < perPage && curPage * perPage + r < fonts.size(); ++r) {
            const size_t idx = curPage * perPage + r;
            const int ry = listTop + static_cast<int>(r) * rh;
            const bool isActive = (idx == readingCtx.activeFontIndex);
            if (isActive) {
                epd_fill_rect({padX, ry + 2, width - 2 * padX, rh - 4}, 0xe8, paper);
                epd_fill_rect({padX, ry + 8, 4, rh - 16}, 0x10, paper);
            }
            const int badgeW = isActive ? (measSm("当前") + 20) : 0;
            const int tx = padX + 16;
            const int maxLabelW = std::max(80, width - 2 * padX - 28 - badgeW);
            const std::string label = truncateNormal(fonts[idx], maxLabelW, text);
            text.draw(label, tx, ry + (rh - 30) / 2);
            if (isActive) {
                const int bw = measSm("当前");
                drawSm("当前", width - padX - 16 - bw, ry + (rh - 22) / 2);
            }
            epd_draw_hline(padX, ry + rh - 1, width - 2 * padX, 0xd8, paper);
        }

        if (fonts.size() <= 1) {
            const int hintY = listTop + rh + 28;
            drawCenteredSmallIn("将 .bin 字体放入 SD 卡 /systems/fonts/ 即可切换",
                                padX, width - 2 * padX, hintY, text);
        }

        const int ft = tocFooterTop(height);
        epd_draw_hline(padX, ft, width - 2 * padX, 0xb0, paper);
        if (curPage > 0) {
            drawDrawerButton(tocPrevRect(height), "上一页", 0xff, text, paper);
        }
        if (curPage + 1 < totalPages) {
            drawDrawerButton(tocNextRect(width, height), "下一页", 0xff, text, paper);
        }
        char pageBuf[32];
        std::snprintf(pageBuf, sizeof(pageBuf), "%u / %u",
                      static_cast<unsigned>(curPage + 1), static_cast<unsigned>(totalPages));
        drawCenteredSmallIn(pageBuf, 0, width, ft + 20, text);
        return;
    }

    const bool readingActive = readingCtx.active;
    const int panelH = controlHeight(height, readingActive, readingCtx.hasToc);
    epd_fill_rect({0, 0, width, panelH}, 0xff, paper);
    epd_fill_rect({0, panelH - 2, width, 2}, 0x20, paper);
    if (panelH < height) epd_draw_hline(0, panelH, width, 0xa0, paper);

    // Always display the status bar at the top of the control panel (including in reading view).
    drawStatusBar(paper, width, snap, text);

    const bool landscape = width > height;
    drawTile(controlTileRect(0, width, height, readingActive), snap.wifiEnabled, landscape,
             "Wi-Fi", 0, snap, rotationLocked, text, paper);
    drawTile(controlTileRect(1, width, height, readingActive), rotationLocked, landscape,
             "旋转锁定", 1, snap, rotationLocked, text, paper);
    drawTile(controlTileRect(2, width, height, readingActive), overlay == Overlay::powerDrawer || overlay == Overlay::debugDrawer, landscape,
             "电源", 2, snap, rotationLocked, text, paper);

    if (readingActive) {
        const int divY = landscape ? (statusBarHeight + 96) : (statusBarHeight + 162);
        epd_draw_hline(padX, divY, width - 2 * padX, 0xc0, paper);

        static constexpr const char *sizeLabels[4] = {"小", "中", "大", "特大"};
        const Rect sz0 = fontSizeRect(0, width, height);
        text.draw("字号", padX, sz0.y + (sz0.h - 30) / 2);
        for (int i = 0; i < 4; ++i) {
            drawSegmentButton(fontSizeRect(i, width, height), sizeLabels[i],
                              readingCtx.style.sizeIndex == i, text, paper);
        }

        static constexpr const char *spacingLabels[3] = {"紧", "适中", "松"};
        const Rect sp0 = spacingRect(0, width, height);
        text.draw("行距", padX, sp0.y + (sp0.h - 30) / 2);
        for (int i = 0; i < 3; ++i) {
            drawSegmentButton(spacingRect(i, width, height), spacingLabels[i],
                              readingCtx.style.spacingIndex == i, text, paper);
        }

        drawSegmentButton(headerToggleRect(width, height),
                          readingCtx.style.showHeader ? "页眉 开" : "页眉 关",
                          readingCtx.style.showHeader, text, paper);

        const Rect fb = fontButtonRect(width, height, readingCtx.hasToc);
        const std::string fontBtnRaw = readingCtx.activeFontLabel.empty()
                                           ? std::string("字体")
                                           : ("字体·" + readingCtx.activeFontLabel);
        const std::string fontBtnLabel = truncateNormal(fontBtnRaw, fb.w - 16, text);
        drawSegmentButton(fb, fontBtnLabel, overlay == Overlay::fontDrawer, text, paper);

        char infoBuf[96];
        const int pct = (std::max(0, std::min(1000, readingCtx.progressPermille)) + 5) / 10;
        std::snprintf(infoBuf, sizeof(infoBuf), "第 %u 页 · %d%%",
                      static_cast<unsigned>(readingCtx.pageNumber), pct);
        if (landscape) {
            if (readingCtx.hasToc) {
                drawSegmentButton(tocButtonRect(width, height), "章节目录",
                                  overlay == Overlay::tocDrawer, text, paper);
                const int infoLeft = padX + 68 + 3 * 116 + 2 * 8 + 16;
                const int infoRight = tocButtonRect(width, height).x - 16;
                if (infoRight > infoLeft + 60) {
                    drawCenteredSmallIn(infoBuf, infoLeft, infoRight - infoLeft,
                                        sp0.y + (sp0.h - 22) / 2, text);
                }
            } else {
                const int infoLeft = padX + 68 + 3 * 116 + 2 * 8 + 24;
                drawCenteredSmallIn(infoBuf, infoLeft, width - padX - infoLeft,
                                    sp0.y + (sp0.h - 22) / 2, text);
            }
        } else if (readingCtx.hasToc) {
            const Rect tb = tocButtonRect(width, height);
            drawSegmentButton(tb, "章节目录", overlay == Overlay::tocDrawer, text, paper);
            const std::string line = readingCtx.bookTitle.empty()
                                         ? std::string(infoBuf)
                                         : (truncateSmall(readingCtx.bookTitle, width - 2 * padX - 150, text) +
                                            "  ·  " + infoBuf);
            drawCenteredSmallIn(line, padX, width - 2 * padX, tb.y + tb.h + 12, text);
        } else {
            const int infoLeft = fb.x + fb.w + 14;
            const int infoW = width - padX - infoLeft;
            const std::string line = readingCtx.bookTitle.empty()
                                         ? std::string(infoBuf)
                                         : (truncateSmall(readingCtx.bookTitle, std::max(40, infoW - 110), text) +
                                            " · " + infoBuf);
            drawCenteredSmallIn(line, infoLeft, infoW, fb.y + (fb.h - 22) / 2, text);
        }
    }

    epd_fill_rect({width / 2 - 28, panelH - 14, 56, 4}, 0x90, paper);

    if (overlay == Overlay::powerDrawer) {
        const int top = powerDrawerTop(width, height);
        drawDrawerFrame(paper, width, height, top, "电源选项", text);
        drawDrawerButton(powerActionRect(0, width, height), "关闭屏幕", 0xff, text, paper);
        drawDrawerButton(powerActionRect(1, width, height), "关机", 0xf0, text, paper);
        drawDrawerButton(powerActionRect(2, width, height), "休眠", 0xff, text, paper);
    } else if (overlay == Overlay::debugDrawer) {
        const int top = debugDrawerTop(height);
        drawDrawerFrame(paper, width, height, top, "Debug 菜单", text);
        drawDrawerButton(debugActionRect(width, height), "快刷测试", 0xf0, text, paper);
    }
}

bool inPowerTile(int x, int y, int width, int height, bool readingActive) {
    return controlTileRect(2, width, height, readingActive).contains(x, y);
}

Hit hitTest(int x, int y, int width, int height, Overlay overlay, bool readingActive, bool hasToc) {
    if (overlay == Overlay::none) return Hit::none;

    if (overlay == Overlay::powerDrawer) {
        if (y < powerDrawerTop(width, height)) return Hit::dismiss;
        if (powerActionRect(0, width, height).contains(x, y)) return Hit::powerScreenOff;
        if (powerActionRect(1, width, height).contains(x, y)) return Hit::powerShutdown;
        if (powerActionRect(2, width, height).contains(x, y)) return Hit::powerSleep;
        return Hit::none;
    }

    if (overlay == Overlay::debugDrawer) {
        if (y < debugDrawerTop(height)) return Hit::dismiss;
        if (debugActionRect(width, height).contains(x, y)) return Hit::debugFastTest;
        return Hit::none;
    }

    if (overlay == Overlay::tocDrawer) {
        if (y < tocDrawerTop(width, height)) return Hit::dismiss;
        if (y >= tocFooterTop(height)) {
            if (tocPrevRect(height).contains(x, y)) return Hit::tocPrevPage;
            if (tocNextRect(width, height).contains(x, y)) return Hit::tocNextPage;
            return Hit::none;
        }
        if (y >= tocListTop(width, height)) return Hit::tocItem;
        return Hit::none;
    }

    if (overlay == Overlay::fontDrawer) {
        if (y < tocDrawerTop(width, height)) return Hit::dismiss;
        if (y >= tocFooterTop(height)) {
            if (tocPrevRect(height).contains(x, y)) return Hit::fontPrevPage;
            if (tocNextRect(width, height).contains(x, y)) return Hit::fontNextPage;
            return Hit::none;
        }
        if (y >= tocListTop(width, height)) return Hit::fontItem;
        return Hit::none;
    }

    if (y >= controlHeight(height, readingActive, hasToc)) return Hit::dismiss;
    if (controlTileRect(0, width, height, readingActive).contains(x, y)) return Hit::toggleWifi;
    if (controlTileRect(1, width, height, readingActive).contains(x, y)) return Hit::toggleRotLock;
    if (controlTileRect(2, width, height, readingActive).contains(x, y)) return Hit::powerButton;

    if (readingActive) {
        if (fontSizeRect(0, width, height).contains(x, y)) return Hit::fontSize0;
        if (fontSizeRect(1, width, height).contains(x, y)) return Hit::fontSize1;
        if (fontSizeRect(2, width, height).contains(x, y)) return Hit::fontSize2;
        if (fontSizeRect(3, width, height).contains(x, y)) return Hit::fontSize3;
        if (spacingRect(0, width, height).contains(x, y)) return Hit::spacing0;
        if (spacingRect(1, width, height).contains(x, y)) return Hit::spacing1;
        if (spacingRect(2, width, height).contains(x, y)) return Hit::spacing2;
        if (headerToggleRect(width, height).contains(x, y)) return Hit::toggleHeader;
        if (fontButtonRect(width, height, hasToc).contains(x, y)) return Hit::openFont;
        if (hasToc && tocButtonRect(width, height).contains(x, y)) return Hit::openToc;
    }
    return Hit::none;
}
} // namespace panel
