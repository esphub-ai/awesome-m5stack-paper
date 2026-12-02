#pragma once

#include <stdint.h>

namespace papers3 {
// Banded modes sweep in increasing or decreasing native panel row order.
enum class Update { normal, bandsAscending, bandsDescending, clean };
// Staggered starts the 12 bands one scan apart (49 scans). Paired starts
// adjacent bands together (43 scans) with the same per-pixel waveform.
enum class BandTiming { staggered, paired };

// Initialize once. Draw into the returned epdiy packed 4-bit grayscale framebuffer.
uint8_t *initDisplay();
// Call synchronously on the same task after drawing a complete target frame.
// A failed transfer schedules recovery for the next call.
bool refresh(Update update = Update::normal, BandTiming timing = BandTiming::staggered);
// Release the display rails while idle. refresh() powers them up on demand.
void releasePower();
}
