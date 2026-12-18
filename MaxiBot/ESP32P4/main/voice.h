#pragma once

/* Gemini conversation through the gateway (server/conversation.py), ported
 * from MiniBot's voice.cpp: chime, mic audio up, reply audio down, mic muted
 * while the reply plays, 8 s follow-up window. URL and key are in NVS. */
void voice_init(void);

/* Starts a session (called on the wake word); ignored while one runs. */
void voice_start(void);

/* Registers `voice`: status, url <ws://...>, key <key>, start, stop. */
void voice_register_command(void);
