#pragma once

/* Registers `tof [grid]`: VL53L5CX distance readings. The sensor is set up
 * on first use, on the MPU6050 I2C bus. */
void tof_register_command(void);
