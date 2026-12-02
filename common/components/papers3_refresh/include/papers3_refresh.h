#pragma once

#include <stdint.h>

namespace papers3 {
// Banded modes sweep in increasing or decreasing native panel row order.
enum class Update { normal, bandsAscending, bandsDescending, clean };
// The LilyGO GL16 reference always selects the 27–30 °C table.
enum class Waveform { balanced, lilygoGl16, balancedWithoutExtraWhite };
enum class BandTiming { staggered, paired };

// Initialize once. Draw into the returned epdiy packed 4-bit grayscale framebuffer.
uint8_t *initDisplay();
// Call synchronously on the same task after drawing a complete target frame.
// A failed transfer schedules recovery for the next call.
bool refresh(Update update = Update::normal);
bool refresh(Update update, Waveform waveform, BandTiming timing = BandTiming::staggered);
// Release the display rails while idle. refresh() powers them up on demand.
void releasePower();
}
