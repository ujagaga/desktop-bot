#pragma once

/* Starts the pan/tilt servos at center. */
void head_start(void);

/* Registers the `head` console command:
 *   head                 print current and target angles
 *   head <pan> <tilt>    move to angles in degrees (pan 0-180, tilt
 *                        HEAD_TILT_MIN_DEG-HEAD_TILT_MAX_DEG)
 *   head center */
void head_register_command(void);

/* Current pan angle in degrees (0-180). */
float head_pan(void);

/* Moves the pan servo to deg (clamped to 0-180); tilt stays. */
void head_set_pan(float deg);
