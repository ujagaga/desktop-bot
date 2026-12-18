#pragma once
#include <stdint.h>

void lcd_init(void);

/* Clears the screen and shows up to four lines; NULL leaves a line blank.
 * The first line is drawn in the accent color. */
void lcd_text(const char *l0, const char *l1, const char *l2, const char *l3);

/* Clears the screen and draws a smooth wave across the full width, as tall
 * as `level` (0-32767, the voice's loudness); each call moves it along.
 * 0 draws a flat line. */
void lcd_wave(int level);

/* Backlight brightness, 0 (off) to 100 percent. */
void lcd_backlight(int percent);

/* Registers `bl [0-100]`: show or set the backlight brightness; a set value
 * is saved in NVS and restored at boot. */
void lcd_register_command(void);
