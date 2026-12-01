#pragma once

#include "hal/lcd_ll.h"

// Scan the PaperS3's 540 visible rows as a 544-line block with one
// vertical back-porch line. epdiy also calls this HAL helper for DMA batches.
static inline __attribute__((always_inline)) void papers3_set_vertical_timing(
    lcd_cam_dev_t *dev, uint32_t sync, uint32_t back_porch, uint32_t height, uint32_t front_porch) {
    lcd_ll_set_vertical_timing(dev, sync, height == 544 ? 1 : back_porch, height, front_porch);
}

#define lcd_ll_set_vertical_timing papers3_set_vertical_timing
