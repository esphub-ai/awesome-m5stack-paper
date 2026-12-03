#pragma once

#include <cstdint>
#include <string>
#include "epdiy.h"
#include "status.h"

namespace panel {
constexpr int statusBarHeight = 46;

enum class Overlay { none, control, powerDrawer, debugDrawer };

enum class Hit {
    none,
    dismiss,
    toggleWifi,
    toggleRotLock,
    powerButton,
    powerScreenOff,
    powerShutdown,
    powerSleep,
    debugFastTest,
};

struct TextRenderer {
    void (*draw)(const std::string &text, int x, int y);
    int (*measure)(const std::string &text);
};

// Draw the top status bar (time, Wi-Fi state, battery level/charging).
void drawStatusBar(uint8_t *paper, int width, const status::Snapshot &snap,
                   const TextRenderer &text);

// Draw the pull-down control panel (top 1/3 screen, always including the status bar)
// and any open bottom drawer (Power Action Bar or Debug Menu) over the framebuffer.
void drawOverlay(uint8_t *paper, int width, int height, Overlay overlay,
                 const status::Snapshot &snap, bool rotationLocked,
                 const TextRenderer &text);

// Resolve a tap coordinate while an overlay is open.
Hit hitTest(int x, int y, int width, int height, Overlay overlay);

// Check whether (x, y) is inside the Power tile of the control panel (for long-press).
bool inPowerTile(int x, int y, int width, int height);

// Control panel height (1/3 of the current logical screen height).
int controlHeight(int height);
}
