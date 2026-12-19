/*
 * Voice session with the Gemini gateway, ported from MiniBot/ESP32_S3/voice.cpp
 * (git history). The gateway protocol: binary frames are 16 kHz 16-bit mono
 * PCM both ways; text frames are JSON ("ready", "transcript", "interrupted",
 * "display", "chime", "turn_complete", "session_ending", "error" from the gateway;
 * "audio_end" and "stop" from the robot).
 *
 * The websocket client runs its own task and only queues audio and sets
 * flags; voice_task does everything else, so the client is never stopped
 * from inside its own event handler.
 */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_websocket_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"
#include "nvs.h"
#include "audio.h"
#include "cmd.h"
#include "config.h"
#include "lcd.h"
#include "voice.h"
#include "wake_word.h"
#include "wifi.h"

#define BYTES_PER_SECOND   (AUDIO_RATE * 2)
#define MIC_BUFFER_BYTES   (2 * BYTES_PER_SECOND)   /* covers the connect after the wake word */
#define PLAY_BUFFER_BYTES  (60 * BYTES_PER_SECOND)  /* replies arrive faster than real time */
#define SEND_CHUNK_BYTES   (BYTES_PER_SECOND / 10)  /* 100 ms frames */
#define CONNECT_TIMEOUT_MS 10000
#define FOLLOW_UP_MS       8000
#define MAX_SESSION_MS     180000
/* Mic stays muted this long after the last played sample (no echo cancellation). */
#define ECHO_TAIL_MS       300
#define CHIME_AMPLITUDE    3000.0f                  /* about -21 dBFS */
#define ERROR_SCREEN_MS    2000
#define WAVE_FRAME_MS      50
#define MAX_DISPLAY_S      600
#define NVS_NAMESPACE      "voice"

typedef enum { IDLE, CONNECTING, ACTIVE } state_t;
static const char *const STATE_NAMES[] = { "idle", "connecting", "active" };

static const char *TAG = "voice";

static char s_url[128] = VOICE_DEFAULT_URL;
static char s_key[96];
static esp_websocket_client_handle_t s_client;
static StreamBufferHandle_t s_mic;
static StreamBufferHandle_t s_play;

static volatile state_t s_state = IDLE;
static volatile bool s_start_requested, s_stop_requested;
static const char *volatile s_end_error;      /* set by the client task: end the session */
static volatile bool s_end_requested;
static volatile int64_t s_last_play_ms;
static volatile int64_t s_last_activity_ms;
static int64_t s_start_ms;
static bool s_audio_since_end;
static const char *s_last_error = "none";
static int64_t s_error_ms;                     /* error text on screen since */
/* A gateway "display" stays s_display_hold_ms, or until the session ends when 0. */
static bool s_display_held;
static int64_t s_display_start_ms, s_display_hold_ms;
static uint32_t s_sessions, s_sent, s_received, s_dropped;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

static bool speaking(void)
{
    return xStreamBufferBytesAvailable(s_play) > 0 || now_ms() - s_last_play_ms < ECHO_TAIL_MS;
}

static void drain(StreamBufferHandle_t buffer)
{
    uint8_t scratch[256];
    while (xStreamBufferReceive(buffer, scratch, sizeof(scratch), 0)) {
    }
}

/* Three quiet rising tones (C5, E5, G5) with short fades to avoid clicks. */
static void queue_chime(void)
{
    static const float notes[] = { 523.25f, 659.25f, 783.99f };
    enum { TONE = AUDIO_RATE * 90 / 1000, GAP = AUDIO_RATE * 25 / 1000, FADE = AUDIO_RATE * 8 / 1000 };
    static int16_t samples[TONE + GAP];
    for (int n = 0; n < 3; n++) {
        for (int i = 0; i < TONE + GAP; i++) {
            float envelope = 0;
            if (i < TONE) {
                int edge = MIN(i, TONE - 1 - i);
                envelope = edge < FADE ? (float)edge / FADE : 1.0f;
            }
            samples[i] = (int16_t)(CHIME_AMPLITUDE * envelope * sinf(2.0f * (float)M_PI * notes[n] * i / AUDIO_RATE));
        }
        xStreamBufferSend(s_play, samples, sizeof(samples), 0);
    }
}

