/*
 * VL53L5CX 8x8 zone ToF on the MPU6050 I2C bus, using ST's ULD
 * (rjrp44/vl53l5cx component). The sensor firmware (~84 KB) is uploaded
 * over I2C on first use.
 *   tof        centre distance in mm (mean of the four centre zones)
 *   tof grid   8x8 distances in mm, '-' for zones without a valid target
 */
#include <string.h>
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_console.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "vl53l5cx_api.h"
#include "config.h"
#include "cmd.h"
#include "tof.h"

static VL53L5CX_Configuration s_dev;
static VL53L5CX_ResultsData s_res;
static bool s_ready;

/* Target status 5 = valid, 9 = valid with a large pulse (ST UM2884). */
static bool zone_valid(int z)
{
    return s_res.nb_target_detected[z] > 0 &&
           (s_res.target_status[z] == 5 || s_res.target_status[z] == 9);
}

static uint8_t sensor_init(void)
{
    if (s_dev.platform.handle == NULL) {
        i2c_master_bus_handle_t bus;
        ESP_ERROR_CHECK(i2c_master_get_bus_handle(IMU_I2C_PORT, &bus));
        const i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = TOF_I2C_ADDR,
            /* 100 kHz test: does the firmware upload pass with weak pull-ups? */
            .scl_speed_hz = 100000,
        };
        ESP_ERROR_CHECK(i2c_master_bus_add_device(bus, &dev_cfg, &s_dev.platform.handle));
        /* LPn high enables the sensor's I2C interface. */
        gpio_set_direction(TOF_LPN_PIN, GPIO_MODE_OUTPUT);
        gpio_set_level(TOF_LPN_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    uint8_t alive = 0;
    uint8_t st = vl53l5cx_is_alive(&s_dev, &alive);
    if (st != VL53L5CX_STATUS_OK || !alive) {
        cmd_printf("VL53L5CX not found (status %u)\n", st);
        return st ? st : 1;
    }
    cmd_printf("VL53L5CX found, uploading firmware...\n");
    st = vl53l5cx_init(&s_dev);
    if (st == VL53L5CX_STATUS_OK) st = vl53l5cx_set_resolution(&s_dev, VL53L5CX_RESOLUTION_8X8);
    if (st == VL53L5CX_STATUS_OK) st = vl53l5cx_set_ranging_frequency_hz(&s_dev, 10);
    if (st == VL53L5CX_STATUS_OK) st = vl53l5cx_start_ranging(&s_dev);
    return st;
}

/* Waits up to 1 s for a new frame and reads it into s_res. */
static uint8_t read_frame(void)
{
    uint8_t ready = 0, st = VL53L5CX_STATUS_OK;
    for (int t = 0; t < 200 && st == VL53L5CX_STATUS_OK && !ready; t++) {
        st = vl53l5cx_check_data_ready(&s_dev, &ready);
        if (!ready) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }
    if (st == VL53L5CX_STATUS_OK && !ready) {
        return 1;
    }
    if (st == VL53L5CX_STATUS_OK) {
        st = vl53l5cx_get_ranging_data(&s_dev, &s_res);
    }
    return st;
}

static int cmd_tof(int argc, char **argv)
{
    bool grid = argc > 1 && strcmp(argv[1], "grid") == 0;
    if (argc > 1 && !grid) {
        cmd_printf("usage: tof [grid]\n");
        return 1;
    }
    uint8_t st = VL53L5CX_STATUS_OK;
    if (!s_ready) {
        st = sensor_init();
        s_ready = st == VL53L5CX_STATUS_OK;
    }
    if (st == VL53L5CX_STATUS_OK) {
        st = read_frame();
    }
    if (st != VL53L5CX_STATUS_OK) {
        s_ready = false;
        cmd_printf("ERR tof status %u\n", st);
        return 1;
    }

    if (grid) {
        for (int row = 0; row < 8; row++) {
            for (int col = 0; col < 8; col++) {
                int z = row * 8 + col;
                if (zone_valid(z)) {
                    cmd_printf("%5d", s_res.distance_mm[z]);
                } else {
                    cmd_printf("    -");
                }
            }
            cmd_printf("\n");
        }
        return 0;
    }

    static const int centre[] = { 27, 28, 35, 36 };
    int sum = 0, n = 0;
    for (int i = 0; i < 4; i++) {
        if (zone_valid(centre[i])) {
            sum += s_res.distance_mm[centre[i]];
            n++;
        }
    }
    if (n == 0) {
        cmd_printf("no target\n");
    } else {
        cmd_printf("%d mm\n", sum / n);
    }
    return 0;
}

void tof_register_command(void)
{
    const esp_console_cmd_t cmd = {
        .command = "tof",
        .help = "tof [grid]   centre distance or 8x8 VL53L5CX distances in mm",
        .func = cmd_tof,
    };
    cmd_register(&cmd);
}
