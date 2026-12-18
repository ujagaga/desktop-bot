#pragma once
#include <stdint.h>

void lcd_init(void);

/* Clears the screen and shows up to four lines; NULL leaves a line blank.
 * The first line is drawn in the accent color. */
void lcd_text(const char *l0, const char *l1, const char *l2, const char *l3);

/* Clears the screen and draws `n` samples as a waveform across the full
 * width; n = 0 draws a flat line. */
void lcd_wave(const int16_t *samples, int n);

/* Backlight brightness, 0 (off) to 100 percent. */
void lcd_backlight(int percent);

/* Registers `bl [0-100]`: show or set the backlight brightness; a set value
 * is saved in NVS and restored at boot. */
void lcd_register_command(void);
