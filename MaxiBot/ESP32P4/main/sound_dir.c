/*
 * Sound direction from the four head mics. Positions seen from above
 * (camera = front), in units of the square's side: mic1 front-right,
 * mic2 front-left, mic3 back-left, mic4 back-right. The side length
 * cancels out of the angle, so it need not be known; the fit reports it
 * anyway as a sanity check.
 *
 * For each pair, GCC-PHAT over the loudest 32 ms windows gives the arrival
 * time difference to a fraction of a sample (the mics are under 4 samples
 * apart at 16 kHz). The six differences are fitted by least squares to a
 * plane wave from direction (cos az, sin az).
 */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "audio.h"
#include "cmd.h"
#include "config.h"
#include "head.h"
#include "sound_dir.h"
#include "voice.h"

#define MICS       4
#define PAIRS      6
#define N          512                       /* FFT size, 32 ms */
#define HOP        (N / 2)
#define K_MIN      (300 * N / AUDIO_RATE)    /* speech band bins */
#define K_MAX      (4000 * N / AUDIO_RATE)
#define BINS       (K_MAX - K_MIN + 1)
#define MAX_LAG    6.0f                      /* samples; 8.5 cm diagonal is 4 */
#define LAG_STEP   0.05f
/* Windows whose speech-band energy is within this factor of the loudest
 * take part (-6 dB); the loudest must be this many times the median
 * (+6 dB) or there was no clear sound. Band energy, because the mics also
 * pick up a slow pressure swing (~3 Hz) far louder than speech. */
#define LOUD_RATIO 0.25f
#define CLEAR_RATIO 4.0f
#define SOUND_SPEED 343.0f
/* The head does not move for a voice this close to straight ahead. */
#define DEADBAND_DEG 15.0f

static const char *TAG = "sound_dir";
static const float POS[MICS][2] = { { 0.5f, -0.5f }, { 0.5f, 0.5f }, { -0.5f, 0.5f }, { -0.5f, -0.5f } };
static const int PAIR[PAIRS][2] = { { 0, 1 }, { 0, 2 }, { 0, 3 }, { 1, 2 }, { 1, 3 }, { 2, 3 } };

static int32_t *s_buf;                       /* AUDIO_HISTORY_FRAMES frames */
static float s_re[MICS][N], s_im[MICS][N];
static float s_gre[PAIRS][BINS], s_gim[PAIRS][BINS];
static float s_window[N];
static float s_energy[AUDIO_HISTORY_FRAMES / HOP];
/* Last estimate, for the `dir` command. */
static float s_tau[PAIRS], s_peak[PAIRS], s_side_cm, s_clear;
static int s_windows;
/* Last wake word: what was decided, for `dir last`. */
static char s_last_wake[96] = "no wake word yet";

/* In-place radix-2 complex FFT. */
static void fft(float *re, float *im)
{
    for (int i = 1, j = 0; i < N; i++) {
        int bit = N >> 1;
        for (; j & bit; bit >>= 1) {
            j ^= bit;
        }
        j ^= bit;
        if (i < j) {
            float t = re[i]; re[i] = re[j]; re[j] = t;
            t = im[i]; im[i] = im[j]; im[j] = t;
        }
    }
    for (int len = 2; len <= N; len <<= 1) {
        float angle = -2.0f * (float)M_PI / len;
        for (int i = 0; i < N; i += len) {
            for (int k = 0; k < len / 2; k++) {
                float wr = cosf(angle * k), wi = sinf(angle * k);
                float *ar = &re[i + k], *ai = &im[i + k];
                float *br = &re[i + k + len / 2], *bi = &im[i + k + len / 2];
                float tr = *br * wr - *bi * wi, ti = *br * wi + *bi * wr;
                *br = *ar - tr; *bi = *ai - ti;
                *ar += tr; *ai += ti;
            }
        }
    }
}

static float sample(size_t frame, int mic)
{
    return (float)(s_buf[frame * MICS + mic] >> 8);
}

