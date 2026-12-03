#pragma once

#include <cstdint>
#include <string>
#include "epdiy.h"

namespace screensaver {
using CenteredText = void (*)(const std::string &text, int y);

// Render a random valid image from /sd/systems/screensavers (falling back to
// legacy /sd/screensavers) — PNG, baseline JPG/JPEG, or BMP with dimensions
// 540x960 or 960x540 — into the epdiy framebuffer.
// Falls back to a built-in minimalist vector screensaver when the SD card,
// directory, or any valid image is unavailable.
// Returns true when an SD card image was rendered, false when the default was used.
bool render(uint8_t *paper, EpdRotation rotation, int width, int height,
            bool cardReady, CenteredText drawCentered);
}
