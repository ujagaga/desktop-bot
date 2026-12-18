#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_http_server.h"
#include "config.h"

void audio_start(void);

/* Reads mono samples (32-bit, mic AUDIO_WAKE_MIC) for the wake word. Waits
 * up to 100 ms; returns the number read. */
size_t audio_read(int32_t *samples, size_t count);

/* Frames kept by audio_history(): the last 1.5 s of all four mics. */
#define AUDIO_HISTORY_FRAMES (AUDIO_RATE * 3 / 2)

/* Copies the newest `frames` frames (up to AUDIO_HISTORY_FRAMES) of four
 * 32-bit samples, mic1-mic4, oldest first. */
void audio_history(int32_t *out, size_t frames);

/* Switches the MAX98357A on or off (its SD pin). */
void audio_amp(bool on);

/* Plays 16-bit mono samples on the speaker; waits until they are queued. */
void audio_play(const int16_t *samples, size_t count);

/* Registers `audio test`: tone on the speaker, record 2 s, levels of all
 * four mics, play back the loudest. `audio levels [s]`: live peak level
 * per mic every 250 ms. */
void audio_register_command(void);

/* Registers GET /audio.wav?s=<1-10>: records and returns a 16-bit WAV with
 * four channels, mic1-mic4. With raw=1 (s up to 40): unscaled 32-bit samples. */
void audio_register_http(httpd_handle_t server);
