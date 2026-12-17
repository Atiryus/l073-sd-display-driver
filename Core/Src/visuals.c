#include <math.h>
#include <stdint.h>
#include "st7789.h"
#include "visuals.h"

/* ---- helpers: integer sine, colour wheel, random numbers ---------------- */

static int8_t   sin_table[256];
static uint16_t palette[256];
static uint32_t rng_state = 12345U;

static int isin(int phase)            /* phase 0..255 = one turn, result -127..127 */
{
  return sin_table[phase & 255];
}

static int icos(int phase)
{
  return sin_table[(phase + 64) & 255];
}

static uint32_t rnd(void)
{
  rng_state = rng_state * 1664525U + 1013904223U;
  return rng_state >> 16;
}

/* Colour wheel entry `index`, scaled to level/255 */
static uint16_t shade(uint8_t index, uint8_t level)
{
  uint32_t r = (uint32_t)(128 + isin(index)) * level >> 8;
  uint32_t g = (uint32_t)(128 + isin(index + 85)) * level >> 8;
  uint32_t b = (uint32_t)(128 + isin(index + 170)) * level >> 8;
  return RGB565(r, g, b);
}

void vis_init(void)
{
  for (int i = 0; i < 256; i++) sin_table[i] = (int8_t)lroundf(127.0f * sinf((float)i * 6.2831853f / 256.0f));
  for (int i = 0; i < 256; i++) palette[i] = shade((uint8_t)i, 255);
}

static void clear_screen(void)
{
  st7789_fill_rect(0, 0, LCD_WIDTH, LCD_HEIGHT, COLOR_BLACK);
}

/* ---- plasma: sum of sine waves on a 60x60 grid of 4x4 pixel cells ------- */

void vis_plasma_enter(void)
{
}

__attribute__((optimize("O2")))
void vis_plasma_step(void)
{
  static uint8_t t;
  static uint8_t row[LCD_WIDTH * 2U];

  st7789_begin_pixels(0, 0, LCD_WIDTH, LCD_HEIGHT);
  for (int cy = 0; cy < 60; cy++) {
    for (int cx = 0; cx < 60; cx++) {
      int dx = cx - 30, dy = cy - 30;
      int v = isin(cx * 6 + t) + isin(cy * 5 - t) + isin((cx + cy) * 3 + 2 * t) + isin(((dx * dx + dy * dy) >> 3) + t);
      uint16_t c = palette[((v >> 2) + 128 + t) & 255];
      uint8_t hi = c >> 8, lo = (uint8_t)c;
      uint8_t *out = &row[cx * 8];
      for (int k = 0; k < 4; k++) {
        out[2 * k] = hi;
        out[2 * k + 1] = lo;
      }
    }
    for (int k = 0; k < 4; k++) st7789_write_pixels(row, sizeof row);
  }
  t += 2;
}

/* ---- orbit: dots circling a centre, each with a fading tail ------------- */

#define PLANETS 7U
#define TRAIL   10U

static int16_t  trail_x[PLANETS][TRAIL], trail_y[PLANETS][TRAIL];
static uint16_t orbit_phase[PLANETS];
static uint8_t  trail_head[PLANETS];

static const uint8_t  orbit_radius[PLANETS] = { 18, 32, 46, 60, 74, 88, 102 };
static const int16_t  orbit_speed[PLANETS]  = { 900, -700, 600, -500, 400, -330, 260 };

static void orbit_position(uint8_t p, int16_t *x, int16_t *y)
{
  int phase = orbit_phase[p] >> 8;
  *x = 120 + ((orbit_radius[p] * icos(phase)) >> 7);
  *y = 120 + ((orbit_radius[p] * isin(phase)) >> 7);
}

void vis_orbit_enter(void)
{
  clear_screen();
  for (uint8_t p = 0; p < PLANETS; p++) {
    orbit_phase[p] = (uint16_t)(rnd() & 0xFFFFU);
    trail_head[p] = 0;
    int16_t x, y;
    orbit_position(p, &x, &y);
    for (uint8_t i = 0; i < TRAIL; i++) { trail_x[p][i] = x; trail_y[p][i] = y; }
  }
  st7789_fill_rect(114, 114, 12, 12, COLOR_YELLOW);
}

