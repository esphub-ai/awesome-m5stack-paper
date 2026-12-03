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
    const int dotR = std::max(2, scale / 9);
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
    // Small arrowhead at top-right of the arc.
    const int ax = cx + static_cast<int>(r * 0.72f);
    const int ay = cy - static_cast<int>(r * 0.68f);
    epd_draw_line(ax, ay, ax - 7, ay - 2, color, paper);
    epd_draw_line(ax, ay, ax - 1, ay - 7, color, paper);
    // Small padlock inside when locked, subtle dot when auto-rotate.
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

// Vector battery icon (34x18 body + 3px nub) at (x, y).
void drawBatteryIcon(int x, int y, int pct, bool charging, uint8_t *paper) {
    epd_draw_rect({x, y, 34, 18}, 0x20, paper);
    epd_fill_rect({x + 34, y + 5, 3, 8}, 0x20, paper);
    if (pct >= 0) {
        const int clamped = std::max(0, std::min(100, pct));
        const int fillW = (clamped * 28 + 50) / 100;
        if (fillW > 0) {
            const uint8_t fill = clamped <= 15 ? 0x70 : 0x20;
            epd_fill_rect({x + 3, y + 3, fillW, 12}, fill, paper);
        }
    }
    if (charging) {
        // Tiny crisp "+" badge to the left of the battery body or inside empty area.
        const int cx = x - 8, cy = y + 9;
        epd_draw_hline(cx - 4, cy, 9, 0x10, paper);
        epd_draw_vline(cx, cy - 4, 9, 0x10, paper);
    }
}

Rect controlTileRect(int index, int width, int height) {
    const int panelH = controlHeight(height);
    const int bodyTop = statusBarHeight;
    const int bodyH = panelH - bodyTop;
    const int tileW = (width - 2 * padX - 2 * tileGap) / 3;
    const bool landscape = width > height;
    const int tileH = landscape ? std::min(96, bodyH - 36) : std::min(188, bodyH - 80);
    const int tileY = bodyTop + (bodyH - tileH) / 2 - (landscape ? 6 : 8);
    return {padX + index * (tileW + tileGap), tileY, tileW, tileH};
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
              const std::string &subtitle, int iconKind,
              const status::Snapshot &snap, bool rotLocked,
              const TextRenderer &text, uint8_t *paper) {
    epd_fill_rect({r.x, r.y, r.w, r.h}, active ? 0xe0 : 0xff, paper);
    drawThickRect(r, active ? 2 : 1, active ? 0x20 : 0x70, paper);

    if (landscape) {
        const int icx = r.x + 46;
        const int icy = r.y + r.h / 2;
        if (iconKind == 0) drawWifiIcon(icx, icy + 10, 20, snap.wifiEnabled, snap.wifiConnected, paper);
        else if (iconKind == 1) drawRotationIcon(icx, icy, 17, rotLocked, paper);
        else drawPowerIcon(icx, icy, 17, paper);
        text.draw(title, r.x + 84, r.y + 16);
        text.draw(subtitle, r.x + 84, r.y + 52);
    } else {
        const int icx = r.x + r.w / 2;
        const int icy = r.y + 48;
        if (iconKind == 0) drawWifiIcon(icx, icy + 12, 24, snap.wifiEnabled, snap.wifiConnected, paper);
        else if (iconKind == 1) drawRotationIcon(icx, icy, 20, rotLocked, paper);
        else drawPowerIcon(icx, icy, 20, paper);
        drawCenteredIn(title, r.x, r.w, r.y + 98, text);
        drawCenteredIn(subtitle, r.x, r.w, r.y + 138, text);
    }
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
}

int controlHeight(int height) {
    return height / 3;
}

void drawStatusBar(uint8_t *paper, int width, const status::Snapshot &snap,
                   const TextRenderer &text) {
    epd_fill_rect({0, 0, width, statusBarHeight}, 0xff, paper);
    epd_draw_hline(0, statusBarHeight - 1, width, 0xb0, paper);

    // Left: wall-clock time.
    text.draw(snap.timeText, padX, 8);

    // Right: battery icon + percentage.
    const int batX = width - padX - 37;
    drawBatteryIcon(batX, 14, snap.batteryPct, snap.charging, paper);
    char batBuf[12];
    if (snap.batteryPct >= 0) std::snprintf(batBuf, sizeof(batBuf), "%d%%", snap.batteryPct);
    else std::snprintf(batBuf, sizeof(batBuf), "--%%");
    const std::string batStr(batBuf);
    const int batTextX = batX - (snap.charging ? 20 : 10) - text.measure(batStr);
    text.draw(batStr, batTextX, 8);

    // Wi-Fi status left of battery readout.
    const std::string wifiStr = !snap.wifiEnabled ? "Wi-Fi 关" :
                                snap.wifiConnected ? "Wi-Fi" : "连接中";
    const int wifiTextX = batTextX - 24 - text.measure(wifiStr);
    text.draw(wifiStr, wifiTextX, 8);
    drawWifiIcon(wifiTextX - 18, 31, 15, snap.wifiEnabled, snap.wifiConnected, paper);
}

void drawOverlay(uint8_t *paper, int width, int height, Overlay overlay,
                 const status::Snapshot &snap, bool rotationLocked,
                 const TextRenderer &text) {
    if (overlay == Overlay::none) return;

    const int panelH = controlHeight(height);
    epd_fill_rect({0, 0, width, panelH}, 0xff, paper);
    epd_fill_rect({0, panelH - 2, width, 2}, 0x20, paper);
    if (panelH < height) epd_draw_hline(0, panelH, width, 0xa0, paper);

    // Always display the status bar at the top of the control panel (including in reading view).
    drawStatusBar(paper, width, snap, text);

    const bool landscape = width > height;
    const std::string wifiSub = !snap.wifiEnabled ? "已关闭" :
                                snap.wifiConnected ? "已连接" : "连接中";
    const std::string rotSub = rotationLocked ? "已锁定" : "自动旋转";

    drawTile(controlTileRect(0, width, height), snap.wifiEnabled, landscape,
             "Wi-Fi", wifiSub, 0, snap, rotationLocked, text, paper);
    drawTile(controlTileRect(1, width, height), rotationLocked, landscape,
             "旋转锁定", rotSub, 1, snap, rotationLocked, text, paper);
    drawTile(controlTileRect(2, width, height), overlay != Overlay::control, landscape,
             "电源", "长按调试", 2, snap, rotationLocked, text, paper);

    // Subtle handle pill at the bottom of the control panel.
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

bool inPowerTile(int x, int y, int width, int height) {
    return controlTileRect(2, width, height).contains(x, y);
}

Hit hitTest(int x, int y, int width, int height, Overlay overlay) {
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

    // Overlay::control
    if (y >= controlHeight(height)) return Hit::dismiss;
    if (controlTileRect(0, width, height).contains(x, y)) return Hit::toggleWifi;
    if (controlTileRect(1, width, height).contains(x, y)) return Hit::toggleRotLock;
    if (controlTileRect(2, width, height).contains(x, y)) return Hit::powerButton;
    return Hit::none;
}
}
