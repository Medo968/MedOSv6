# MedOS v6 Architecture & Layout

```text
MedOSv6/
├── CMakeLists.txt
├── partitions.csv                # nvs (20K), otadata (8K), app0/app1 (1.5M each), spiffs (960K)
├── sdkconfig.defaults            # Tuned for classic ESP32 (no IPv6/BT, WARN log level)
├── README.md
├── arc.md
├── docs/
│   ├── LEARN_MEDO.md             # Human guide for Medo DSL & Medo Max
│   └── MEDO_AI_SPEC.md           # Machine-readable language spec for AI tools
├── scripts/
│   └── measure_size.ps1          # Reports IRAM/DRAM/flash usage via idf.py size
├── main/
│   ├── CMakeLists.txt
│   └── main.c                    # Boot sequence, Ring 0/1/2 init, Web IDE launch
└── components/
    ├── ring0_kernel/             # Ring 0: OS Kernel, Networking & Cluster Runtime
    │   ├── CMakeLists.txt
    │   ├── kernel.h / kernel.c   # Allocator, SPIFFS, system primitives
    │   ├── wifi_sta_ap.h / .c    # Dual AP + STA Wi-Fi management
    │   ├── terminal.h / .c       # Serial & web shell commands
    │   ├── native_loader.h / .c  # Dynamic native module loader (12 KB max buffer)
    │   └── medo_mesh.h / .c      # Multi-ESP32 mesh (sys_ruler, remote RAM, CPU jobs)
    ├── ring1_builtins/           # Ring 1: Built-in Hardware Drivers
    │   ├── CMakeLists.txt
    │   ├── builtins.h / .c
    │   ├── ring1_loader.c
    │   └── drivers/
    │       ├── esp32.medo
    │       ├── arduino_nano.medo
    │       ├── l298n.medo
    │       ├── ultrasonic.medo
    │       ├── rgb_led.medo
    │       ├── i2c_lcd.medo
    │       └── servo.medo
    ├── ring2_medo/               # Ring 2: Medo DSL (.medo) Interpreter + Stdlib
    │   ├── CMakeLists.txt
    │   ├── medo_interpreter.h / .c
    │   ├── medo_lexer.h / .c
    │   ├── medo_parser.h / .c
    │   ├── medo_eval.h / .c
    │   ├── medo_builtins.h / .c  # Flash const table + zero-alloc lookup
    │   ├── medo_hw_libs.h / .c
    │   ├── medo_stdlib.h / .c    # Lazy calloc() lists/maps/objects/JSON/errors
    │   ├── medo_ast_load.h / .c
    │   ├── medo_ast_wire.h
    │   └── medo_types.h / .c
    ├── ring2_medomax/            # Ring 2: Medo Max (.mmx) Bytecode VM + JIT
    │   ├── CMakeLists.txt
    │   ├── medomax_interpreter.h / .c
    │   ├── medomax_lexer.h / .c
    │   ├── medomax_parser.h / .c
    │   ├── medomax_codegen.h / .c
    │   ├── medomax_eval.h / .c
    │   ├── medomax_vm.h / .c     # Register/stack VM with unboxed int32 fast path
    │   ├── medomax_jit.h / .c    # 2 KB JIT buffer
    │   └── medomax_types.h / .c
    └── web_ide/                  # Self-hosted gzipped Web IDE & compiler assets
        ├── CMakeLists.txt
        ├── web_ide.h / .c
        ├── web_ide_html.h        # ~6.7 KB gzipped
        └── web_ide_compiler.h    # ~5.6 KB gzipped
```

## Runtime Data Flow
1. **Boot (`main.c`)** initializes Ring 0 (`kernel`, `wifi_sta_ap`, `medo_mesh`, SPIFFS), mounts Ring 1 drivers, and starts the Web IDE.
2. **Script Execution** runs either in **Medo DSL** (AST interpreter + zero-alloc flash builtin table) or **Medo Max** (bytecode VM with numeric fast path). Both engines stay enabled and share `medo_stdlib`'s lazy-allocated pools.
3. **Cluster Mode (`medo_mesh`)** lets Node 0 run as `"sys_ruler"` (OS, Web IDE, sensors) while `"worker"` nodes expose lazy remote RAM slots (`MEDO_MESH_MAX_RAM_SLOTS` = 4, up to 16 KB each) and execute scatter-gather compute jobs over ESP-NOW, framed UART, or both.
