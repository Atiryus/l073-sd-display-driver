#include <stdio.h>
#include <string.h>
#include "main.h"
#include "st7789.h"
#include "sd_app.h"
#include "media_app.h"
#include "visuals.h"
#include "game.h"
#include "lcd_app.h"

extern UART_HandleTypeDef huart2;

#define SPLASH_MS    1800U
#define DEBOUNCE_MS  40U
#define LONG_MS      800U       /* hold B1 this long: game on / off */
#define DOUBLE_MS    300U       /* two clicks within this time: previous page */

static uint32_t splash_start;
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
  uint16_t count = media_read_note(note_index, note, sizeof note);
  uint16_t y = 50;
  const char *p = note;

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
  int result = media_show_bmp(photo_index, &photo_count);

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

void lcd_poll(void)
{
  static uint8_t was_pressed, consumed, click_pending, in_game, jump;
  static uint32_t changed_ms, press_ms, click_ms, frame_ms;
  uint32_t now = HAL_GetTick();
  uint8_t pressed = (HAL_GPIO_ReadPin(B1_GPIO_Port, B1_Pin) == GPIO_PIN_RESET);
  uint8_t key = 0;

  if (pressed != was_pressed && now - changed_ms >= DEBOUNCE_MS) {
    was_pressed = pressed;
    changed_ms = now;
    if (pressed) {
      press_ms = now;
      consumed = 0;
      jump = 1;
      if (!in_game && click_pending) {               /* double click: previous page */
        click_pending = 0;
        consumed = 1;
        show_page(page + PAGE_COUNT - 1U);
        return;
      }
    } else if (!consumed && !in_game) {
      click_pending = 1;                             /* wait: it may become a double click */
      click_ms = now;
    }
  }
  if (pressed && !consumed && now - press_ms >= LONG_MS) {   /* long press: game on / off */
    consumed = 1;
    click_pending = 0;
    in_game = !in_game;
    jump = 0;
    if (in_game) { game_start(); frame_ms = now; } else show_page(page);
    return;
  }
  if (click_pending && now - click_ms >= DOUBLE_MS) {
    click_pending = 0;
    show_page(page + 1U);
    return;
  }
  if (in_game) {
    if (now - frame_ms >= GAME_FRAME_MS) {
      frame_ms = now;
      game_frame(jump);
      jump = 0;
    }
    return;
  }
  if (HAL_UART_Receive(&huart2, &key, 1, 0) == HAL_OK) {
    if (key == 'n') { show_page(page + 1U); return; }
    if (key == 'b') { sd_bench_t r; sd_app_benchmark(&r); }       /* result goes to the serial port */
    if (key == 'd') media_make_demo_bmp();
    if (key == 'l') sd_app_print_files();
  }
  if (HAL_GetTick() - page_tick >= pages[page].period_ms) {
    pages[page].step();
    page_tick = HAL_GetTick();
  }
}