bool sound_dir_estimate(float *azimuth_deg)
{
    if (s_buf == NULL) {
        s_buf = heap_caps_malloc(AUDIO_HISTORY_FRAMES * MICS * sizeof(int32_t), MALLOC_CAP_SPIRAM);
        for (int i = 0; i < N; i++) {
            s_window[i] = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / N);
        }
        if (s_buf == NULL) {
            return false;
        }
    }
    audio_history(s_buf, AUDIO_HISTORY_FRAMES);

    const int windows = (AUDIO_HISTORY_FRAMES - N) / HOP + 1;
    float loudest = 0;
    for (int w = 0; w < windows; w++) {
        for (int i = 0; i < N; i++) {
            s_re[0][i] = (sample(w * HOP + i, 0) + sample(w * HOP + i, 1) + sample(w * HOP + i, 2) +
                          sample(w * HOP + i, 3)) * s_window[i];
            s_im[0][i] = 0;
        }
        fft(s_re[0], s_im[0]);
        float e = 0;
        for (int k = K_MIN; k <= K_MAX; k++) {
            e += s_re[0][k] * s_re[0][k] + s_im[0][k] * s_im[0][k];
        }
        s_energy[w] = e;
        loudest = fmaxf(loudest, e);
    }
    /* Median by counting: the energy with half the windows below it. */
    float median = 0;
    for (int w = 0; w < windows; w++) {
        int below = 0;
        for (int v = 0; v < windows; v++) {
            below += s_energy[v] < s_energy[w];
        }
        if (below == windows / 2) {
            median = s_energy[w];
        }
    }
    s_clear = median > 0 ? 10 * log10f(loudest / median) : 0;
    if (loudest < median * CLEAR_RATIO) {
        s_windows = 0;
        return false;
    }

    memset(s_gre, 0, sizeof(s_gre));
    memset(s_gim, 0, sizeof(s_gim));
    s_windows = 0;
    for (int w = 0; w < windows && loudest > 0; w++) {
        if (s_energy[w] < loudest * LOUD_RATIO) {
            continue;
        }
        s_windows++;
        for (int m = 0; m < MICS; m++) {
            for (int i = 0; i < N; i++) {
                s_re[m][i] = sample(w * HOP + i, m) * s_window[i];
                s_im[m][i] = 0;
            }
            fft(s_re[m], s_im[m]);
        }
        /* PHAT: keep only the phase of each cross spectrum bin. */
        for (int p = 0; p < PAIRS; p++) {
            int a = PAIR[p][0], b = PAIR[p][1];
            for (int k = K_MIN; k <= K_MAX; k++) {
                float cr = s_re[a][k] * s_re[b][k] + s_im[a][k] * s_im[b][k];
                float ci = s_im[a][k] * s_re[b][k] - s_re[a][k] * s_im[b][k];
                float mag = sqrtf(cr * cr + ci * ci) + 1e-9f;
                s_gre[p][k - K_MIN] += cr / mag;
                s_gim[p][k - K_MIN] += ci / mag;
            }
        }
    }
    if (s_windows == 0) {
        return false;
    }

    /* Peak of the cross correlation at fractional lags: positive tau means
     * the first mic of the pair hears the sound later. */
    for (int p = 0; p < PAIRS; p++) {
        s_peak[p] = -INFINITY;
        for (float tau = -MAX_LAG; tau <= MAX_LAG + 1e-3f; tau += LAG_STEP) {
            float r = 0;
            for (int k = K_MIN; k <= K_MAX; k++) {
                float phase = 2.0f * (float)M_PI * k * tau / N;
                r += s_gre[p][k - K_MIN] * cosf(phase) - s_gim[p][k - K_MIN] * sinf(phase);
            }
            if (r > s_peak[p]) {
                s_peak[p] = r;
                s_tau[p] = tau;
            }
        }
        s_peak[p] /= (float)s_windows * BINS;  /* 1 = perfectly coherent */
    }

    /* tau_ab = -(pos_a - pos_b) . v, with v = side / speed * direction in
     * samples; weighted least squares for v. */
    float aa = 0, ab = 0, bb = 0, ya = 0, yb = 0;
    for (int p = 0; p < PAIRS; p++) {
        float wt = fmaxf(s_peak[p], 0);
        float dx = -(POS[PAIR[p][0]][0] - POS[PAIR[p][1]][0]);
        float dy = -(POS[PAIR[p][0]][1] - POS[PAIR[p][1]][1]);
        aa += wt * dx * dx; ab += wt * dx * dy; bb += wt * dy * dy;
        ya += wt * dx * s_tau[p]; yb += wt * dy * s_tau[p];
    }
    float det = aa * bb - ab * ab;
    if (fabsf(det) < 1e-9f) {
        return false;
    }
    float vx = (bb * ya - ab * yb) / det, vy = (aa * yb - ab * ya) / det;
    s_side_cm = sqrtf(vx * vx + vy * vy) / AUDIO_RATE * SOUND_SPEED * 100;
    *azimuth_deg = atan2f(vy, vx) * 180 / (float)M_PI;
    return true;
}

