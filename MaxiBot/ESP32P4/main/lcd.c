/*
 * ST7789 LCD text screen: four lines of 28 characters in landscape.
 */
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <sys/param.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_st7789.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "cmd.h"
#include "config.h"
#include "font.h"
#include "lcd.h"

/* RGB565, byte-swapped because the panel takes the high byte first. */
#define SWAP(c)       ((uint16_t)(((c) >> 8) | ((c) << 8)))
#define COLOR_BG      SWAP(LCD_COLOR_BG)
#define COLOR_TEXT    SWAP(LCD_COLOR_TEXT)
#define COLOR_ACCENT  SWAP(LCD_COLOR_ACCENT)
/* A voice this loud (peak) fills the height; the wave has this many periods. */
#define WAVE_FULL_SCALE 16384
#define WAVE_CYCLES     3

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_frame;
static SemaphoreHandle_t s_frame_free;
static SemaphoreHandle_t s_lock;
static volatile bool s_lamp;  /* the screen is a night lamp: no other drawing */

static bool on_trans_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(s_frame_free, &woken);
    return woken == pdTRUE;
}

void lcd_init(void)
{
    gpio_config_t bl_cfg = {
        .pin_bit_mask = 1ULL << LCD_BL_PIN,
        .mode = GPIO_MODE_OUTPUT,
    };
    ESP_ERROR_CHECK(gpio_config(&bl_cfg));
    gpio_set_level(LCD_BL_PIN, !LCD_BL_ON);

    const spi_bus_config_t bus_cfg = {
        .sclk_io_num = LCD_SCL_PIN,
        .mosi_io_num = LCD_SDA_PIN,
        .miso_io_num = -1,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = LCD_W * LCD_H * sizeof(uint16_t),
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_SPI_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    s_frame_free = xSemaphoreCreateBinary();
    xSemaphoreGive(s_frame_free);
    s_lock = xSemaphoreCreateMutex();

    esp_lcd_panel_io_handle_t io;
    const esp_lcd_panel_io_spi_config_t io_cfg = {
        .cs_gpio_num = LCD_CS_PIN,
        .dc_gpio_num = LCD_DC_PIN,
        .spi_mode = 0,
        .pclk_hz = 20 * 1000 * 1000,
        .trans_queue_depth = 4,
        .on_color_trans_done = on_trans_done,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_spi(LCD_SPI_HOST, &io_cfg, &io));

    const esp_lcd_panel_dev_config_t panel_cfg = {
        .reset_gpio_num = LCD_RST_PIN,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
    };
    ESP_ERROR_CHECK(esp_lcd_new_panel_st7789(io, &panel_cfg, &s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_reset(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_init(s_panel));
    ESP_ERROR_CHECK(esp_lcd_panel_invert_color(s_panel, false));
    ESP_ERROR_CHECK(esp_lcd_panel_swap_xy(s_panel, true));
    ESP_ERROR_CHECK(esp_lcd_panel_mirror(s_panel, true, false));
    ESP_ERROR_CHECK(esp_lcd_panel_set_gap(s_panel, LCD_X_GAP, LCD_Y_GAP));

    s_frame = heap_caps_malloc(LCD_W * LCD_H * sizeof(uint16_t), MALLOC_CAP_DMA);
    assert(s_frame != NULL);
    lcd_text(NULL, NULL, NULL, NULL);
    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(s_panel, true));

    /* Backlight PWM; timer 0 and channels 0-1 are the head servos'. */
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_1,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));
    const ledc_channel_config_t channel = {
        .gpio_num = LCD_BL_PIN,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_2,
        .timer_sel = LEDC_TIMER_1,
        .flags.output_invert = !LCD_BL_ON,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
    /* The last `bl` setting, saved in NVS; 100 until one is saved. */
    uint8_t percent = 100;
    nvs_handle_t nvs;
    if (nvs_open("lcd", NVS_READONLY, &nvs) == ESP_OK) {
        nvs_get_u8(nvs, "bl", &percent);
        nvs_close(nvs);
    }
    lcd_backlight(percent <= 100 ? percent : 100);
}

static int s_backlight;

void lcd_backlight(int percent)
{
    s_backlight = percent;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, percent * 1023 / 100);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
}

static int cmd_bl(int argc, char **argv)
{
    if (argc == 2) {
        char *end;
        long percent = strtol(argv[1], &end, 10);
        if (*end || percent < 0 || percent > 100) {
            cmd_printf("ERR bl <0-100>\n");
            return 1;
        }
        lcd_backlight(percent);
        nvs_handle_t nvs;
        if (nvs_open("lcd", NVS_READWRITE, &nvs) == ESP_OK) {
            nvs_set_u8(nvs, "bl", (uint8_t)percent);
            nvs_commit(nvs);
            nvs_close(nvs);
        }
    } else if (argc != 1) {
        cmd_printf("ERR bl [0-100]\n");
        return 1;
    }
    cmd_printf("BACKLIGHT %d\n", s_backlight);
    return 0;
}

void lcd_lamp(bool on)
{
    if (on) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
        xSemaphoreTake(s_frame_free, portMAX_DELAY);
        for (int i = 0; i < LCD_W * LCD_H; i++) {
            s_frame[i] = 0xFFFF;  /* white */
        }
        ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_frame));
        s_lamp = true;
        xSemaphoreGive(s_lock);
        /* Full brightness without touching the saved setting. */
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2, 1023);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_2);
    } else if (s_lamp) {
        s_lamp = false;
        lcd_backlight(s_backlight);
        lcd_wave(0);
    }
}

