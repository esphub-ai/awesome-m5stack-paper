#pragma once

#include <cstdint>
#include "epdiy.h"
#include "panel.h"

namespace fast_test {
struct Result {
    bool isVideo;
    int frames;
    int avgMs;
    int minMs;
    int maxMs;
    int fpsTenths; // e.g. 95 -> 9.5 FPS
    bool ready;
};

using TouchChecker = bool (*)();

// Run a fast monochrome (MODE_DU) video playback test.
// Plays /sd/video.epv (or /sd/debug/video.epv) if present and valid (EPV1 1-bit
// packed 540x960 or 960x540 stream); otherwise plays a built-in 60-frame
// procedural animation. Tapping stops playback early.
Result run(uint8_t *paper, EpdRotation rotation, int width, int height,
           bool cardReady, TouchChecker isTouched, const panel::TextRenderer &text);
}
