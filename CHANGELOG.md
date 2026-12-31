# Changelog

## v6.0.0 (2026-12)
### Added
- **MedoMesh v2** (`components/ring0_kernel/medo_mesh.h/.c`): `sys_ruler`, `ruler`, `worker`, and `peer` roles over ESP-NOW, framed UART, or hybrid `"both"` mode; dynamic role switching (`medo_mesh_set_role` / `mesh_set_role`).
- **Remote RAM & CPU offload**: 4 lazy-allocated worker RAM slots (up to 16 KB each), `mesh_best_worker()`, and built-in math kernels (`sum`, `avg`, `max`, `argmax`, `dot`, `conv3x3`).
- **Mesh reliability & security**: Optional PSK-keyed FNV-1a packet authentication (`mesh_set_psk`) and unicast ACK/retry queue (`MESH_MSG_ACK`, 250 ms timeout, 3 retries).
- **System resource telemetry** (`SYSCALL_SYS_INFO`): Exposes CPU MHz/cores, uptime, heap/DRAM/SRAM/PSRAM, SPIFFS storage, and flash chip size on `specs` and via terminal commands `free`, `uptime`, `df`, and `sysinfo`.
- **External RAM bridge** (`components/ring0_kernel/ext_ram.h/.c`): Auto-detects native SPI PSRAM and implements a framed SPI/UART protocol for FPGA-bridged DDR2/DDR3 memory.
- **Wi-Fi MCP server & toggleable tools** (`components/ring0_kernel/mcp_registry.h/.c`, `components/web_ide/mcp_server.h/.c`): JSON-RPC 2.0 on `POST /mcp` and manifest on `GET /api/mcp/tools`, 8 default-ON built-in tools (including `read_memory_usage` and `robot_stop`), custom dev-script tools (`mcp_tool`), and runtime toggles (`mcp_toggle`, `mcp_enabled`).
- **Web Desktop UI** (`GET /desktop`): 2.6 KB gzipped flash asset with floating Terminal, System Monitor, and MCP Tools windows.
- **OTA rollback & CI**: `esp_ota_mark_app_valid_cancel_rollback()` on boot, ESP-IDF v5.3 GitHub Actions workflow (`.github/workflows/ci.yml`), `LICENSE` (MIT), `examples/`, `docs/LIMITATIONS.md`, `docs/TROUBLESHOOTING.md`, `docs/API_REFERENCE.md`, and `tests/run_host_tests.ps1`.

### Fixed
- Resolved ESP-IDF v5.3 `-Werror=format-truncation` errors in `kernel.c` and `medo_mesh.c`.
- Added missing `esp_driver_gpio` (`ring2_medomax/CMakeLists.txt`) and `app_update` (`main/CMakeLists.txt`) dependencies.
- Fixed `args[6]` out-of-bounds read in `medomax_vm.c` (`pid_step` reading `args[6]`) by expanding to `args[8]` with bounds clamping.
- Hardened `main.c` boot path to confirm OTA after kernel init and log (instead of abort on) Web IDE startup errors.
