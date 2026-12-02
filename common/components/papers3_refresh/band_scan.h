#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAPERS3_BAND_NONE = -1,
    PAPERS3_BAND_ORIENTATION_0 = 0,
    PAPERS3_BAND_ORIENTATION_4 = 4,
} papers3_band_direction_t;

// Set on the rendering task before the synchronous epdiy screen update.
// Paired scans start adjacent bands together.
void papers3_set_band_scan(papers3_band_direction_t direction, bool paired);

#ifdef __cplusplus
}
#endif
