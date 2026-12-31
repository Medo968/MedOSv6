/**
 * MedOS v6 — Hobby Robotics Hardware Feedback Drivers (Ring 0)
 * Pure C host-testable MPU6050 burst parser + ESP-IDF v5.3 PCNT / I2C / NVS hooks.
 */

#include "robotics_hw.h"
#include <string.h>

#define MPU6050_REG_PWR_MGMT_1 0x6B
#define MPU6050_REG_ACCEL_XOUT 0x3B
#define MPU6050_ACCEL_SCALE    16384.0f /* +/- 2g */
#define MPU6050_GYRO_SCALE     131.0f   /* +/- 250 dps */

static int16_t be_i16(const uint8_t *p) {
    return (int16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

void mpu6050_parse_raw(const uint8_t buf[14], const robotics_cal_t *cal, mpu6050_sample_t *out) {
    if (!buf || !out) return;
    out->ax_g   = (float)be_i16(&buf[0])  / MPU6050_ACCEL_SCALE;
    out->ay_g   = (float)be_i16(&buf[2])  / MPU6050_ACCEL_SCALE;
    out->az_g   = (float)be_i16(&buf[4])  / MPU6050_ACCEL_SCALE;
    out->temp_c = (float)be_i16(&buf[6])  / 340.0f + 36.53f;
    out->gx_dps = (float)be_i16(&buf[8])  / MPU6050_GYRO_SCALE;
    out->gy_dps = (float)be_i16(&buf[10]) / MPU6050_GYRO_SCALE;
    out->gz_dps = (float)be_i16(&buf[12]) / MPU6050_GYRO_SCALE;
    if (cal) {
        out->gx_dps -= cal->imu_gx_bias;
        out->gy_dps -= cal->imu_gy_bias;
        out->gz_dps -= cal->imu_gz_bias;
    }
}

#ifdef ESP_PLATFORM
#include "driver/pulse_cnt.h"
#include "driver/i2c.h"
#include "nvs_flash.h"
#include "nvs.h"

static pcnt_unit_handle_t s_pcnt_left  = NULL;
static pcnt_unit_handle_t s_pcnt_right = NULL;

static int init_pcnt_unit(pcnt_unit_handle_t *out_unit, int pin_a, int pin_b) {
    pcnt_unit_config_t unit_cfg = {
        .high_limit = 32767,
        .low_limit  = -32768,
    };
    pcnt_unit_handle_t unit = NULL;
    if (pcnt_new_unit(&unit_cfg, &unit) != ESP_OK) return -1;

    pcnt_glitch_filter_config_t filter_cfg = {
        .max_glitch_ns = 1250, /* ~100 cycles @ 80 MHz APB */
    };
    pcnt_unit_set_glitch_filter(unit, &filter_cfg);

    pcnt_chan_config_t chan_cfg = {
        .edge_gpio_num  = pin_a,
        .level_gpio_num = pin_b,
    };
    pcnt_channel_handle_t chan = NULL;
    if (pcnt_new_channel(unit, &chan_cfg, &chan) != ESP_OK) {
        pcnt_del_unit(unit);
        return -1;
    }

    pcnt_channel_set_edge_action(chan,
                                 PCNT_CHANNEL_EDGE_ACTION_INCREASE,
                                 PCNT_CHANNEL_EDGE_ACTION_DECREASE);
    pcnt_channel_set_level_action(chan,
                                  PCNT_CHANNEL_LEVEL_ACTION_KEEP,
                                  PCNT_CHANNEL_LEVEL_ACTION_INVERSE);

    if (pcnt_unit_enable(unit) != ESP_OK) {
        pcnt_del_unit(unit);
        return -1;
    }
    pcnt_unit_clear_count(unit);
    pcnt_unit_start(unit);
    *out_unit = unit;
    return 0;
}

int robotics_encoder_init(int left_a, int left_b, int right_a, int right_b) {
    if (s_pcnt_left)  { pcnt_unit_disable(s_pcnt_left);  pcnt_del_unit(s_pcnt_left);  s_pcnt_left  = NULL; }
    if (s_pcnt_right) { pcnt_unit_disable(s_pcnt_right); pcnt_del_unit(s_pcnt_right); s_pcnt_right = NULL; }
    if (init_pcnt_unit(&s_pcnt_left,  left_a,  left_b)  != 0) return -1;
    if (init_pcnt_unit(&s_pcnt_right, right_a, right_b) != 0) {
        pcnt_unit_disable(s_pcnt_left);
        pcnt_del_unit(s_pcnt_left);
        s_pcnt_left = NULL;
        return -1;
    }
    return 0;
}

int robotics_encoder_read_deltas(int32_t *d_left, int32_t *d_right) {
    if (!s_pcnt_left || !s_pcnt_right) return -1;
    int l = 0, r = 0;
    pcnt_unit_get_count(s_pcnt_left,  &l);
    pcnt_unit_get_count(s_pcnt_right, &r);
    pcnt_unit_clear_count(s_pcnt_left);
    pcnt_unit_clear_count(s_pcnt_right);
    if (d_left)  *d_left  = (int32_t)l;
    if (d_right) *d_right = (int32_t)r;
    return 0;
}

int robotics_mpu6050_init(int i2c_port, int sda_gpio, int scl_gpio, uint8_t addr) {
    i2c_config_t conf = {
        .mode = I2C_MODE_MASTER,
        .sda_io_num = sda_gpio,
        .scl_io_num = scl_gpio,
        .sda_pullup_en = GPIO_PULLUP_ENABLE,
        .scl_pullup_en = GPIO_PULLUP_ENABLE,
        .master.clk_speed = 400000,
    };
    if (i2c_param_config((i2c_port_t)i2c_port, &conf) != ESP_OK) return -1;
    if (i2c_driver_install((i2c_port_t)i2c_port, I2C_MODE_MASTER, 0, 0, 0) != ESP_OK) {
        /* Driver may already be installed by another peripheral; still try waking sensor. */
    }
    uint8_t wake[2] = { MPU6050_REG_PWR_MGMT_1, 0x00 };
    esp_err_t rc = i2c_master_write_to_device((i2c_port_t)i2c_port, addr ? addr : 0x68,
                                              wake, sizeof(wake), pdMS_TO_TICKS(50));
    return (rc == ESP_OK) ? 0 : -1;
}

int robotics_mpu6050_read(int i2c_port, uint8_t addr, const robotics_cal_t *cal, mpu6050_sample_t *out) {
    if (!out) return -1;
    uint8_t reg = MPU6050_REG_ACCEL_XOUT;
    uint8_t raw[14];
    esp_err_t rc = i2c_master_write_read_device((i2c_port_t)i2c_port, addr ? addr : 0x68,
                                                &reg, 1, raw, sizeof(raw), pdMS_TO_TICKS(20));
    if (rc != ESP_OK) return -1;
    mpu6050_parse_raw(raw, cal, out);
    return 0;
}

int robotics_cal_save(const robotics_cal_t *cal) {
    if (!cal) return -1;
    nvs_handle_t h;
    if (nvs_open("medos_cal", NVS_READWRITE, &h) != ESP_OK) return -1;
    esp_err_t rc = nvs_set_blob(h, "robot_v1", cal, sizeof(*cal));
    if (rc == ESP_OK) rc = nvs_commit(h);
    nvs_close(h);
    return (rc == ESP_OK) ? 0 : -1;
}

int robotics_cal_load(robotics_cal_t *cal) {
    if (!cal) return -1;
    nvs_handle_t h;
    if (nvs_open("medos_cal", NVS_READONLY, &h) != ESP_OK) return -1;
    size_t sz = sizeof(*cal);
    esp_err_t rc = nvs_get_blob(h, "robot_v1", cal, &sz);
    nvs_close(h);
    return (rc == ESP_OK && sz == sizeof(*cal)) ? 0 : -1;
}

#else

int robotics_encoder_init(int left_a, int left_b, int right_a, int right_b) {
    (void)left_a; (void)left_b; (void)right_a; (void)right_b;
    return -1;
}
int robotics_encoder_read_deltas(int32_t *d_left, int32_t *d_right) {
    (void)d_left; (void)d_right;
    return -1;
}
int robotics_mpu6050_init(int i2c_port, int sda_gpio, int scl_gpio, uint8_t addr) {
    (void)i2c_port; (void)sda_gpio; (void)scl_gpio; (void)addr;
    return -1;
}
int robotics_mpu6050_read(int i2c_port, uint8_t addr, const robotics_cal_t *cal, mpu6050_sample_t *out) {
    (void)i2c_port; (void)addr; (void)cal; (void)out;
    return -1;
}
int robotics_cal_save(const robotics_cal_t *cal) {
    (void)cal;
    return -1;
}
int robotics_cal_load(robotics_cal_t *cal) {
    (void)cal;
    return -1;
}

#endif
