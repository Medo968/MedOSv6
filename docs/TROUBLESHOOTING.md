# Troubleshooting Guide

## Build & ESP-IDF v5.3 Issues
- **`export.ps1` says `python.exe doesn't exist` or points to a missing `C:\Python314\python.exe`**:
  1. Open a fresh PowerShell window (or strip old `idf5.3_py3.14_env` entries from `$env:PATH`).
  2. Recreate the venv using your system Python 3.11 (not inside another venv like `.pymedo`):
     ```powershell
     $env:IDF_TOOLS_PATH = "C:\Users\medo\.espressif"
     & "C:\Users\medo\AppData\Local\Programs\Python\Python311\python.exe" "C:\Users\medo\.espressif\eim_gui\esp-idf\tools\idf_tools.py" install-python-env
     . "C:\Users\medo\.espressif\eim_gui\esp-idf\export.ps1"
     ```
- **Run `idf.py` in PowerShell**: Use `;` instead of `&&`, and `. ...\export.ps1` instead of `call ...\export.bat`:
  ```powershell
  cd D:\MedOSv6
  idf.py build; if ($LASTEXITCODE -eq 0) { idf.py size }
  ```
- **Missing header errors (`driver/gpio.h`, `esp_ota_ops.h`)**: Ensure `esp_driver_gpio` is in `PRIV_REQUIRES` for components using GPIO and `app_update` is in `PRIV_REQUIRES` for components using OTA APIs.

## Runtime & Memory Issues
- **Check live headroom**: Run `free`, `uptime`, `df`, and `sysinfo` in the serial/web terminal (or open `/desktop` on the device AP IP `192.168.4.1`).
- **Heap fragmentation / OOM**: Avoid creating and freeing large `mesh_ram_alloc` slots repeatedly inside tight loops. Prefer reusing named slots.
- **Unwanted OTA rollback**: `main.c` calls `esp_ota_mark_app_valid_cancel_rollback()` right after `medos_kernel_init()` succeeds so user script bugs do not roll back healthy firmware.

## Wi-Fi, Web IDE & MCP Issues
- **401 Unauthorized on `/api/*` or `/mcp`**: Include the header `X-API-Key: medos2024` (or your updated key).
- **`error: tool '<name>' is disabled` on `POST /mcp`**: Re-enable it in your script with `mcp_toggle("tool_name", true)`.
- **Slow or dropped Web IDE**: Keep `CONFIG_LWIP_MAX_SOCKETS=10` and `CONFIG_ESP_WIFI_AMPDU_TX_ENABLED=y` enabled in `sdkconfig.defaults`, and re-run `idf.py fullclean && idf.py build` after changing `sdkconfig.defaults`.
- **ESP-NOW packets dropped between ESP32s**: Call `mesh_set_psk("same_key")` on all nodes (or leave unset on all nodes—mismatched PSKs drop packets silently with `-2`).
