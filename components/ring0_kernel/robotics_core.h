/**
 * MedOS v6 — Lightweight Hobby/Edge Robotics Core (Ring 0)
 * =========================================================
 * Pure, host-testable C primitives for classic ESP32 robots:
 *   - Safe motor stop (L298N pins 27, 26, 25, 33, 14, 12 LOW)
 *   - Software deadman / E-stop latch (NOT a substitute for external
 *     pull-downs or a hardware watchdog on a hung CPU)
 *   - Fixed-dt PID controller (anti-windup + derivative LPF)
 *   - Control-loop jitter / deadline profiler
 *   - Complementary filter (IMU roll/pitch) & 1D Kalman filter
 *   - Per-robot calibration & differential-drive odometry
 *   - Compact 16-entry circular blackbox for post-mortem debugging
 */

#ifndef MEDOS_ROBOTICS_CORE_H
#define MEDOS_ROBOTICS_CORE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Default L298N robot motor pins (matches MedOS v4/v6 hardware layout) */
#define ROBOT_PIN_IN1 27
#define ROBOT_PIN_IN2 26
#define ROBOT_PIN_IN3 25
#define ROBOT_PIN_IN4 33
#define ROBOT_PIN_ENA 14
#define ROBOT_PIN_ENB 12  /* strapping pin — keep LOW at boot */

/* E-stop / deadman status flags */
#define ROBOT_FLAG_NONE     0x00
#define ROBOT_FLAG_ESTOP    0x01
#define ROBOT_FLAG_DEADMAN  0x02
#define ROBOT_FLAG_OTA_STOP 0x04

/* ─── Safe stop & software deadman / E-stop ─── */
void robotics_safe_stop(void);
void robotics_estop(uint8_t flag);
void robotics_estop_clear(void);
bool robotics_is_estopped(void);
uint8_t robotics_estop_flags(void);
void robotics_deadman_set_timeout(uint32_t timeout_ms);
void robotics_feed_watchdog(uint32_t now_ms);
bool robotics_watchdog_check(uint32_t now_ms);

/* ─── PID controller (anti-windup + derivative low-pass filter) ─── */
typedef struct {
    float kp, ki, kd;
    float out_min, out_max;
    float integ_min, integ_max;
    float d_alpha;       /* 0..1 LPF coefficient for derivative term (0 = raw) */
    float integral;
    float prev_error;
    float prev_deriv;
    bool  has_prev;
} robotics_pid_t;

void  robotics_pid_init(robotics_pid_t *pid, float kp, float ki, float kd,
                        float out_min, float out_max, float d_alpha);
void  robotics_pid_reset(robotics_pid_t *pid);
float robotics_pid_step(robotics_pid_t *pid, float setpoint, float meas, float dt_s);

/* ─── Control-loop jitter / deadline profiler ─── */
typedef struct {
    uint32_t target_period_us;
    uint32_t samples;
    uint32_t missed;
    uint32_t min_us;
    uint32_t max_us;
    uint64_t sum_us;
} robotics_jitter_t;

void     robotics_jitter_init(robotics_jitter_t *j, uint32_t target_period_us);
void     robotics_jitter_record(robotics_jitter_t *j, uint32_t period_us);
uint32_t robotics_jitter_avg_us(const robotics_jitter_t *j);

/* ─── Complementary filter (IMU roll/pitch) ─── */
typedef struct {
    float alpha;     /* gyro weight, e.g. 0.98 */
    float roll_deg;
    float pitch_deg;
} robotics_comp_filter_t;

void robotics_comp_init(robotics_comp_filter_t *f, float alpha);
void robotics_comp_update(robotics_comp_filter_t *f,
                          float gx_dps, float gy_dps,
                          float ax_g, float ay_g, float az_g,
                          float dt_s);

/* ─── 1D scalar Kalman filter ─── */
typedef struct {
    float x; /* state estimate */
    float p; /* estimate covariance */
    float q; /* process noise */
    float r; /* measurement noise */
} robotics_kalman1d_t;

void  robotics_kalman1d_init(robotics_kalman1d_t *k, float x0, float p0, float q, float r);
float robotics_kalman1d_update(robotics_kalman1d_t *k, float z);

/* ─── Calibration & differential-drive odometry ─── */
typedef struct {
    float motor_deadband;  /* 0..1 fraction of max PWM */
    float ticks_per_meter; /* encoder counts per meter of wheel travel */
    float wheel_base_m;    /* distance between left & right wheel centers */
    float imu_gx_bias;
    float imu_gy_bias;
    float imu_gz_bias;
} robotics_cal_t;

typedef struct {
    float x_m;
    float y_m;
    float theta_rad;
} robotics_odom_t;

void robotics_cal_default(robotics_cal_t *cal);
void robotics_odom_reset(robotics_odom_t *o);
void robotics_odom_update(robotics_odom_t *o, int32_t d_ticks_l, int32_t d_ticks_r,
                          const robotics_cal_t *cal);

/* ─── Compact ring-buffer blackbox (16 entries) ─── */
#define ROBOT_BLACKBOX_CAP 16

typedef struct {
    uint32_t ts_ms;
    float    setpoint;
    float    meas;
    float    output;
    uint8_t  flags;
} robotics_bb_entry_t;

typedef struct {
    robotics_bb_entry_t entries[ROBOT_BLACKBOX_CAP];
    uint16_t head;
    uint16_t count;
} robotics_blackbox_t;

void robotics_bb_init(robotics_blackbox_t *bb);
void robotics_bb_push(robotics_blackbox_t *bb, uint32_t ts_ms,
                      float setpoint, float meas, float output, uint8_t flags);
const robotics_bb_entry_t *robotics_bb_get(const robotics_blackbox_t *bb, uint16_t idx);

#ifdef __cplusplus
}
#endif

#endif /* MEDOS_ROBOTICS_CORE_H */