void vis_orbit_step(void)
{
  for (uint8_t p = 0; p < PLANETS; p++) {          /* erase the oldest point of every tail */
    uint8_t oldest = (trail_head[p] + 1U) % TRAIL;
    st7789_fill_rect(trail_x[p][oldest] - 3, trail_y[p][oldest] - 3, 7, 7, COLOR_BLACK);
  }
  for (uint8_t p = 0; p < PLANETS; p++) {
    uint8_t slot = (trail_head[p] + 1U) % TRAIL;
    orbit_phase[p] += orbit_speed[p];
    orbit_position(p, &trail_x[p][slot], &trail_y[p][slot]);
    trail_head[p] = slot;
  }
  for (uint8_t p = 0; p < PLANETS; p++) {          /* draw tails, oldest first */
    for (uint8_t age = TRAIL; age-- > 0; ) {
      uint8_t slot = (trail_head[p] + TRAIL - age) % TRAIL;
      uint16_t size = (age == 0) ? 7U : (age < 4U ? 5U : 3U);
      uint16_t color = shade((uint8_t)(p * 36U), (uint8_t)(255U - age * 24U));
      st7789_fill_rect(trail_x[p][slot] - size / 2U, trail_y[p][slot] - size / 2U, size, size, color);
    }
  }
}

/* ---- stars: flying through space ---------------------------------------- */

#define STARS 50U

static struct { int16_t x, y, z, sx, sy; uint8_t size; } star[STARS];

static void star_spawn(uint8_t i, int16_t z)
{
  star[i].x = (int16_t)(rnd() % 401U) - 200;
  star[i].y = (int16_t)(rnd() % 401U) - 200;
  star[i].z = z;
  star[i].size = 0;
}

void vis_stars_enter(void)
{
  clear_screen();
  for (uint8_t i = 0; i < STARS; i++) star_spawn(i, 20 + (int16_t)(rnd() % 236U));
}

void vis_stars_step(void)
{
  for (uint8_t i = 0; i < STARS; i++) {
    if (star[i].size) st7789_fill_rect(star[i].sx, star[i].sy, star[i].size, star[i].size, COLOR_BLACK);
    star[i].z -= 5;
    int sx = 120 + star[i].x * 64 / (star[i].z > 0 ? star[i].z : 1);
    int sy = 120 + star[i].y * 64 / (star[i].z > 0 ? star[i].z : 1);
    if (star[i].z < 8 || sx < 0 || sx > 236 || sy < 0 || sy > 236) {
      star_spawn(i, 255);
      continue;
    }
    star[i].sx = sx;
    star[i].sy = sy;
    star[i].size = (star[i].z > 170) ? 1 : (star[i].z > 85 ? 2 : 3);
    uint8_t level = (uint8_t)(255 - star[i].z);
    st7789_fill_rect(sx, sy, star[i].size, star[i].size, RGB565(level, level, 255));
  }
}

/* ---- matrix: falling characters ----------------------------------------- */

#define M_COLS 40U
#define M_ROWS 30U

static char    m_grid[M_COLS][M_ROWS];
static int16_t m_head[M_COLS];
static uint8_t m_len[M_COLS], m_speed[M_COLS], m_count[M_COLS];

static void m_draw(uint8_t col, int row, char ch, uint16_t color)
{
  char text[2] = { ch, 0 };
  if (row >= 0 && row < (int)M_ROWS) st7789_text(col * 6U, row * 8U, text, color, COLOR_BLACK, 1);
}

static void m_restart(uint8_t col)
{
  m_head[col] = -(int16_t)(rnd() % 20U);
  m_len[col] = 6 + rnd() % 14U;
  m_speed[col] = 1 + rnd() % 3U;
}

void vis_matrix_enter(void)
{
  clear_screen();
  for (uint8_t c = 0; c < M_COLS; c++) {
    for (uint8_t r = 0; r < M_ROWS; r++) m_grid[c][r] = ' ';
    m_restart(c);
    m_head[c] -= (int16_t)(rnd() % M_ROWS);
  }
}

void vis_matrix_step(void)
{
  for (uint8_t c = 0; c < M_COLS; c++) {
    if (++m_count[c] < m_speed[c]) continue;
    m_count[c] = 0;
    int head = ++m_head[c];

    if (head >= 0 && head < (int)M_ROWS) {
      m_grid[c][head] = (char)(33 + rnd() % 94U);
      m_draw(c, head, m_grid[c][head], RGB565(210, 255, 210));
    }
    if (head - 1 >= 0 && head - 1 < (int)M_ROWS) m_draw(c, head - 1, m_grid[c][head - 1], RGB565(0, 220, 70));
    int mid = head - m_len[c] / 2;
    if (mid >= 0 && mid < (int)M_ROWS) m_draw(c, mid, m_grid[c][mid], RGB565(0, 120, 35));
    int tail = head - m_len[c];
    if (tail >= 0 && tail < (int)M_ROWS) {
      m_draw(c, tail, ' ', COLOR_BLACK);
      m_grid[c][tail] = ' ';
    }
    if (tail >= (int)M_ROWS) m_restart(c);
  }
}
