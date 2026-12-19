#include <stdio.h>
#include <string.h>
#include "main.h"
#include "st7789.h"
#include "sd_app.h"
#include "media_app.h"
#include "visuals.h"
#include "game.h"
#include "lcd_app.h"
#include "rtos_app.h"

#define SPLASH_MS    1800U

volatile uint32_t lcd_steps;       /* animation steps drawn since boot */

static uint32_t splash_start;
static volatile uint8_t in_game;   /* also read by the input task */
static uint8_t  jump;              /* B1 went down since the last game frame */
static uint32_t frame_ms;          /* when the last game frame was drawn */
static uint8_t  page;
static uint32_t page_tick;     /* when the current page last changed */
static uint8_t  beat;
static uint16_t note_index;
static uint8_t  photo_index;
static uint8_t  photo_count;

static void clear(void)
{
  st7789_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BLACK);
}

/* ---- heart -------------------------------------------------------------- */

static const uint16_t heart_rows[] = {   /* 13 columns, MSB = left */
  0x071C, 0x0FBE, 0x1FFF, 0x1FFF, 0x1FFF, 0x0FFE, 0x07FC, 0x03F8, 0x01F0, 0x00E0, 0x0040,
};

static void draw_heart(void)
{
  const uint16_t s = beat ? 12U : 10U;
  const uint16_t x0 = (LCD_WIDTH - 13U * s) / 2U, y0 = (LCD_HEIGHT - 11U * s) / 2U;

  clear();
  for (uint8_t row = 0; row < sizeof heart_rows / sizeof heart_rows[0]; row++) {
    for (int8_t col = 0; col < 13; ) {
      uint8_t run = 0;
      while (col + run < 13 && (heart_rows[row] >> (12 - col - run) & 1U)) run++;
      if (run) {
        st7789_fill_rect(x0 + col * s, y0 + row * s, run * s, s, COLOR_RED);
        col += run;
      } else {
        col++;
      }
    }
  }
}

static void heart_enter(void)
{
  beat = 0;
  draw_heart();
}

static void heart_step(void)
{
  beat ^= 1U;
  draw_heart();
}

/* ---- notes -------------------------------------------------------------- */

/* The font is ASCII only: turn Turkish letters into their plain versions. */
static void fold_turkish(char *text)
{
  static const struct { uint8_t a, b; char plain; } map[] = {
    {0xC3,0xA7,'c'}, {0xC3,0x87,'C'}, {0xC3,0xB6,'o'}, {0xC3,0x96,'O'}, {0xC3,0xBC,'u'}, {0xC3,0x9C,'U'},
    {0xC4,0x9F,'g'}, {0xC4,0x9E,'G'}, {0xC4,0xB1,'i'}, {0xC4,0xB0,'I'}, {0xC5,0x9F,'s'}, {0xC5,0x9E,'S'},
  };
  char *out = text;

  while (*text) {
    uint8_t c = (uint8_t)*text;
    if (c < 0x80U) { *out++ = *text++; continue; }
    char plain = '?';
    for (uint8_t i = 0; i < sizeof map / sizeof map[0]; i++) {
      if (c == map[i].a && (uint8_t)text[1] == map[i].b) plain = map[i].plain;
    }
    *out++ = plain;
    text += (c >= 0xC0U && text[1]) ? 2 : 1;
  }
  *out = 0;
}

static void notes_enter(void)
{
  char note[120], row[24];
  uint16_t y = 50;
  const char *p = note;
  uint16_t count;

  rtos_sd_lock();
  count = media_read_note(note_index, note, sizeof note);
  rtos_sd_unlock();

  clear();
  st7789_text(8, 10, "NOTLAR", COLOR_PINK, COLOR_BLACK, 2);
  st7789_fill_rect(8, 32, 224, 2, COLOR_GREY);
  if (count == 0) {
    st7789_text(8, 50, sd_info.fs_type ? "NOT YOK" : "KART YOK", COLOR_YELLOW, COLOR_BLACK, 2);
    return;
  }
  fold_turkish(note);
  while (*p && y < 200U) {            /* word wrap, 20 characters per line */
    size_t len = strlen(p), cut = len > 20U ? 20U : len;
    if (len > 20U) {
      while (cut > 0 && p[cut] != ' ') cut--;
      if (cut == 0) cut = 20U;
    }
    memcpy(row, p, cut);
    row[cut] = 0;
    st7789_text(8, y, row, COLOR_WHITE, COLOR_BLACK, 2);
    p += cut;
    while (*p == ' ') p++;
    y += 24U;
  }
  snprintf(row, sizeof row, "%u/%u", (note_index % count) + 1U, count);
  st7789_text(8, 224, row, COLOR_GREY, COLOR_BLACK, 1);
}

