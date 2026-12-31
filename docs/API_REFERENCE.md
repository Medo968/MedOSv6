# MedOS v6 API Reference

## 1. System Info (`use specs` & `SYSCALL_SYS_INFO = 0x11`)
| Field | Meaning |
| :--- | :--- |
| `cpu_mhz`, `cores`, `uptime_ms` | CPU clock (MHz), core count, uptime (ms) |
| `ram_used`, `ram_free`, `ram_total`, `ram_min_free`, `ram_largest_block` | Heap usage, low-water mark, largest contiguous block |
| `dram_used`, `dram_free`, `dram_total` | Internal 8-bit DRAM |
| `sram_used`, `sram_free`, `sram_total` | Internal SRAM (`MALLOC_CAP_INTERNAL`) |
| `psram_free`, `psram_total` | Native SPI PSRAM (`0` if absent) |
| `storage_used`, `storage_free`, `storage_total` | SPIFFS filesystem bytes |
| `flash_size` | Total flash chip size in bytes |

## 2. Terminal Commands
`ls`, `cat <file>`, `nano <file>`, `rm <file>`, `mv <old> <new>`, `run <file>`, `stop`, `clear`, `reboot`, `wifi [ssid pass]`, **`free`**, **`uptime`**, **`df`**, **`sysinfo`**.

## 3. MedoMesh v2 Builtins (Medo DSL & Medo Max)
- `mesh_init(role, node_id)` — `role`: `"sys_ruler"`, `"ruler"`, `"worker"`, `"peer"`
- `mesh_set_role(role)` — dynamically switch role at runtime
- `mesh_mode(transport)` — `"espnow"`, `"uart"`, or `"both"`
- `mesh_set_psk(psk)` — optional keyed FNV-1a packet auth (`""` disables)
- `mesh_set(key, val [, dst])` / `mesh_get(key)` — replicated KV store
- `mesh_call(dst, fn [, arg])` — remote function call
- `mesh_trigger(dst, event [, payload])` — cross-ESP event trigger
- `mesh_peers()` / `mesh_node_id()` / `mesh_best_worker()`
- `mesh_ram_alloc(dst, slot, bytes)` / `mesh_ram_write(dst, slot, data)` / `mesh_ram_read(dst, slot)` / `mesh_ram_free(dst, slot)` (up to 4 slots × 16 KB)
- `mesh_job(dst, op, payload)` — built-in worker ops: `sum`, `avg`, `max`, `argmax`, `dot`, `conv3x3` (`dst = 0` selects least-loaded worker)

## 4. External RAM / FPGA DDR2 & DDR3 Bridge
Protocol: `[0xDD][cmd][addr_be32][len_be16][payload...][xor_cs]` (`0x01 INFO`, `0x02 WRITE`, `0x03 READ`, max `256` B/transfer).
- `ext_ram_init(mode [, port_or_cs])` — `"psram"`, `"fpga_spi"`, or `"fpga_uart"`
- `ext_ram_info()` — returns `"<mode>:<total_bytes>"`
- `ext_ram_write(addr, data)` / `ext_ram_read(addr, len)`

## 5. Wi-Fi MCP Server & Web Desktop
- `GET /` — Web IDE (gzipped flash asset)
- `GET /desktop` — Web Desktop UI (2.6 KB gzipped flash asset)
- `GET /api/mcp/tools` — JSON list of currently **enabled** MCP tools (`X-API-Key` required)
- `POST /mcp` — JSON-RPC 2.0 (`initialize`, `tools/list`, `tools/call`; `X-API-Key` required)
- Built-in default-ON tools: `sys_info`, `read_memory_usage`, `exec_code`, `pin_write`, `pin_read`, `robot_stop`, `mesh_trigger`, `mesh_job`
- Script builtins: `mcp_tool(name, desc, code)`, `mcp_toggle(name, enabled)`, `mcp_enabled(name)`
