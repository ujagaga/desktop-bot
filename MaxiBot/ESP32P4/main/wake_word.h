#pragma once
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the microWakeWord "hey jarvis" listener task on the microphone. */
void wake_word_start(void);

/* Registers the `ww` console command: detection statistics since last call. */
void wake_word_register_command(void);

/* While set, the 16-bit mic samples the wake word hears are also copied into
 * buffer (for the voice session). NULL stops copying. */
void wake_word_set_capture(StreamBufferHandle_t buffer);

#ifdef __cplusplus
}
#endif
