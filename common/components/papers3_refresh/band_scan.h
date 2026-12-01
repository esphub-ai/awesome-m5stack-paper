#pragma once

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    PAPERS3_BAND_NONE = -1,
    PAPERS3_BAND_ORIENTATION_0 = 0,
    PAPERS3_BAND_ORIENTATION_4 = 4,
} papers3_band_direction_t;

// Set on the rendering task before the synchronous epdiy screen update.
void papers3_set_band_direction(papers3_band_direction_t direction);

#ifdef __cplusplus
}
#endif
