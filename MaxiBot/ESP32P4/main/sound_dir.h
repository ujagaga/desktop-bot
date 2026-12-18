#pragma once
#include <stdbool.h>

/* Direction of the loudest sound in the last 1.5 s, from the four mics
 * (GCC-PHAT time differences, least-squares fit). Azimuth in degrees
 * relative to the head: 0 = front, positive = left, +-180 = behind.
 * Returns false when there was no clear sound. */
bool sound_dir_estimate(float *azimuth_deg);

/* After the wake word: turns the head toward the voice, unless the speaker
 * played in the last 1.5 s or the voice is already within 15 deg of ahead. */
void sound_dir_turn_head(void);

/* Registers `dir`: listen 1.5 s, print the direction; `dir turn` also turns
 * the head; `dir last` shows what the last wake word did. */
void sound_dir_register_command(void);
