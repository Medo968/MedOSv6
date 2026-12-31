$ErrorActionPreference = "Stop"
$root = Split-Path -Parent $PSScriptRoot
$gcc = if (Get-Command x86_64-w64-mingw32-gcc -ErrorAction SilentlyContinue) {
    "x86_64-w64-mingw32-gcc"
} elseif (Test-Path "D:\llvm-mingw-20260616-ucrt-x86_64\bin\x86_64-w64-mingw32-gcc.exe") {
    "D:\llvm-mingw-20260616-ucrt-x86_64\bin\x86_64-w64-mingw32-gcc.exe"
} else {
    "gcc"
}

$tmp = Join-Path $env:TEMP "medosv6_host_tests"
New-Item -ItemType Directory -Force -Path $tmp | Out-Null

# Stub ESP-IDF headers needed only when kernel.h is included on host
Set-Content -Path "$tmp\esp_err.h" -Value "typedef int esp_err_t;`n#define ESP_OK 0"

# Test 1: mcp_registry
@'
#include <stdio.h>
#include <assert.h>
#include "mcp_registry.h"
int main(void) {
    mcp_reg_init();
    assert(mcp_reg_is_enabled("sys_info") == true);
    assert(mcp_reg_is_enabled("read_memory_usage") == true);
    assert(mcp_reg_is_enabled("pin_read") == true);
    assert(mcp_reg_is_enabled("exec_code") == false);
    assert(mcp_reg_is_enabled("pin_write") == false);
    assert(mcp_reg_is_enabled("robot_stop") == false);
    assert(mcp_reg_set_enabled("pin_write", true) == 0);
    assert(mcp_reg_is_enabled("pin_write") == true);
    assert(mcp_reg_set_enabled("read_memory_usage", false) == 0);
    assert(mcp_reg_is_enabled("read_memory_usage") == false);
    assert(mcp_reg_add("blink_led", "Blink GPIO 2", "pin_write(2, 1)") == 0);
    assert(mcp_reg_is_enabled("blink_led") == true);
    assert(mcp_reg_add("sys_info", "nope", "x") == -1);
    printf("PASS: mcp_registry\n");
    return 0;
}
'@ | Set-Content -Path "$tmp\test_mcp.c"

& $gcc -Wall -Wextra -Werror -I "$root\components\ring0_kernel" "$tmp\test_mcp.c" "$root\components\ring0_kernel\mcp_registry.c" -o "$tmp\test_mcp.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& "$tmp\test_mcp.exe"

# Test 2: medo_mesh v2 (math kernels, remote RAM, PSK auth, dynamic role)
@'
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "medo_mesh.h"
int main(void) {
    char out[64];
    assert(medo_mesh_init(MESH_ROLE_WORKER, 2) == 0);
    assert(medo_mesh_set_role(MESH_ROLE_SYSTEM_RULER) == 0);
    assert(medo_mesh_get_role() == MESH_ROLE_SYSTEM_RULER);
    assert(medo_mesh_set_role(MESH_ROLE_WORKER) == 0);
    assert(medo_mesh_job_exec_local("sum", "1,2,3,4", out, sizeof(out)) == 0);
    assert(strcmp(out, "10.000") == 0);
    assert(medo_mesh_job_exec_local("dot", "1,2,3|4,5,6", out, sizeof(out)) == 0);
    assert(strcmp(out, "32.000") == 0);
    assert(medo_mesh_job_exec_local("conv3x3", "0,0,0,0,10,0,0,0,0", out, sizeof(out)) == 0);
    assert(strcmp(out, "40.000") == 0);
    assert(medo_mesh_ram_alloc(2, "t0", 128) == 0);
    assert(medo_mesh_ram_write(2, "t0", "2,4,6") == 0);
    assert(medo_mesh_job_exec_local("avg", "t0", out, sizeof(out)) == 0);
    assert(strcmp(out, "4.000") == 0);
    assert(medo_mesh_ram_free(2, "t0") == 0);
    assert(medo_mesh_set_psk("k123") == 0);
    medo_mesh_pkt_t p; memset(&p, 0, sizeof(p));
    p.magic[0] = MEDO_MESH_MAGIC0; p.magic[1] = MEDO_MESH_MAGIC1;
    p.ver = MEDO_MESH_VERSION; p.type = MESH_MSG_VAR_SET; p.src_id = 1; p.dst_id = 2; p.seq = 1;
    strcpy(p.key, "x"); strcpy(p.val, "1"); p.checksum = medo_mesh_checksum(&p);
    assert(medo_mesh_handle_packet(&p, NULL) == -2);
    p.reserved = MEDO_MESH_FLAG_AUTH; p.auth_tag = medo_mesh_auth_tag(&p, "k123");
    p.checksum = medo_mesh_checksum(&p);
    assert(medo_mesh_handle_packet(&p, NULL) == 0);
    printf("PASS: medo_mesh\n");
    return 0;
}
'@ | Set-Content -Path "$tmp\test_mesh.c"

& $gcc -Wall -Wextra -Werror -I "$tmp" -I "$root\components\ring0_kernel" "$tmp\test_mesh.c" "$root\components\ring0_kernel\medo_mesh.c" -o "$tmp\test_mesh.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& "$tmp\test_mesh.exe"
Write-Host "ALL MEDOSV6 HOST TESTS PASSED!"
