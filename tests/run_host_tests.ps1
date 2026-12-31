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

# Test 3: robotics_core (PID, E-stop/deadman, jitter profiler, IMU fusion, Kalman, odom, blackbox)
@'
#include <stdio.h>
#include <math.h>
#include <assert.h>
#include "robotics_core.h"
int main(void) {
    robotics_estop_clear();
    assert(!robotics_is_estopped());
    robotics_deadman_set_timeout(100);
    robotics_feed_watchdog(10);
    assert(!robotics_watchdog_check(50));
    assert(robotics_watchdog_check(120));
    assert(robotics_is_estopped());
    assert((robotics_estop_flags() & ROBOT_FLAG_DEADMAN) != 0);

    robotics_pid_t pid;
    robotics_pid_init(&pid, 2.0f, 0.5f, 0.1f, -10.0f, 10.0f, 0.2f);
    assert(robotics_pid_step(&pid, 5.0f, 0.0f, 0.01f) == 0.0f); /* zero while estopped */
    robotics_estop_clear();
    float out = robotics_pid_step(&pid, 5.0f, 0.0f, 0.01f);
    assert(out > 9.9f && out <= 10.0f);

    robotics_jitter_t j;
    robotics_jitter_init(&j, 5000);
    robotics_jitter_record(&j, 4800);
    robotics_jitter_record(&j, 5200);
    assert(j.samples == 2 && j.missed == 1 && j.min_us == 4800 && j.max_us == 5200);
    assert(robotics_jitter_avg_us(&j) == 5000);

    robotics_comp_filter_t cf;
    robotics_comp_init(&cf, 0.9f);
    robotics_comp_update(&cf, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.01f);
    assert(fabsf(cf.roll_deg) < 0.01f && fabsf(cf.pitch_deg) < 0.01f);

    robotics_kalman1d_t kf;
    robotics_kalman1d_init(&kf, 0.0f, 1.0f, 0.01f, 0.1f);
    float est = robotics_kalman1d_update(&kf, 10.0f);
    assert(est > 5.0f && est < 10.0f);

    robotics_cal_t cal;
    robotics_odom_t odom;
    robotics_cal_default(&cal);
    robotics_odom_reset(&odom);
    robotics_odom_update(&odom, 1000, 1000, &cal);
    assert(fabsf(odom.x_m - 1.0f) < 0.001f && fabsf(odom.y_m) < 0.001f);

    robotics_blackbox_t bb;
    robotics_bb_init(&bb);
    for (uint32_t i = 0; i < 20; i++) {
        robotics_bb_push(&bb, i, 1.0f, 0.5f, 0.25f, 0);
    }
    assert(bb.count == ROBOT_BLACKBOX_CAP);
    assert(robotics_bb_get(&bb, 0)->ts_ms == 4);
    assert(robotics_bb_get(&bb, ROBOT_BLACKBOX_CAP - 1)->ts_ms == 19);

    printf("PASS: robotics_core\n");
    return 0;
}
'@ | Set-Content -Path "$tmp\test_robotics.c"

& $gcc -Wall -Wextra -Werror -I "$root\components\ring0_kernel" "$tmp\test_robotics.c" "$root\components\ring0_kernel\robotics_core.c" -lm -o "$tmp\test_robotics.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& "$tmp\test_robotics.exe"

# Test 4: mpu6050_parse_raw (pure C burst parser + bias subtraction)
@'
#include <stdio.h>
#include <math.h>
#include <assert.h>
#include "robotics_hw.h"
int main(void) {
    /* az = 16384 (1.0g), temp = 0 (36.53C), gz = 131 (1.0 dps) */
    uint8_t raw[14] = { 0,0, 0,0, 0x40,0x00, 0,0, 0,0, 0,0, 0x00,0x83 };
    robotics_cal_t cal; robotics_cal_default(&cal);
    cal.imu_gz_bias = 0.25f;
    mpu6050_sample_t s;
    mpu6050_parse_raw(raw, &cal, &s);
    assert(fabsf(s.az_g - 1.0f) < 0.001f);
    assert(fabsf(s.temp_c - 36.53f) < 0.01f);
    assert(fabsf(s.gz_dps - 0.75f) < 0.001f);
    printf("PASS: robotics_hw (mpu6050_parse_raw)\n");
    return 0;
}
'@ | Set-Content -Path "$tmp\test_hw.c"

& $gcc -Wall -Wextra -Werror -I "$root\components\ring0_kernel" "$tmp\test_hw.c" "$root\components\ring0_kernel\robotics_core.c" "$root\components\ring0_kernel\robotics_hw.c" -lm -o "$tmp\test_hw.exe"
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
& "$tmp\test_hw.exe"
Write-Host "ALL MEDOSV6 HOST TESTS PASSED!"
