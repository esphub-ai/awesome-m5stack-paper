# PaperS3 refresh

Use this ESP-IDF component for a PaperS3 app that draws into a 4-bit grayscale framebuffer. Add a local dependency on `common/components/papers3_refresh` (see the sdcard-reader component manifest). The component includes the pinned epdiy driver, panel timing and waveform tables. The tested hardware configuration uses 240 MHz CPU, 80 MHz octal PSRAM, 64 KiB data cache and 64-byte cache lines.

```cpp
#include "papers3_refresh.h"
#include "epdiy.h"

void drawBorder() {
    // Initialize once on the rendering task; retain this buffer for subsequent drawing.
    static uint8_t *pixels = papers3::initDisplay();
    epd_fill_rect({0, 0, 540, 960}, 0xff, pixels);
    epd_draw_rect({20, 20, 500, 920}, 0, pixels);
    papers3::refresh();
}
```

After drawing into the same buffer, call `refresh()` for an ordinary update. Use `Update::bandsAscending` to stagger the drive phases from the lowest to highest native row index, or `Update::bandsDescending` for the opposite order. Call `refresh(Update::clean)` when the application wants to clear ghosting. A failed refresh returns false and the next call recovers using its current target frame. Call `releasePower()` when idle. This component owns the display hardware and expects serial calls from one task.
