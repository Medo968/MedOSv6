/**
 * MedOS v6 — Lightweight Hobby/Edge Robotics Core (Ring 0)
 * Pure C, zero heap allocation, host-testable under -Wall -Wextra -Werror.
 */

#include "robotics_core.h"
#include <math.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "driver/gpio.h"
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static volatile bool     s_estopped        = false;
static volatile uint8_t  s_estop_flags     = ROBOT_FLAG_NONE;
static volatile uint32_t s_deadman_timeout = 1000u; /* default 1 s */
static volatile uint32_t s_last_feed_ms    = 0u;
static volatile bool     s_watchdog_armed  = false;

void robotics_safe_stop(void) {
#ifdef ESP_PLATFORM
    static const gpio_num_t motor_pins[] = {
        (gpio_num_t)ROBOT_PIN_IN1,
        (gpio_num_t)ROBOT_PIN_IN2,
        (gpio_num_t)ROBOT_PIN_IN3,
        (gpio_num_t)ROBOT_PIN_IN4,
        (gpio_num_t)ROBOT_PIN_ENA,
        (gpio_num_t)ROBOT_PIN_ENB,
    };
    for (size_t i = 0; i < sizeof(motor_pins) / sizeof(motor_pins[0]); i++) {
        gpio_set_level(motor_pins[i], 0);
        gpio_set_direction(motor_pins[i], GPIO_MODE_OUTPUT);
        gpio_set_level(motor_pins[i], 0);
    }
#endif
}

void robotics_estop(uint8_t flag) {
    s_estopped = true;
    s_estop_flags = (uint8_t)(s_estop_flags | (flag ? flag : ROBOT_FLAG_ESTOP));
    robotics_safe_stop();
}

void robotics_estop_clear(void) {
    s_estopped = false;
    s_estop_flags = ROBOT_FLAG_NONE;
    s_watchdog_armed = false;
}

bool robotics_is_estopped(void) {
    return s_estopped;
}

uint8_t robotics_estop_flags(void) {
    return s_estop_flags;
}

void robotics_deadman_set_timeout(uint32_t timeout_ms) {
    s_deadman_timeout = timeout_ms;
}

void robotics_feed_watchdog(uint32_t now_ms) {
    s_last_feed_ms = now_ms;
    s_watchdog_armed = true;
}

bool robotics_watchdog_check(uint32_t now_ms) {
    if (!s_watchdog_armed || s_deadman_timeout == 0u) return false;
    if ((uint32_t)(now_ms - s_last_feed_ms) > s_deadman_timeout) {
        robotics_estop(ROBOT_FLAG_DEADMAN);
        return true;
    }
    return false;
}

/* ─── PID controller ─── */
static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

void robotics_pid_init(robotics_pid_t *pid, float kp, float ki, float kd,
                       float out_min, float out_max, float d_alpha) {
    if (!pid) return;
    memset(pid, 0, sizeof(*pid));
    pid->kp = kp;
    pid->ki = ki;
    pid->kd = kd;
    pid->out_min = out_min;
    pid->out_max = out_max;
    pid->integ_min = out_min;
    pid->integ_max = out_max;
    pid->d_alpha = clampf(d_alpha, 0.0f, 1.0f);
}

void robotics_pid_reset(robotics_pid_t *pid) {
    if (!pid) return;
    pid->integral = 0.0f;
    pid->prev_error = 0.0f;
    pid->prev_deriv = 0.0f;
    pid->has_prev = false;
}

float robotics_pid_step(robotics_pid_t *pid, float setpoint, float meas, float dt_s) {
    if (!pid || dt_s <= 0.0f) return 0.0f;
    if (s_estopped) {
        robotics_pid_reset(pid);
        return 0.0f;
    }
    float err = setpoint - meas;

    /* Integral with anti-windup clamping */
    pid->integral = clampf(pid->integral + err * dt_s, pid->integ_min, pid->integ_max);

    /* Derivative with optional first-order low-pass filter */
    float deriv = 0.0f;
    if (pid->has_prev) {
        float raw_d = (err - pid->prev_error) / dt_s;
        deriv = pid->d_alpha * pid->prev_deriv + (1.0f - pid->d_alpha) * raw_d;
    }
    pid->prev_error = err;
    pid->prev_deriv = deriv;
    pid->has_prev = true;

    float out = pid->kp * err + pid->ki * pid->integral + pid->kd * deriv;
    return clampf(out, pid->out_min, pid->out_max);
}

/* ─── Jitter / deadline profiler ─── */
void robotics_jitter_init(robotics_jitter_t *j, uint32_t target_period_us) {
    if (!j) return;
    memset(j, 0, sizeof(*j));
    j->target_period_us = target_period_us;
    j->min_us = 0xFFFFFFFFu;
}

