#ifndef GAME_H
#define GAME_H

#include <stdint.h>

#define GAME_FRAME_MS 30U

/* One-button runner: jump over the blocks. */
void game_start(void);

/* Call every GAME_FRAME_MS. `jump` is 1 if the button went down since the last frame. */
void game_frame(uint8_t jump);

/* Counts the game_start() calls: the screen was cleared when it changes */
uint16_t game_runs(void);

#endif
