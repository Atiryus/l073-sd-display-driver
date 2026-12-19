#ifndef AUDIO_H
#define AUDIO_H

#include <stdint.h>
#include "FreeRTOS.h"
#include "task.h"

/* WAV playback from the SD card root through the DAC (PA4 = A2 on the Arduino header).
 * Supports uncompressed PCM, 8 or 16 bit, mono or stereo (stereo is mixed to mono).
 * TIM6 sets the sample rate, DMA moves a double buffer into the DAC, the audio task refills it. */

extern TaskHandle_t audio_handle;

/* Times the refill came too late and a buffer half was played again (heard as crackle) */
extern volatile uint32_t audio_underruns;

/* Creates the audio task. Call before the scheduler runs. */
void audio_start(void);

/* Plays the WAV file number `index` (0-based, wraps around) found in the card root. Returns at once. */
void audio_play(uint8_t index);

void audio_stop(void);

/* Volume in percent, changed by `delta`, limited to 0..100. Returns the new value. */
uint8_t audio_volume_step(int8_t delta);

/* Last value the DAC put out (12 bit); changes while a file plays. */
uint16_t audio_dac_value(void);

#endif