void sound_dir_turn_head(void)
{
    float azimuth;
    /* The speaker is in the head: its sound in the history would point the
     * head at the speaker, not at the person. */
    if (voice_played_within(AUDIO_HISTORY_FRAMES * 1000 / AUDIO_RATE)) {
        snprintf(s_last_wake, sizeof(s_last_wake), "skipped: speaker played in the last 1.5 s");
    } else if (!sound_dir_estimate(&azimuth)) {
        snprintf(s_last_wake, sizeof(s_last_wake), "no clear direction (loudest %.1f dB over median)", s_clear);
    } else if (fabsf(azimuth) < DEADBAND_DEG) {
        snprintf(s_last_wake, sizeof(s_last_wake), "azimuth %.0f deg: already facing, no move", azimuth);
    } else {
        float pan = head_pan() + HEAD_PAN_LEFT * azimuth;
        snprintf(s_last_wake, sizeof(s_last_wake), "azimuth %.0f deg, pan %.0f -> %.0f", azimuth, head_pan(),
                 fminf(180, fmaxf(0, pan)));
        head_set_pan(pan);
    }
    ESP_LOGI(TAG, "%s", s_last_wake);
}

static int cmd_dir(int argc, char **argv)
{
    if (argc == 2 && strcmp(argv[1], "last") == 0) {
        cmd_printf("DIR last wake word: %s\n", s_last_wake);
        return 0;
    }
    bool turn = argc == 2 && strcmp(argv[1], "turn") == 0;
    if (argc > 2 || (argc == 2 && !turn)) {
        cmd_printf("ERR dir [turn | last]\n");
        return 1;
    }
    vTaskDelay(pdMS_TO_TICKS(AUDIO_HISTORY_FRAMES * 1000 / AUDIO_RATE));
    float azimuth;
    if (!sound_dir_estimate(&azimuth)) {
        cmd_printf("DIR no clear sound (loudest %.1f dB over median)\n", s_clear);
        return 1;
    }
    cmd_printf("DIR azimuth %.0f deg (0 front, + left) windows %d side %.1f cm, loudest %.1f dB over median\n",
               azimuth, s_windows, s_side_cm, s_clear);
    for (int p = 0; p < PAIRS; p++) {
        cmd_printf("  mic%d-mic%d lag %+.2f samples, coherence %.2f\n", PAIR[p][0] + 1, PAIR[p][1] + 1, s_tau[p], s_peak[p]);
    }
    if (turn) {
        float pan = head_pan() + HEAD_PAN_LEFT * azimuth;
        head_set_pan(pan);
        cmd_printf("  pan -> %.0f\n", fminf(180, fmaxf(0, pan)));
    }
    return 0;
}

void sound_dir_register_command(void)
{
    const esp_console_cmd_t cmd = {
        .command = "dir",
        .help = "dir [turn]   listen 1.5 s, print the sound direction; turn: point the head at it\n"
                "dir last   what the last wake word did with the head",
        .func = cmd_dir,
    };
    cmd_register(&cmd);
}
