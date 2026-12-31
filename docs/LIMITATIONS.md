# Limitations, Architecture Reality & Known Issues

Be aware of these constraints before deploying **MedOS v6** in a real project:

## 1. Architecture & Real-Time Limits
- **"Three-Ring" is logical modularity, not hardware protection.** The classic ESP32 (Xtensa LX6) has **no MMU** and no hardware privilege rings isolating Ring 0 from Ring 2 scripts or the 12 KB native module loader. A buggy script or native blob can crash the entire device.
- **Interpreted runtime jitter.** **Medo DSL** is a tree-walking AST interpreter and **Medo Max** is a bytecode VM with a 2 KB JIT buffer. With Wi-Fi and FreeRTOS tasks sharing the CPU, they are fine for desk gadgets, sensors, and slow actuators—**not** for hard real-time biped/humanoid balance loops requiring deterministic 500 Hz–1 kHz jitter-free control.
- **No built-in robotics stack.** Current Ring 1 drivers cover GPIO, PWM, UART, I2C, SPI, L298N, servo, ultrasonic, and LCD. There is no IMU fusion, CAN bus, Dynamixel/Feetech serial servo driver, PCA9685, kinematics, or ROS/micro-ROS bridge.

## 2. Memory & Flash Envelope
- Classic ESP32 provides **320 KB DRAM** and **4 MB flash** (`1.5 MB` per OTA app slot).
- Both **Medo DSL** and **Medo Max** are compiled in unconditionally; measured `MedOS_v6.bin` is **893.8 KB** (`42%` OTA slot free) with **141.4 KB** static DRAM free before Wi-Fi/TCP/tasks allocate at boot.
- `medo_stdlib` pools are capped at ~10.5 KB (lazy `calloc()` on first use, so 0 B static at boot). Repeated dynamic alloc/free in long-running scripts can still fragment the heap.
- External DDR2/DDR3 cannot be wired directly to ESP32 GPIOs; `ext_ram` requires an **FPGA bridge** over SPI or UART (good for paged data storage, not for a 540p+ local framebuffer).

## 3. Networking, Security & Mesh
- **LAN/AP use only by default.** Default `CONFIG_ESP_OTA_ALLOW_HTTP=y` allows plaintext OTA on local networks without TLS certificates. Do not expose port 80 directly to the internet.
- **Default AP password is weak (`12345678`).** Change it in `wifi_sta_ap.c` before deploying outside a lab bench.
- **Default Web IDE / MCP API key (`medos2024`).** Change `API_KEY` / `MCP_API_KEY` before field use.
- **MedoMesh ESP-NOW is lossy.** Unicast control messages support ACK/retry (`MESH_MSG_ACK`), but wireless links still drop packets. Do not use wireless mesh for synchronized high-rate joint control.
- **Optional PSK auth uses keyed FNV-1a**, which is lightweight integrity protection against casual spoofing—not cryptographic encryption like AES-GCM/HMAC-SHA256.

## 4. Power Management
- Power saving / deep sleep / light sleep scheduling is not enabled by default because AP+STA Wi-Fi and the Web IDE stay active. For battery builds, explicitly disable unused radios or put worker nodes into sleep between jobs.

## 5. Maturity
- MedOS v6 is an early-stage, single-developer project without broad community testing. Run your own soak tests and hardware watchdog checks before relying on it for unattended hardware.
