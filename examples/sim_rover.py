#!/usr/bin/env python3
"""
MedOS v6 — Host-side 2D Unicycle / Differential-Drive Simulator
Tunes PID (kp, ki, kd), ticks_per_meter, and wheel_base_m without hardware.
Zero external dependencies (stdlib only).
"""

import math


def clamp(v, lo, hi):
    return max(lo, min(hi, v))


class PID:
    def __init__(self, kp, ki, kd, out_min=-1.0, out_max=1.0):
        self.kp, self.ki, self.kd = kp, ki, kd
        self.out_min, self.out_max = out_min, out_max
        self.integral = 0.0
        self.prev_err = None

    def step(self, setpoint, meas, dt):
        err = setpoint - meas
        self.integral = clamp(self.integral + err * dt, self.out_min, self.out_max)
        deriv = 0.0 if self.prev_err is None else (err - self.prev_err) / dt
        self.prev_err = err
        return clamp(self.kp * err + self.ki * self.integral + self.kd * deriv, self.out_min, self.out_max)


def simulate(target_speed_mps=0.4, duration_s=4.0, dt=0.01,
             wheel_base_m=0.15, ticks_per_meter=1000.0):
    x = y = theta = 0.0
    v_l = v_r = 0.0
    pid_l = PID(2.0, 4.0, 0.05)
    pid_r = PID(2.0, 4.0, 0.05)
    steps = int(duration_s / dt)
    for i in range(steps):
        u_l = pid_l.step(target_speed_mps, v_l, dt)
        u_r = pid_r.step(target_speed_mps * 1.05, v_r, dt)  # gentle left curve
        # Simple first-order motor plant (tau = 0.12 s, max speed = 0.8 m/s)
        v_l += (u_l * 0.8 - v_l) * (dt / 0.12)
        v_r += (u_r * 0.8 - v_r) * (dt / 0.12)
        # Quantize to simulated PCNT encoder ticks
        d_ticks_l = round(v_l * dt * ticks_per_meter)
        d_ticks_r = round(v_r * dt * ticks_per_meter)
        dl = d_ticks_l / ticks_per_meter
        dr = d_ticks_r / ticks_per_meter
        ds = 0.5 * (dl + dr)
        dtheta = (dr - dl) / wheel_base_m
        mid = theta + 0.5 * dtheta
        x += ds * math.cos(mid)
        y += ds * math.sin(mid)
        theta += dtheta
        if i % 50 == 0 or i == steps - 1:
            print(f"t={i*dt:4.2f}s  x={x:+.3f}m  y={y:+.3f}m  yaw={math.degrees(theta):+6.2f}deg  vl={v_l:.2f}  vr={v_r:.2f}")


if __name__ == "__main__":
    simulate()
