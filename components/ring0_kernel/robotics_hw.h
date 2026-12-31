/**
 * MedOS v6 — Hobby Robotics Hardware Feedback Drivers (Ring 0)
 * ============================================================
 * - ESP32 PCNT quadrature encoder reader (differential drive L/R)
 * - I2C MPU6050 6-axis IMU reader + host-testable raw frame parser
 * - NVS calibration persistence (robotics_cal_t)
 */

#ifndef MEDOS_ROBOTICS_HW_H
#define MEDOS_ROBOTICS_HW_H

#include <stdint.h>
#include <stdbool.h>
#include "robotics_core.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float ax_g, ay_g, az_g;
    float gx_dps, gy_dps, gz_dps;
    float temp_c;
} mpu6050_sample_t;

/* Pure C parser for the 14-byte MPU6050 burst read starting at reg 0x3B (ACCEL_XOUT_H) */
void mpu6050_parse_raw(const uint8_t buf[14], const robotics_cal_t *cal, mpu6050_sample_t *out);

/* Hardware-backed drivers (no-ops / return -1 when compiled on host without ESP_PLATFORM) */
int robotics_encoder_init(int left_a, int left_b, int right_a, int right_b);
int robotics_encoder_read_deltas(int32_t *d_left, int32_t *d_right);

int robotics_mpu6050_init(int i2c_port, int sda_gpio, int scl_gpio, uint8_t addr);
int robotics_mpu6050_read(int i2c_port, uint8_t addr, const robotics_cal_t *cal, mpu6050_sample_t *out);

/* NVS calibration persistence (survives reboot) */
int robotics_cal_save(const robotics_cal_t *cal);
int robotics_cal_load(robotics_cal_t *cal);

#ifdef __cplusplus
}
#endif

#endif /* MEDOS_ROBOTICS_HW_H */
