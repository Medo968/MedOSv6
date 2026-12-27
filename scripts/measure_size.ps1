# MedOS v6 Size & RAM Measurement Script
# Run inside an ESP-IDF PowerShell prompt after installing ESP-IDF.

$ErrorActionPreference = "Stop"
Set-Location "D:\MedOSv6"

Write-Host "=== Building MedOS v6 ==="
idf.py build
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "`n=== Overall Firmware Size ==="
idf.py size

Write-Host "`n=== Per-Component Breakdown (ring0_kernel, ring2_medo, ring2_medomax, web_ide) ==="
idf.py size-components
