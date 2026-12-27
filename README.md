# MedOS v6 — Three-Ring Embedded OS for ESP32

**MedOS v6** is a compact, full-stack embedded operating system for classic dual-core **ESP32** microcontrollers (2 × Xtensa LX6 @ 240 MHz, 320 KB DRAM, 4 MB flash). It pairs a lightweight three-ring kernel with two always-enabled scripting languages (**Medo DSL** and **Medo Max**), a self-hosted Web IDE, persistent SPIFFS storage, and **MedoMesh** multi-ESP32 clustering.

## Features

- **Three-Ring Architecture**:
  - **Ring 0 (Kernel)**: Memory/arena allocator, SPIFFS persistence, dual Wi-Fi (AP + STA), terminal, native loader, and `MedoMesh` cluster runtime (`components/ring0_kernel/`).
  - **Ring 1 (Built-in Drivers)**: Hardware abstraction & driver scripts for ESP32 GPIO, PWM, UART, I2C, SPI, L298N, Servo, Ultrasonic, RGB LED, I2C LCD, and Arduino Nano/Uno/Mega (`components/ring1_builtins/`).
  - **Ring 2 (Dual Scripting Engines)**: Both **Medo DSL** (`.medo`) and **Medo Max** (`.mmx`) are unconditionally compiled in, sharing the compact `medo_stdlib` pool.
- **Self-Hosted Web IDE & OTA**: Edit, run, and debug scripts wirelessly over Wi-Fi AP/STA; push firmware updates over OTA with API-key protection.
- **Linux-Like Serial/Web Terminal**: `ls`, `cat`, `nano`, `rm`, `mv`, `run`, `stop`, `clear`, `reboot`, `wifi`.
- **Compact Stdlib (Lazy-Allocated)**: Lists (`slist_*` / `list_*`), dictionaries, classes/objects, JSON encode/decode/get, URL encoding, and structured error helpers (`last_error`, `clear_error`, `throw_err`, `is_error`). On `ESP_PLATFORM`, pools (`~10.5 KB` max) stay **0 B static at boot** and allocate lazily via `calloc()`.
- **Zero-Allocation Builtin Lookup**: `medo_builtins_lookup()` searches a flash `const` table directly with no runtime heap table.

## MedoMesh — Multi-ESP32 Clustering

Connect multiple ESP32 boards over **ESP-NOW** (wireless, no router), framed **UART** (wired TX/RX/GND), or **both** (`"both"` hybrid mode). Each wire packet is fixed at ~92 bytes (well under ESP-NOW's 250-byte frame limit) with checksum validation and sequence deduplication.

### Node Roles
| Role string | Enum | Purpose |
| :--- | :--- | :--- |
| `"sys_ruler"` | `MESH_ROLE_SYSTEM_RULER` | Dedicated system node: OS shell, Web IDE, Wi-Fi bridge, scheduler, and light sensors |
| `"ruler"` | `MESH_ROLE_RULER` | Coordinator node that also runs user jobs |
| `"worker"` | `MESH_ROLE_WORKER` | Dedicated compute/heap worker reporting load stats (`MESH_MSG_STATS`) |
| `"peer"` | `MESH_ROLE_PEER` | Equal cooperative node |

### Mesh Builtins (Medo DSL & Medo Max)
| Builtin | Signature | Description |
| :--- | :--- | :--- |
| `mesh_init` | `mesh_init(role, node_id)` | Initialize node role (`"sys_ruler"`, `"ruler"`, `"worker"`, `"peer"`) and ID |
| `mesh_mode` | `mesh_mode(transport)` | Set link: `"espnow"`, `"uart"`, or `"both"` |
| `mesh_set` / `mesh_get` | `mesh_set(k, v [, dst])` / `mesh_get(k)` | Replicated KV variable sharing across cluster |
| `mesh_call` | `mesh_call(dst, fn [, arg])` | Invoke a registered remote function on node `dst` |
| `mesh_trigger` | `mesh_trigger(dst, event [, payload])` | Trigger an event callback on node `dst` |
| `mesh_peers` / `mesh_node_id` | `mesh_peers()` / `mesh_node_id()` | Connected peer count / local node ID |
| `mesh_ram_alloc` | `mesh_ram_alloc(dst, slot, bytes)` | Allocate a named lazy heap slot on worker `dst` (up to 4 slots × 16 KB) |
| `mesh_ram_write` | `mesh_ram_write(dst, slot, data)` | Write data chunk into a worker's remote RAM slot |
| `mesh_ram_read` | `mesh_ram_read(dst, slot)` | Request slot contents back from worker `dst` |
| `mesh_ram_free` | `mesh_ram_free(dst, slot)` | Free a remote RAM slot on worker `dst` |
| `mesh_job` | `mesh_job(dst, op [, payload])` | Submit a scatter-gather compute job to worker `dst` |
| `mesh_best_worker` | `mesh_best_worker()` | Return node ID of the least-loaded worker |

```medo
// Node 0: dedicated system + sensor ruler
mesh_init("sys_ruler", 0)
mesh_mode("both")

// Offload a frame tile and job to the least-loaded worker
w is mesh_best_worker()
mesh_ram_alloc(w, "tile0", 4096)
mesh_ram_write(w, "tile0", "row0_data")
mesh_job(w, "conv3x3", "tile0")
```

> **Note on Distributed AI Vision:** Classic ESP32 boards cannot form cache-coherent SMP RAM/CPU over Wi-Fi or UART. `MedoMesh` uses **tiled remote heap slots** + **scatter-gather jobs**, which works well for low-res grayscale/tinyML tiles (e.g., 32×32–96×96) and sensor-fusion pipelines rather than high-resolution real-time vision.

## Flash Partition Layout (`partitions.csv`)

| Partition | Offset | Size | Purpose |
| :--- | :--- | :--- | :--- |
| `nvs` | `0x9000` | 20 KB | Non-volatile Wi-Fi / config storage |
| `otadata` | `0xE000` | 8 KB | OTA boot slot metadata |
| `app0` | `0x10000` | 1.5 MB | Primary firmware image |
| `app1` | `0x190000` | 1.5 MB | OTA secondary firmware slot |
| `spiffs` | `0x310000` | 960 KB | Persistent scripts and user files |

## Build, Flash & Measure Size

### Requirements
- ESP32 (4 MB flash, 320 KB DRAM)
- **ESP-IDF v5.x**
- Modern web browser for the Web IDE

### Commands
```bash
git clone https://github.com/Medo968/MedOSv6.git
cd MedOSv6
idf.py set-target esp32
idf.py build
idf.py -p COMx flash monitor
```

On Windows PowerShell, inspect exact IRAM/DRAM/flash usage after a build:
```powershell
.\scripts\measure_size.ps1
```

## Tuning Highlights (`sdkconfig.defaults`)
- `CONFIG_LWIP_IPV6=n` — saves TCP/IP flash and RAM
- `CONFIG_BT_ENABLED=n` — frees Bluetooth memory on Wi-Fi-only builds
- `CONFIG_LOG_DEFAULT_LEVEL_WARN=y` — trims log string bloat
- `CONFIG_ESP_MAIN_TASK_STACK_SIZE=3584` — lean main task stack

## Further Reading
- [`arc.md`](arc.md) — Repository layout and component map
- [`docs/LEARN_MEDO.md`](docs/LEARN_MEDO.md) — Human tutorial for Medo DSL & Medo Max
- [`docs/MEDO_AI_SPEC.md`](docs/MEDO_AI_SPEC.md) — Concise language spec for AI models
