#pragma once

#include "epdiy.h"

namespace orientation {
// Start the BMI270 on the internal I2C bus already used by the touch panel.
bool begin();
// Read the screen pose. Returns false while the page lies flat or between poses.
bool read(EpdRotation &pose);
// Poll about every 100 ms. Returns true once a different pose has held for 0.5 s.
bool changed(EpdRotation current, EpdRotation &next);
}
