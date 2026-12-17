/* ST7789 240x240 display driver on SPI2 (no CS pin; RES, DC and BLK are GPIOs) */
#ifndef ST7789_H
#define ST7789_H

#include <stdint.h>

#define LCD_WIDTH   240U
#define LCD_HEIGHT  240U

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))
#define COLOR_BLACK   0x0000U
#define COLOR_WHITE   0xFFFFU
#define COLOR_RED     RGB565(255, 60, 60)
#define COLOR_GREEN   RGB565(60, 220, 90)
#define COLOR_CYAN    RGB565(60, 220, 255)
#define COLOR_YELLOW  RGB565(255, 220, 60)
#define COLOR_GREY    RGB565(110, 110, 110)
#define COLOR_PINK    RGB565(255, 105, 180)

void st7789_init(void);
void st7789_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color);
/* Streams raw pixels (RGB565, high byte first) into a window */
void st7789_begin_pixels(uint16_t x, uint16_t y, uint16_t w, uint16_t h);
void st7789_write_pixels(const uint8_t *data, uint16_t len_bytes);
/* 5x7 font, scale 1..3, ASCII only. Returns the x position after the text. */
uint16_t st7789_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale);

#endif
