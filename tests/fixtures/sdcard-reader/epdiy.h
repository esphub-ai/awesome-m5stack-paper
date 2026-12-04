#pragma once

#include <cstdint>

typedef enum {
    EPD_ROT_LANDSCAPE = 0,
    EPD_ROT_PORTRAIT = 1,
    EPD_ROT_INVERTED_LANDSCAPE = 2,
    EPD_ROT_INVERTED_PORTRAIT = 3,
} EpdRotation;

typedef struct {
    int x;
    int y;
    int width;
    int height;
} EpdRect;

void epd_draw_pixel(int x, int y, uint8_t color, uint8_t *fb);
void epd_draw_hline(int x, int y, int length, uint8_t color, uint8_t *fb);
void epd_draw_vline(int x, int y, int length, uint8_t color, uint8_t *fb);
void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color, uint8_t *fb);
void epd_draw_rect(EpdRect rect, uint8_t color, uint8_t *fb);
void epd_fill_rect(EpdRect rect, uint8_t color, uint8_t *fb);
void epd_draw_circle(int x, int y, int r, uint8_t color, uint8_t *fb);
void epd_fill_circle(int x, int y, int r, uint8_t color, uint8_t *fb);