static int cmd_lamp(int argc, char **argv)
{
    if (argc == 2 && (strcmp(argv[1], "on") == 0 || strcmp(argv[1], "off") == 0)) {
        lcd_lamp(strcmp(argv[1], "on") == 0);
    } else if (argc != 1) {
        cmd_printf("ERR lamp [on|off]\n");
        return 1;
    }
    cmd_printf("LAMP %s\n", s_lamp ? "on" : "off");
    return 0;
}

void lcd_register_command(void)
{
    const esp_console_cmd_t cmd = {
        .command = "bl",
        .help = "bl | bl <0-100>   LCD backlight brightness in percent (saved)",
        .func = cmd_bl,
    };
    cmd_register(&cmd);
    const esp_console_cmd_t lamp = {
        .command = "lamp",
        .help = "lamp | lamp on|off   night lamp: white screen at full backlight",
        .func = cmd_lamp,
    };
    cmd_register(&lamp);
}

_Static_assert(4 * FONT_H <= LCD_H - LCD_PAD_TOP - LCD_PAD_BOTTOM, "4 text lines must fit");

static void draw_line(int row, const char *text, uint16_t color)
{
    int max_chars = (LCD_W - LCD_PAD_LEFT - LCD_PAD_RIGHT) / FONT_W;
    for (int i = 0; text[i] != 0 && i < max_chars; i++) {
        unsigned char c = text[i];
        if (c < 32 || c > 126) {
            c = '?';
        }
        const uint16_t *glyph = FONT[c - 32];
        for (int y = 0; y < FONT_H; y++) {
            uint16_t *px = s_frame + (LCD_PAD_TOP + row * FONT_H + y) * LCD_W + LCD_PAD_LEFT + i * FONT_W;
            for (int x = 0; x < FONT_W; x++) {
                if (glyph[y] & (1 << (FONT_W - 1 - x))) {
                    px[x] = color;
                }
            }
        }
    }
}

void lcd_text(const char *l0, const char *l1, const char *l2, const char *l3)
{
    const char *lines[] = { l0, l1, l2, l3 };
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_lamp) {
        xSemaphoreGive(s_lock);
        return;
    }
    /* Wait until the previous frame has been sent out of the buffer. */
    xSemaphoreTake(s_frame_free, portMAX_DELAY);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        s_frame[i] = COLOR_BG;
    }
    for (int row = 0; row < 4; row++) {
        if (lines[row] != NULL) {
            draw_line(row, lines[row], row == 0 ? COLOR_ACCENT : COLOR_TEXT);
        }
    }
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_frame));
    xSemaphoreGive(s_lock);
}

void lcd_wave(int level)
{
    static float phase;
    const int mid = (LCD_PAD_TOP + LCD_H) / 2, half = (LCD_H - LCD_PAD_TOP) / 2 - 1;
    const float height = half * fminf(1.0f, (float)level / WAVE_FULL_SCALE);
    phase += 0.6f;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_lamp) {
        xSemaphoreGive(s_lock);
        return;
    }
    xSemaphoreTake(s_frame_free, portMAX_DELAY);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        s_frame[i] = COLOR_BG;
    }
    /* WAVE_CYCLES periods, tapered to the line at both ends; each column
     * joins the previous one so the line has no gaps, 2 px thick. */
    int prev = mid;
    for (int x = 0; x < LCD_W; x++) {
        float t = (float)x / (LCD_W - 1);
        int y = mid - (int)lroundf(height * sinf((float)M_PI * t) *
                                   sinf(2.0f * (float)M_PI * WAVE_CYCLES * t - phase));
        for (int row = MIN(prev, y) - 1; row <= MAX(prev, y); row++) {
            if (row >= LCD_PAD_TOP && row < LCD_H) {
                s_frame[row * LCD_W + x] = COLOR_ACCENT;
            }
        }
        prev = y;
    }
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_frame));
    xSemaphoreGive(s_lock);
}

void lcd_big(const char *text)
{
    const int area_w = LCD_W - LCD_PAD_LEFT - LCD_PAD_RIGHT, area_h = LCD_H - LCD_PAD_TOP - LCD_PAD_BOTTOM;
    int len = MAX(1, (int)strlen(text));
    int scale = MAX(1, MIN(area_w / (len * FONT_W), area_h / FONT_H));
    int left = LCD_PAD_LEFT + (area_w - len * FONT_W * scale) / 2;
    int top = LCD_PAD_TOP + (area_h - FONT_H * scale) / 2;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_lamp) {
        xSemaphoreGive(s_lock);
        return;
    }
    xSemaphoreTake(s_frame_free, portMAX_DELAY);
    for (int i = 0; i < LCD_W * LCD_H; i++) {
        s_frame[i] = COLOR_BG;
    }
    for (int i = 0; text[i] != 0; i++) {
        unsigned char c = text[i];
        const uint16_t *glyph = FONT[(c < 32 || c > 126 ? '?' : c) - 32];
        for (int y = 0; y < FONT_H * scale; y++) {
            for (int x = 0; x < FONT_W * scale; x++) {
                int px = left + i * FONT_W * scale + x;
                if (px >= 0 && px < LCD_W && (glyph[y / scale] & (1 << (FONT_W - 1 - x / scale)))) {
                    s_frame[(top + y) * LCD_W + px] = COLOR_ACCENT;
                }
            }
        }
    }
    ESP_ERROR_CHECK(esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_W, LCD_H, s_frame));
    xSemaphoreGive(s_lock);
}
