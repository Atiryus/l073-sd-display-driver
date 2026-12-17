#ifndef MEDIA_APP_H
#define MEDIA_APP_H

#include <stdint.h>

/* Reads note number `index` (wraps around) from NOTLAR.TXT into out.
 * Creates the file with a sample note if it is missing.
 * Returns the number of notes, 0 if none or the card is unusable. */
uint16_t media_read_note(uint16_t index, char *out, uint16_t max);

/* Draws the BMP file number `index` (wraps around) from the card root.
 * The file must be an uncompressed 24 bit BMP up to 240x240.
 * Returns 0 when drawn, 1 when there is no BMP file, a negative number on error.
 * *count gets the number of BMP files. */
int media_show_bmp(uint8_t index, uint8_t *count);

/* Writes DEMO.BMP, a 240x240 test picture (debug aid, serial key 'd') */
int media_make_demo_bmp(void);

#endif