/* The waveform shows unless gateway data or an error is on screen. */
static bool screen_free(void)
{
    return !s_display_held && !s_error_ms;
}

static void play_task(void *arg)
{
    static int16_t samples[256];
    int64_t wave_ms = 0;
    int peak = 0;  /* loudest sample since the last wave frame */
    size_t carry = 0;  /* a frame can end on an odd byte */
    bool amp_on = false;
    while (true) {
        size_t bytes = xStreamBufferReceive(s_play, (uint8_t *)samples + carry, sizeof(samples) - carry,
                                            pdMS_TO_TICKS(50));
        if (bytes) {
            if (!amp_on) {
                audio_amp(true);
                amp_on = true;
                vTaskDelay(pdMS_TO_TICKS(10));  /* amplifier start-up */
            }
            bytes += carry;
            audio_play(samples, bytes / 2);
            for (size_t i = 0; i < bytes / 2; i++) {
                peak = MAX(peak, abs(samples[i]));
            }
            if (now_ms() - wave_ms >= WAVE_FRAME_MS && screen_free()) {
                wave_ms = now_ms();
                lcd_wave(peak);
                peak = 0;
            }
            carry = bytes % 2;
            if (carry) {
                ((uint8_t *)samples)[0] = ((uint8_t *)samples)[bytes - 1];
            }
            s_last_play_ms = now_ms();
        } else if (amp_on && now_ms() - s_last_play_ms > ECHO_TAIL_MS) {
            audio_amp(false);
            amp_on = false;
            if (screen_free()) {
                lcd_wave(0);
            }
        }
    }
}

/* An error stays on screen briefly so a silent robot is not mistaken for a slow one. */
static void show_result(const char *error)
{
    if (error) {
        s_last_error = error;
        ESP_LOGW(TAG, "%s", error);
        lcd_text("Voice", error, NULL, NULL);
        s_error_ms = now_ms();
    } else if (!s_display_held || !s_display_hold_ms) {
        s_display_held = false;
        wifi_show_status();
    }
}

static void end_session(const char *error)
{
    if (s_state == IDLE) {
        return;
    }
    s_state = IDLE;
    wake_word_set_capture(NULL);
    if (esp_websocket_client_is_connected(s_client)) {
        esp_websocket_client_send_text(s_client, "{\"type\":\"stop\"}", 15, pdMS_TO_TICKS(500));
    }
    esp_websocket_client_destroy(s_client);
    s_client = NULL;
    show_result(error);
}

static void request_end(const char *error)
{
    s_end_error = error;
    s_end_requested = true;
}

static void handle_text(const char *data, int len)
{
    cJSON *doc = cJSON_ParseWithLength(data, len);
    if (doc == NULL) {
        return;
    }
    const char *type = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "type"));
    type = type ? type : "";
    if (strcmp(type, "ready") == 0) {
        s_last_activity_ms = now_ms();
        s_state = ACTIVE;
    } else if (strcmp(type, "transcript") == 0) {
        const char *role = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "role"));
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "text"));
        if (role && strcmp(role, "user") == 0) {
            s_last_activity_ms = now_ms();
        }
        ESP_LOGI(TAG, "%s: %s", role ? role : "?", text ? text : "");
    } else if (strcmp(type, "chime") == 0) {
        queue_chime();
    } else if (strcmp(type, "interrupted") == 0) {
        drain(s_play);
    } else if (strcmp(type, "error") == 0) {
        const char *error = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "error"));
        ESP_LOGW(TAG, "gateway error: %s", error ? error : "");
        request_end("gateway error");
    } else if (strcmp(type, "display") == 0) {
        const char *clock = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "clock"));
        const char *text = cJSON_GetStringValue(cJSON_GetObjectItem(doc, "text"));
        const cJSON *seconds = cJSON_GetObjectItem(doc, "seconds");
        if (clock || text) {
            lcd_big(clock ? clock : text);
            s_display_held = true;
            s_display_start_ms = now_ms();
            s_display_hold_ms = cJSON_IsNumber(seconds) ? MIN(MAX((int)seconds->valuedouble, 0), MAX_DISPLAY_S) * 1000 : 0;
        }
    } else if (strcmp(type, "session_ending") == 0) {
        request_end("gateway ended session");
    }
    cJSON_Delete(doc);
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *event_data)
{
    esp_websocket_event_data_t *data = event_data;
    switch (id) {
    case WEBSOCKET_EVENT_DATA:
        if (data->op_code == 0x2 || (data->op_code == 0x0 && data->payload_offset > 0)) {
            size_t queued = xStreamBufferSend(s_play, data->data_ptr, data->data_len, 0);
            s_received += data->data_len;
            s_dropped += data->data_len - queued;
            s_last_activity_ms = now_ms();
        } else if (data->op_code == 0x1 && data->payload_offset == 0 && data->data_len == data->payload_len) {
            handle_text(data->data_ptr, data->data_len);
        }
        break;
    case WEBSOCKET_EVENT_DISCONNECTED:
    case WEBSOCKET_EVENT_CLOSED:
    case WEBSOCKET_EVENT_ERROR:
        request_end(s_state == CONNECTING ? "connect failed" : "disconnected");
        break;
    default:
        break;
    }
}

