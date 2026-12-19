#include <stdio.h>
#include "main.h"
#include "st7789.h"
#include "game.h"

#define GROUND_Y    200
#define PLAYER_X    30
#define PLAYER_S    20
#define OBSTACLES   2
#define RESTART_MS  700U        /* ignore the button this long after a crash */

typedef struct { int16_t x; int16_t w, h, b; } obstacle_t;   /* b: height of the bottom edge above the ground */

static obstacle_t obs[OBSTACLES];
static int16_t py, vy;          /* height above the ground, speed in pixels per frame */
static int16_t speed;
static uint16_t score, best;
static uint8_t over, hint;
static uint32_t crash_ms, seed;
static uint16_t runs;           /* how often game_start() cleared the screen */

static uint16_t random16(void)
{
  seed = seed * 1103515245UL + 12345UL;
  return (uint16_t)(seed >> 16);
}

/* Fills a rectangle after cutting it to the screen. */
static void box(int16_t x, int16_t y, int16_t w, int16_t h, uint16_t color)
{
  if (x < 0) { w += x; x = 0; }
  if (x + w > (int16_t)LCD_WIDTH) w = (int16_t)LCD_WIDTH - x;
  if (w <= 0 || h <= 0) return;
  st7789_fill_rect((uint16_t)x, (uint16_t)y, (uint16_t)w, (uint16_t)h, color);
}

static void draw_score(void)
{
  char text[24];
  snprintf(text, sizeof text, "%u  REKOR %u   ", score, best);
  st7789_text(8, 8, text, COLOR_WHITE, COLOR_BLACK, 2);
}

static void place(obstacle_t *o, int16_t after_x)
{
  o->w = 14 + (int16_t)(random16() % 3U) * 4;
  if (score >= 3U && random16() % 3U == 0U) {          /* flying block: stay on the ground, do not jump */
    o->h = 14;
    o->b = 28;
  } else {
    o->h = 20 + (int16_t)(random16() % 3U) * 8;
    o->b = 0;
  }
  o->x = after_x + speed * 28 + (int16_t)(random16() % 90U);   /* always enough room to land */
}

uint16_t game_runs(void)
{
  return runs;
}

void game_start(void)
{
  runs++;
  seed += HAL_GetTick();
  py = vy = 0;
  speed = 4;
  score = 0;
  over = 0;
  hint = 1;
  st7789_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BLACK);
  st7789_fill_rect(0, GROUND_Y, LCD_WIDTH, 2, COLOR_GREY);
  place(&obs[0], 200);
  for (uint8_t i = 1; i < OBSTACLES; i++) place(&obs[i], obs[i - 1].x);
  st7789_text(20, 100, "BAS: ZIPLA", COLOR_YELLOW, COLOR_BLACK, 2);
  st7789_text(20, 130, "UZUN BAS: CIK", COLOR_GREY, COLOR_BLACK, 2);
  draw_score();
}

static uint8_t hit(void)
{
  for (uint8_t i = 0; i < OBSTACLES; i++) {
    if (PLAYER_X + PLAYER_S - 3 > obs[i].x && PLAYER_X + 3 < obs[i].x + obs[i].w && py < obs[i].b + obs[i].h - 3 && py + PLAYER_S > obs[i].b + 3) return 1;
  }
  return 0;
}

void game_frame(uint8_t jump)
{
  int16_t old_py = py;

  if (over) {
    if (jump && HAL_GetTick() - crash_ms >= RESTART_MS) game_start();
    return;
  }
  if (jump && py == 0) {
    vy = 13;
    if (hint) { box(0, 90, LCD_WIDTH, 60, COLOR_BLACK); hint = 0; }
  }

  /* player */
  py += vy;
  if (py > 0) vy--; else { py = 0; vy = 0; }
  if (py != old_py) {
    box(PLAYER_X, GROUND_Y - old_py - PLAYER_S, PLAYER_S, PLAYER_S, COLOR_BLACK);
  }
  box(PLAYER_X, GROUND_Y - py - PLAYER_S, PLAYER_S, PLAYER_S, COLOR_CYAN);

  /* obstacles */
  for (uint8_t i = 0; i < OBSTACLES; i++) {
    box(obs[i].x + obs[i].w - speed, GROUND_Y - obs[i].b - obs[i].h, speed, obs[i].h, COLOR_BLACK);   /* trailing edge */
    obs[i].x -= speed;
    if (obs[i].x + obs[i].w <= 0) {
      int16_t far_x = obs[0].x;
      for (uint8_t k = 1; k < OBSTACLES; k++) if (obs[k].x > far_x) far_x = obs[k].x;
      place(&obs[i], far_x);
      score++;
      speed = 4 + score / 6;
      if (speed > 8) speed = 8;
      draw_score();
    }
    box(obs[i].x, GROUND_Y - obs[i].b - obs[i].h, obs[i].w, obs[i].h, obs[i].b ? COLOR_YELLOW : ((i & 1U) ? COLOR_PINK : COLOR_GREEN));
  }

  if (hit()) {
    over = 1;
    crash_ms = HAL_GetTick();
    if (score > best) best = score;
    draw_score();
    st7789_text(20, 90, "OYUN BITTI", COLOR_RED, COLOR_BLACK, 3);
    st7789_text(20, 130, "BAS: TEKRAR", COLOR_YELLOW, COLOR_BLACK, 2);
    st7789_text(20, 160, "UZUN BAS: CIK", COLOR_GREY, COLOR_BLACK, 2);
  }
}
