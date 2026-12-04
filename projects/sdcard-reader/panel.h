#pragma once

#include <cstdint>
#include <string>
#include <vector>
#include "epdiy.h"
#include "epub.h"
#include "status.h"
#include "typeset.h"

namespace panel {
constexpr int statusBarHeight = 46;

enum class Overlay { none, control, powerDrawer, debugDrawer, tocDrawer, fontDrawer };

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
    fontSize0,
    fontSize1,
    fontSize2,
    fontSize3,
    spacing0,
    spacing1,
    spacing2,
    toggleHeader,
    openToc,
    tocPrevPage,
    tocNextPage,
    tocItem,
    openFont,
    fontPrevPage,
    fontNextPage,
    fontItem,
};

struct TextRenderer {
    void (*draw)(const std::string &text, int x, int y);
    int (*measure)(const std::string &text);
    void (*drawSmall)(const std::string &text, int x, int y);
    int (*measureSmall)(const std::string &text);
};

struct ReadingContext {
    bool active = false;
    typeset::ReadingStyle style{};
    std::string bookTitle;
    uint32_t pageNumber = 1;
    int progressPermille = 0; // 0..1000
    bool hasToc = false;
    const std::vector<epub::TocItem> *toc = nullptr;
    uint32_t currentSpine = 0;
    size_t tocPage = 0;
    std::string activeFontLabel;
    const std::vector<std::string> *fontList = nullptr;
    size_t activeFontIndex = 0;
    size_t fontPage = 0;
};

// Draw the top status bar (time, Wi-Fi state, battery level/charging).
void drawStatusBar(uint8_t *paper, int width, const status::Snapshot &snap,
                   const TextRenderer &text);

// Draw the minimal reading header (small time, centered title, progress %, battery)
// and hairline progress bar directly underneath.
void drawReadingHeader(uint8_t *paper, int width, int marginX,
                       const status::Snapshot &snap,
                       const std::string &bookTitle, int progressPermille,
                       const TextRenderer &text);

// Draw the pull-down control panel (always including the status bar; extends with
// typography controls when readingCtx.active is true) and any open bottom drawer.
void drawOverlay(uint8_t *paper, int width, int height, Overlay overlay,
                 const status::Snapshot &snap, bool rotationLocked,
                 const ReadingContext &readingCtx, const TextRenderer &text);

// Resolve a tap coordinate while an overlay is open.
Hit hitTest(int x, int y, int width, int height, Overlay overlay, bool readingActive,
            bool hasToc = false);

// Return how many TOC entries fit on one page of the TOC drawer.
size_t tocPageSize(int width, int height);

// Resolve a tapped TOC item index when hitTest returned Hit::tocItem; returns -1 if out of bounds.
int tocHitIndex(int x, int y, int width, int height, size_t tocPage, size_t totalItems);

// Return how many font entries fit on one page of the font drawer.
size_t fontPageSize(int width, int height);

// Resolve a tapped font item index when hitTest returned Hit::fontItem; returns -1 if out of bounds.
int fontHitIndex(int x, int y, int width, int height, size_t fontPage, size_t totalItems);

// Check whether (x, y) is inside the Power tile of the control panel (for long-press).
bool inPowerTile(int x, int y, int width, int height, bool readingActive);

// Control panel height for the current screen dimensions and mode.
int controlHeight(int height, bool readingActive, bool hasToc = false);
} // namespace panel
