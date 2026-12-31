# MedOS v6 — Hobby & Edge Robotics Guide

MedOS v6 is positioned as a **lightweight edge/hobby robotics and AI-MCP OS for classic ESP32** (`320 KB DRAM`, `4 MB flash`, dual Xtensa LX6 @ 240 MHz). It is **not** an industrial, safety-certified, or hard real-time controller (use QNX, Linux `PREEMPT_RT`, or a dedicated STM32H7/ESP32-P4/SBC for that class of robot).

## What `robotics_core` Provides (`components/ring0_kernel/robotics_core.h`)

Pure C, zero heap allocation, host-testable:
- **Boot-time safe stop (`robotics_safe_stop`)**: drives L298N pins (`27, 26, 25, 33, 14, 12`) LOW as the very first step in `app_main()` and before `esp_ota_begin()` starts an OTA write.
- **Software deadman / E-stop latch**: `robotics_feed_watchdog()`, `robotics_watchdog_check()`, `robotics_estop()`, `robotics_estop_clear()`.
- **Fixed-dt PID controller**: anti-windup clamping and first-order derivative low-pass filter (`robotics_pid_init`, `robotics_pid_step`).
- **Control-loop jitter profiler**: tracks `min_us`, `max_us`, `avg_us`, and `missed` deadlines (`robotics_jitter_init`, `robotics_jitter_record`).
- **Sensor fusion**: complementary filter (`robotics_comp_*`) for IMU roll/pitch and 1D scalar Kalman filter (`robotics_kalman1d_*`).
- **Calibration & differential-drive odometry**: `robotics_cal_t`, `robotics_odom_update()`.
- **Compact ring-buffer blackbox**: 16-entry circular buffer (`robotics_blackbox_t`) for post-mortem inspection.

## Timing Contract & Determinism Limits

- **Core 1 pinning is best-effort.** ESP-IDF still shares the flash cache between cores; Wi-Fi activity on Core 0 can introduce multi-hundred-microsecond spikes on Core 1.
- **Flash writes stall both cores.** OTA updates, SPIFFS writes, and NVS commits pause execution on both cores. MedOS v6 calls `robotics_estop(ROBOT_FLAG_OTA_STOP)` before `esp_ota_begin()` so motors stop before flash erase/write begins.
- **MCP is supervisory, not closed-loop.** Wi-Fi HTTP RTT is typically **10–50 ms**. Use MCP for teleop, tool calls, and LLM supervision — never to close a fast motor control loop.
- **Target hobby budget**: run C PID loops at 50–200 Hz (disable Wi-Fi during sensitive motion if you need lower jitter); keep Medo DSL / Medo Max for high-level behavior and mission logic.

## Safety Limits (Read Before Powering Motors)

- **A software watchdog cannot save a hung CPU.** If the ESP32 hard-faults or enters a boot loop, GPIO outputs can hold their last state. Always add **external pull-down resistors** (e.g. 10 kΩ) on L298N `ENA/ENB/IN1–IN4`, and use a hardware E-stop switch or external power cutoff for anything that can cause injury or damage.
- **Strapping pin**: `GPIO 12` (`ENB`) is an ESP32 boot strapping pin — keep it LOW at boot.
- **Battery/brownout**: motor stalls on a shared power rail trigger brownout resets; power logic and motors from separate rails or a bulk capacitor.

## Peripheral & Ecosystem Reality Notes

- **Encoders / IMU**: classic ESP32 includes a hardware **PCNT** peripheral for quadrature encoders; pair it with an I2C IMU (e.g., MPU6050/BNO055) to feed `robotics_odom_update()` and `robotics_comp_update()`.
- **TWAI (CAN 2.0B)**: classic ESP32 has a built-in TWAI controller, but requires an external **CAN transceiver** (e.g., SN65HVD230) on the PCB/breadboard.
- **PCA9685**: 50 Hz-class I2C PWM — ideal for hobby servos, not BLDC/FOC motor commutation.
- **ROS 2 / micro-ROS**: micro-ROS *can* fit on ESP32 depending on transport/profile; MedOS v6 favors a simple JSON/serial host bridge by default for lower integration complexity, not because DDS is strictly impossible.