void robotics_jitter_record(robotics_jitter_t *j, uint32_t period_us) {
    if (!j) return;
    j->samples++;
    j->sum_us += period_us;
    if (period_us < j->min_us) j->min_us = period_us;
    if (period_us > j->max_us) j->max_us = period_us;
    if (j->target_period_us > 0u && period_us > j->target_period_us) {
        j->missed++;
    }
}

uint32_t robotics_jitter_avg_us(const robotics_jitter_t *j) {
    if (!j || j->samples == 0u) return 0u;
    return (uint32_t)(j->sum_us / j->samples);
}

/* ─── Complementary filter ─── */
void robotics_comp_init(robotics_comp_filter_t *f, float alpha) {
    if (!f) return;
    f->alpha = clampf(alpha, 0.0f, 1.0f);
    f->roll_deg = 0.0f;
    f->pitch_deg = 0.0f;
}

void robotics_comp_update(robotics_comp_filter_t *f,
                          float gx_dps, float gy_dps,
                          float ax_g, float ay_g, float az_g,
                          float dt_s) {
    if (!f || dt_s <= 0.0f) return;
    float accel_roll  = atan2f(ay_g, az_g) * (float)(180.0 / M_PI);
    float accel_pitch = atan2f(-ax_g, sqrtf(ay_g * ay_g + az_g * az_g)) * (float)(180.0 / M_PI);
    f->roll_deg  = f->alpha * (f->roll_deg  + gx_dps * dt_s) + (1.0f - f->alpha) * accel_roll;
    f->pitch_deg = f->alpha * (f->pitch_deg + gy_dps * dt_s) + (1.0f - f->alpha) * accel_pitch;
}

/* ─── 1D Kalman filter ─── */
void robotics_kalman1d_init(robotics_kalman1d_t *k, float x0, float p0, float q, float r) {
    if (!k) return;
    k->x = x0;
    k->p = p0 > 0.0f ? p0 : 1.0f;
    k->q = q  >= 0.0f ? q  : 0.01f;
    k->r = r  > 0.0f ? r  : 0.1f;
}

float robotics_kalman1d_update(robotics_kalman1d_t *k, float z) {
    if (!k) return z;
    /* Predict */
    k->p += k->q;
    /* Update */
    float gain = k->p / (k->p + k->r);
    k->x += gain * (z - k->x);
    k->p *= (1.0f - gain);
    return k->x;
}

/* ─── Calibration & differential-drive odometry ─── */
void robotics_cal_default(robotics_cal_t *cal) {
    if (!cal) return;
    memset(cal, 0, sizeof(*cal));
    cal->motor_deadband  = 0.08f;
    cal->ticks_per_meter = 1000.0f;
    cal->wheel_base_m    = 0.15f;
}

void robotics_odom_reset(robotics_odom_t *o) {
    if (!o) return;
    o->x_m = 0.0f;
    o->y_m = 0.0f;
    o->theta_rad = 0.0f;
}

void robotics_odom_update(robotics_odom_t *o, int32_t d_ticks_l, int32_t d_ticks_r,
                          const robotics_cal_t *cal) {
    if (!o || !cal || cal->ticks_per_meter <= 0.0f || cal->wheel_base_m <= 0.0f) return;
    float dl = (float)d_ticks_l / cal->ticks_per_meter;
    float dr = (float)d_ticks_r / cal->ticks_per_meter;
    float ds = 0.5f * (dl + dr);
    float dtheta = (dr - dl) / cal->wheel_base_m;
    float mid_theta = o->theta_rad + 0.5f * dtheta;
    o->x_m += ds * cosf(mid_theta);
    o->y_m += ds * sinf(mid_theta);
    o->theta_rad += dtheta;
}

/* ─── Compact ring-buffer blackbox ─── */
void robotics_bb_init(robotics_blackbox_t *bb) {
    if (!bb) return;
    memset(bb, 0, sizeof(*bb));
}

void robotics_bb_push(robotics_blackbox_t *bb, uint32_t ts_ms,
                      float setpoint, float meas, float output, uint8_t flags) {
    if (!bb) return;
    robotics_bb_entry_t *e = &bb->entries[bb->head];
    e->ts_ms = ts_ms;
    e->setpoint = setpoint;
    e->meas = meas;
    e->output = output;
    e->flags = flags;
    bb->head = (uint16_t)((bb->head + 1u) % ROBOT_BLACKBOX_CAP);
    if (bb->count < ROBOT_BLACKBOX_CAP) bb->count++;
}

const robotics_bb_entry_t *robotics_bb_get(const robotics_blackbox_t *bb, uint16_t idx) {
    if (!bb || idx >= bb->count) return NULL;
    uint16_t start = (bb->count < ROBOT_BLACKBOX_CAP)
                         ? 0u
                         : bb->head;
    return &bb->entries[(start + idx) % ROBOT_BLACKBOX_CAP];
}
