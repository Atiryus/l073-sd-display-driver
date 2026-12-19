#ifndef LCD_APP_H
#define LCD_APP_H

#include <stdint.h>

typedef enum {
  LCD_EV_PRESS,     /* B1 went down (the game jumps) */
  LCD_EV_NEXT,      /* next page: single click or serial 'n' */
  LCD_EV_PREV,      /* previous page: double click */
  LCD_EV_GAME,      /* long press: game on / off */
} lcd_event_t;

/* Boot screen: call first, before the slow SD start-up */
void lcd_splash(void);

/* Waits out the minimum splash time, then shows page 1 */
void lcd_start(void);

/* Display task: handles one event. */
void lcd_event(lcd_event_t event);

/* Display task: advances the animation or the game when it is due.
 * Returns how many milliseconds to wait for an event before calling it again. */
uint32_t lcd_step(void);

/* Animation steps drawn since boot: how much CPU time the display got (printed by the 's' command) */
extern volatile uint32_t lcd_steps;

/* Game frame statistics since the game started: average fps, fps of the slowest 1 % of the frames,
 * longest frame interval, average and longest time one frame took to draw */
void lcd_perf(uint32_t *fps, uint32_t *low1, uint32_t *worst_ms, uint32_t *work_avg_ms, uint32_t *work_max_ms);
uint32_t lcd_perf_overlay_ms(void);   /* time the on-screen fps text takes to draw */

/* 1 while the game is running (read by the input task) */
uint8_t lcd_in_game(void);

#endif
