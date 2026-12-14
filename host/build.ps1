# Windows build of the fpga1768 host tool with gcc (MSYS2 UCRT64 or
# any MinGW-w64 gcc on PATH; set $env:CC to override).
#
#   .\build.ps1        ->  build\fpga1768.exe
#
# The Windows PCIe backend talks to the KMDF test driver in
# projects/02_pcie_pio/driver; install that driver first. The JTAG transport
# (--jtag) loads ftd2xx.dll (FTDI D2XX driver) at run time.

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'
$cc = if ($env:CC) { $env:CC } else { 'gcc' }
if (-not (Get-Command $cc -ErrorAction SilentlyContinue)) {
    throw "$cc not found on PATH. Install MSYS2 (ucrt64 gcc) or set `$env:CC."
}

$out = Join-Path $PSScriptRoot 'build'
New-Item -ItemType Directory -Force -Path $out | Out-Null
$exe = Join-Path $out 'fpga1768.exe'

# Put the compiler's own directory first on PATH for this call. On the lab
# host, DLLs from other tools earlier on PATH (Anaconda, Quartus) made cc1.exe
# exit with code 1 and no message.
$oldPath = $env:Path
$env:Path = (Split-Path (Get-Command $cc).Source) + ';' + $env:Path

Push-Location $PSScriptRoot
try {
    # Core, capability modules, Windows backend. Keep in sync with Makefile.
    $src = @('fpga1768.c', 'core.c', 'profile.c',
             'cap_temp.c', 'cap_pr.c', 'cap_persona.c', 'cap_ddr.c', 'cap_flash.c', 'cap_i2c.c', 'cap_retimer.c',
             'cap_dma.c', 'cap_heater.c',
             'sha256.c', 'bar.c', 'bar_windows.c', 'bar_jtag.c')
    & $cc -O2 -Wall -Wextra -std=c99 -static -o $exe @src -lsetupapi -ladvapi32
    if ($LASTEXITCODE -ne 0) { throw "$cc failed with exit code $LASTEXITCODE" }
} finally {
    Pop-Location
    $env:Path = $oldPath
}
Write-Host "Built $exe" -ForegroundColor Green