static void start_session(void)
{
    s_sessions++;
    s_last_error = "none";
    s_error_ms = 0;
    s_start_ms = s_last_activity_ms = now_ms();
    s_audio_since_end = false;
    s_end_requested = false;
    drain(s_mic);
    /* The gateway chimes, or greets a recognized face, once the head faces the speaker; when there
     * is no gateway to do it, chime now. */
    if (!s_key[0]) {
        queue_chime();
        show_result("not configured");
        return;
    }
    if (!wifi_connected()) {
        queue_chime();
        show_result("no Wi-Fi");
        return;
    }
    static char headers[128];
    snprintf(headers, sizeof(headers), "X-API-Key: %s\r\n", s_key);
    const esp_websocket_client_config_t cfg = {
        .uri = s_url,
        .headers = headers,
        .disable_auto_reconnect = true,
        .buffer_size = 8192,      /* gateway audio frames are 4 KB */
        .task_stack = 6144,
        .network_timeout_ms = CONNECT_TIMEOUT_MS,
    };
    s_client = esp_websocket_client_init(&cfg);
    if (s_client == NULL) {
        queue_chime();
        show_result("client init failed");
        return;
    }
    esp_websocket_register_events(s_client, WEBSOCKET_EVENT_ANY, on_event, NULL);
    s_state = CONNECTING;
    lcd_wave(0);
    wake_word_set_capture(s_mic);
    if (esp_websocket_client_start(s_client) != ESP_OK) {
        end_session("connect failed");
    }
}

static void voice_task(void *arg)
{
    static uint8_t chunk[SEND_CHUNK_BYTES];
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(20));
        int64_t now = now_ms();
        if (s_display_held && s_display_hold_ms && now - s_display_start_ms >= s_display_hold_ms) {
            s_display_held = false;
            if (!s_error_ms) {
                wifi_show_status();
            }
        }
        if (s_error_ms && now - s_error_ms > ERROR_SCREEN_MS) {
            s_error_ms = 0;
            if (s_state == IDLE) {
                show_result(NULL);
            }
        }
        if (s_stop_requested) {
            s_stop_requested = false;
            end_session(NULL);
        }
        if (s_start_requested) {
            s_start_requested = false;
            if (s_state == IDLE) {
                start_session();
            }
        }
        if (s_state == IDLE) {
            continue;
        }
        if (s_end_requested) {
            end_session(s_end_error);
            continue;
        }

        if (speaking()) {
            /* Never send our own voice or the chime to Gemini. */
            s_last_activity_ms = now;
            drain(s_mic);
            if (s_audio_since_end) {
                esp_websocket_client_send_text(s_client, "{\"type\":\"audio_end\"}", 20, pdMS_TO_TICKS(500));
                s_audio_since_end = false;
            }
        } else if (s_state == ACTIVE) {
            while (xStreamBufferBytesAvailable(s_mic) >= SEND_CHUNK_BYTES) {
                size_t bytes = xStreamBufferReceive(s_mic, chunk, SEND_CHUNK_BYTES, 0);
                if (esp_websocket_client_send_bin(s_client, (const char *)chunk, bytes, pdMS_TO_TICKS(1000)) < 0) {
                    break;
                }
                s_sent += bytes;
                s_audio_since_end = true;
            }
        }

        if (s_state == CONNECTING && now - s_start_ms > CONNECT_TIMEOUT_MS) {
            end_session("connect timeout");
        } else if (s_state == ACTIVE && now - s_last_activity_ms > FOLLOW_UP_MS) {
            end_session(NULL);  /* follow-up window over */
        } else if (now - s_start_ms > MAX_SESSION_MS) {
            end_session("max session length");
        }
    }
}

