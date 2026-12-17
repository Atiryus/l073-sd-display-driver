/* ST7789 240x240 display driver on SPI2 */
#include "main.h"
#include "st7789.h"
#include "font5x7.h"

extern SPI_HandleTypeDef hspi2;

#define MAX_SCALE 3U

static void write_cmd(uint8_t cmd)
{
  HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_RESET);
  HAL_SPI_Transmit(&hspi2, &cmd, 1, 100);
}

static void write_data(const uint8_t *data, uint16_t len)
{
  HAL_GPIO_WritePin(LCD_DC_GPIO_Port, LCD_DC_Pin, GPIO_PIN_SET);
  HAL_SPI_Transmit(&hspi2, (uint8_t *)data, len, 100);
}

static void write_cmd_byte(uint8_t cmd, uint8_t value)
{
  write_cmd(cmd);
  write_data(&value, 1);
}

/* Sets the drawing window and starts a pixel write (RAMWR). */
static void set_window(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
  uint16_t x1 = x + w - 1U, y1 = y + h - 1U;
  uint8_t col[4] = { x >> 8, x, x1 >> 8, x1 };
  uint8_t row[4] = { y >> 8, y, y1 >> 8, y1 };

  write_cmd(0x2A);
  write_data(col, 4);
  write_cmd(0x2B);
  write_data(row, 4);
  write_cmd(0x2C);
}

void st7789_init(void)
{
  HAL_GPIO_WritePin(LCD_RES_GPIO_Port, LCD_RES_Pin, GPIO_PIN_RESET);
  HAL_Delay(20);
  HAL_GPIO_WritePin(LCD_RES_GPIO_Port, LCD_RES_Pin, GPIO_PIN_SET);
  HAL_Delay(120);

  write_cmd(0x01);              /* software reset */
  HAL_Delay(150);
  write_cmd(0x11);              /* sleep out */
  HAL_Delay(120);
  write_cmd_byte(0x3A, 0x55);   /* 16 bit colour (RGB565) */
  write_cmd_byte(0x36, 0x00);   /* memory access: normal orientation */
  write_cmd(0x21);              /* inversion on (needed by IPS panels) */
  write_cmd(0x13);              /* normal display mode */
  HAL_Delay(10);
  write_cmd(0x29);              /* display on */
  HAL_Delay(20);

  st7789_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BLACK);
  HAL_GPIO_WritePin(LCD_BLK_GPIO_Port, LCD_BLK_Pin, GPIO_PIN_SET);   /* backlight */
}

void st7789_fill_rect(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color)
{
  static uint8_t row[LCD_WIDTH * 2U];

  if (x >= LCD_WIDTH || y >= LCD_HEIGHT || w == 0 || h == 0) return;
  if (x + w > LCD_WIDTH) w = LCD_WIDTH - x;
  if (y + h > LCD_HEIGHT) h = LCD_HEIGHT - y;

  for (uint16_t i = 0; i < w; i++) {
    row[2U * i] = color >> 8;
    row[2U * i + 1U] = color;
  }
  set_window(x, y, w, h);
  for (uint16_t line = 0; line < h; line++) write_data(row, 2U * w);
}

void st7789_begin_pixels(uint16_t x, uint16_t y, uint16_t w, uint16_t h)
{
  set_window(x, y, w, h);
}

void st7789_write_pixels(const uint8_t *data, uint16_t len_bytes)
{
  write_data(data, len_bytes);
}

static void draw_char(uint16_t x, uint16_t y, char c, uint16_t fg, uint16_t bg, uint8_t scale)
{
  static uint8_t cell[(6U * MAX_SCALE) * (8U * MAX_SCALE) * 2U];
  const uint16_t w = 6U * scale, h = 8U * scale;
  const uint8_t *glyph;

  if (c < FONT_FIRST || c > FONT_LAST) c = '?';
  glyph = font5x7[c - FONT_FIRST];

  for (uint16_t py = 0; py < h; py++) {
    for (uint16_t px = 0; px < w; px++) {
      uint16_t col = px / scale, row = py / scale;
      /* column 5 is spacing, row 7 is spacing */
      uint16_t color = (col < 5U && row < 7U && (glyph[col] >> row & 1U)) ? fg : bg;
      uint16_t i = 2U * (py * w + px);
      cell[i] = color >> 8;
      cell[i + 1U] = color;
    }
  }
  set_window(x, y, w, h);
  write_data(cell, 2U * w * h);
}

uint16_t st7789_text(uint16_t x, uint16_t y, const char *text, uint16_t fg, uint16_t bg, uint8_t scale)
{
  if (scale < 1U) scale = 1U;
  if (scale > MAX_SCALE) scale = MAX_SCALE;
  for (; *text; text++) {
    if (x + 6U * scale > LCD_WIDTH || y + 8U * scale > LCD_HEIGHT) break;
    draw_char(x, y, *text, fg, bg, scale);
    x += 6U * scale;
  }
  return x;
}
