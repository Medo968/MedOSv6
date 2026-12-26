# MedOS v4 – A Three‑Ring OS for ESP32

**MedOS** is a full‑stack embedded operating system built for the ESP32. It combines a lightweight kernel, two scripting languages (Medo DSL and Medo Max), a rich hardware abstraction layer, and a self‑hosted web IDE – all in one firmware image.

## 🚀 Features

- **Three‑Ring Architecture**: Kernel (Ring 0), built‑in drivers (Ring 1), user scripts (Ring 2)
- **Two Scripting Languages**:
  - **Medo DSL** (`.medo`) – lightweight, C‑like syntax, no GC
  - **Medo Max** (`.mmx`) – Python‑style syntax, no GC, arena‑based memory
- **Web IDE**: Accessible via WiFi AP; edit, run, and debug scripts wirelessly
- **Hardware Drivers** (Ring 1): ESP32 GPIO, PWM, UART, I2C, SPI; L298N, Servo, Ultrasonic, RGB LED, I2C LCD, Arduino Nano/Uno/Mega
- **Dual WiFi Mode**: AP (for direct connection) + STA (connect to your router)
- **Terminal**: Linux‑like commands: `ls`, `cat`, `nano`, `rm`, `mv`, `run`, `stop`, `clear`, `reboot`, `wifi`
- **OTA Updates**: Upload new firmware via the web interface
- **Authentication**: API‑key protection for all endpoints
- **Persistent Storage**: SPIFFS filesystem mounted at `/`

## 📦 Requirements

- **Hardware**: ESP32 (4MB flash recommended)
- **Software**: ESP‑IDF v5.x (with Python environment)
- **Browser**: Modern browser (Chrome, Firefox, Edge, Safari)

## 🔧 Build & Flash

### 1. Install ESP‑IDF

Follow the official guide: https://docs.espressif.com/projects/esp-idf/en/latest/get-started/

### 2. Clone the repository

```bash
git clone <your-repo> MedOS_v4
cd MedOS_v4