void voice_init(void)
{
    nvs_handle_t nvs;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs) == ESP_OK) {
        size_t len = sizeof(s_url);
        nvs_get_str(nvs, "url", s_url, &len);
        len = sizeof(s_key);
        nvs_get_str(nvs, "key", s_key, &len);
        nvs_close(nvs);
    }
    static StaticStreamBuffer_t mic_struct, play_struct;
    uint8_t *mic_storage = heap_caps_malloc(MIC_BUFFER_BYTES + 1, MALLOC_CAP_SPIRAM);
    uint8_t *play_storage = heap_caps_malloc(PLAY_BUFFER_BYTES + 1, MALLOC_CAP_SPIRAM);
    if (mic_storage == NULL || play_storage == NULL) {
        ESP_LOGE(TAG, "PSRAM buffers unavailable");
        return;
    }
    s_mic = xStreamBufferCreateStatic(MIC_BUFFER_BYTES, 1, mic_storage, &mic_struct);
    s_play = xStreamBufferCreateStatic(PLAY_BUFFER_BYTES, 1, play_storage, &play_struct);
    xTaskCreate(play_task, "voiceplay", 4096, NULL, 5, NULL);
    xTaskCreate(voice_task, "voice", 4096, NULL, 4, NULL);
}

bool voice_played_within(int ms)
{
    return s_last_play_ms != 0 && now_ms() - s_last_play_ms < ms;
}

void voice_start(void)
{
    if (s_play != NULL) {
        s_start_requested = true;
    }
}

static esp_err_t save(const char *key, const char *value)
{
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs, key, value);
        if (err == ESP_OK) {
            err = nvs_commit(nvs);
        }
        nvs_close(nvs);
    }
    return err;
}

static int cmd_voice(int argc, char **argv)
{
    if (argc == 3 && strcmp(argv[1], "url") == 0) {
        if ((strncmp(argv[2], "ws://", 5) != 0 && strncmp(argv[2], "wss://", 6) != 0) ||
            strlen(argv[2]) >= sizeof(s_url) || save("url", argv[2]) != ESP_OK) {
            cmd_printf("ERR voice url ws://host:port/path (max %u chars)\n", (unsigned)sizeof(s_url) - 1);
            return 1;
        }
        strcpy(s_url, argv[2]);
    } else if (argc == 3 && strcmp(argv[1], "key") == 0) {
        if (strlen(argv[2]) >= sizeof(s_key) || save("key", argv[2]) != ESP_OK) {
            cmd_printf("ERR voice key too long or not saved\n");
            return 1;
        }
        strcpy(s_key, argv[2]);
    } else if (argc == 2 && strcmp(argv[1], "start") == 0) {
        voice_start();
    } else if (argc == 2 && strcmp(argv[1], "stop") == 0) {
        s_stop_requested = true;
    } else if (argc != 1) {
        cmd_printf("ERR voice [url <ws://...> | key <key> | start | stop]\n");
        return 1;
    }
    cmd_printf("VOICE state=%s url=%s key=%s sessions=%lu sent=%lus received=%lus dropped=%lu last_error=%s\n",
               STATE_NAMES[s_state], s_url, s_key[0] ? "set" : "(unset)", (unsigned long)s_sessions,
               (unsigned long)(s_sent / BYTES_PER_SECOND), (unsigned long)(s_received / BYTES_PER_SECOND),
               (unsigned long)s_dropped, s_last_error);
    return 0;
}

void voice_register_command(void)
{
    const esp_console_cmd_t cmd = {
        .command = "voice",
        .help = "voice | voice url <ws://...> | voice key <key> | voice start | voice stop",
        .func = cmd_voice,
    };
    cmd_register(&cmd);
}