static void notes_step(void)
{
  note_index++;
  notes_enter();
}

/* ---- photos ------------------------------------------------------------- */

static void photo_enter(void)
{
  char text[16];
  int result;

  rtos_sd_lock();
  result = media_show_bmp(photo_index, &photo_count);
  rtos_sd_unlock();

  if (result == 0) return;                  /* the picture covers the whole screen */
  clear();
  st7789_text(8, 10, "FOTO", COLOR_PINK, COLOR_BLACK, 2);
  if (result == 1) {
    st7789_text(8, 50, "KARTA .BMP EKLE", COLOR_YELLOW, COLOR_BLACK, 2);
    st7789_text(8, 80, "240x240, 24 bit", COLOR_GREY, COLOR_BLACK, 2);
  } else {
    snprintf(text, sizeof text, "BMP HATA %d", result);
    st7789_text(8, 50, text, COLOR_RED, COLOR_BLACK, 2);
  }
}

static void photo_step(void)
{
  if (photo_count > 1U) {
    photo_index++;
    photo_enter();
  }
}

/* ---- page table --------------------------------------------------------- */

static const struct {
  void (*enter)(void);
  void (*step)(void);
  uint16_t period_ms;     /* time between steps */
} pages[] = {
  { vis_plasma_enter, vis_plasma_step, 0 },
  { vis_orbit_enter,  vis_orbit_step,  35 },
  { vis_stars_enter,  vis_stars_step,  35 },
  { vis_matrix_enter, vis_matrix_step, 60 },
  { heart_enter,      heart_step,      450 },
  { notes_enter,      notes_step,      6000 },
  { photo_enter,      photo_step,      5000 },
};
#define PAGE_COUNT (sizeof pages / sizeof pages[0])

static void show_page(uint8_t number)
{
  page = number % PAGE_COUNT;
  pages[page].enter();
  page_tick = HAL_GetTick();
}

/* ---- public ------------------------------------------------------------- */

void lcd_splash(void)
{
  st7789_init();
  vis_init();
  splash_start = HAL_GetTick();
  st7789_text(24, 30, "STM32L073", COLOR_CYAN, COLOR_BLACK, 3);
  st7789_text(24, 62, "SD-DISPLAY", COLOR_WHITE, COLOR_BLACK, 3);
  st7789_text(24, 110, "DRIVER ST7789", COLOR_GREY, COLOR_BLACK, 2);
  st7789_text(24, 140, "HAZIRLANIYOR", COLOR_YELLOW, COLOR_BLACK, 2);
  st7789_fill_rect(8, 196, 224, 2, COLOR_GREY);
}

void lcd_start(void)
{
  uint32_t elapsed;

  st7789_fill_rect(24, 140, 216, 16, COLOR_BLACK);
  st7789_text(24, 140, "HAZIR", COLOR_GREEN, COLOR_BLACK, 2);
  while ((elapsed = HAL_GetTick() - splash_start) < SPLASH_MS) {   /* progress bar */
    st7789_fill_rect(8, 192, (uint16_t)(224U * elapsed / SPLASH_MS), 10, COLOR_CYAN);
    HAL_Delay(40);
  }
  show_page(0);
}

uint8_t lcd_in_game(void)
{
  return in_game;
}

void lcd_event(lcd_event_t event)
{
  switch (event) {
  case LCD_EV_PRESS:
    jump = 1;
    break;
  case LCD_EV_NEXT:
    if (!in_game) show_page(page + 1U);
    break;
  case LCD_EV_PREV:
    if (!in_game) show_page(page + PAGE_COUNT - 1U);
    break;
  case LCD_EV_GAME:                       /* long press: game on / off */
    in_game = !in_game;
    jump = 0;
    if (in_game) { game_start(); frame_ms = HAL_GetTick(); } else show_page(page);
    break;
  }
}

/* Milliseconds until `period` has passed since `since`, at least 1 so other tasks get to run. */
static uint32_t remaining(uint32_t since, uint32_t period)
{
  uint32_t elapsed = HAL_GetTick() - since;
  return elapsed >= period ? 1U : period - elapsed;
}

uint32_t lcd_step(void)
{
  if (in_game) {
    if (HAL_GetTick() - frame_ms >= GAME_FRAME_MS) {
      frame_ms = HAL_GetTick();
      game_frame(jump);
      jump = 0;
    }
    return remaining(frame_ms, GAME_FRAME_MS);
  }
  if (HAL_GetTick() - page_tick >= pages[page].period_ms) {
    pages[page].step();
    page_tick = HAL_GetTick();
    lcd_steps++;
  }
  return remaining(page_tick, pages[page].period_ms);
}