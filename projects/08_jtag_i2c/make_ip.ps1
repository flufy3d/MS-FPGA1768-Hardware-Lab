# Create the IP variants of 08_jtag_i2c with ip-deploy and generate their
# synthesis files. Run only after changing a parameter below; the .ip files
# are committed.
#
#   . ..\..\scripts\env.ps1
#   .\make_ip.ps1
#
# ip\vjtag.ip           Virtual JTAG node (sld_virtual_jtag), 2-bit virtual IR
# ip\temp_sense.ip      Arria 10 die temperature sensor (as in project 06)
# ip\heater_clkctrl.ip  clock control block with enable (one per heater group)

[CmdletBinding()]
param()
$ErrorActionPreference = 'Continue'   # native tools write notes to stderr
. (Join-Path $PSScriptRoot '..\..\scripts\env.ps1') | Out-Null

$deploy = Join-Path $env:QUARTUS_ROOTDIR '..\qsys\bin\ip-deploy.exe'
$common = @('--family=Arria 10', '--part=10AXF40AA')

$ips = @(
    @{ name = 'vjtag'; component = 'altera_virtual_jtag'; params = @(
        'sld_ir_width=2', 'gui_use_auto_index=true') },
    @{ name = 'temp_sense'; component = 'altera_temp_sense'; params = @() },
    @{ name = 'heater_clkctrl'; component = 'altclkctrl'; params = @(
        'CLOCK_TYPE=1', 'NUMBER_OF_CLOCKS=1', 'GUI_USE_ENA=true', 'ENA_REGISTER_MODE=1') }
)

Push-Location $PSScriptRoot
try {
    New-Item -ItemType Directory -Force ip | Out-Null
    foreach ($ip in $ips) {
        $args = @("--component-name=$($ip.component)", "--output-name=$($ip.name)",
                  "--output-directory=ip") + $common
        foreach ($p in $ip.params) { $args += "--component-parameter=$p" }
        Write-Host "ip-deploy $($ip.name) ($($ip.component))"
        & $deploy @args
        if ($LASTEXITCODE -ne 0) { throw "ip-deploy failed for $($ip.name)" }
    }
    & quartus_ipgenerate jtag_i2c -c jtag_i2c --run_default_mode_op
    if ($LASTEXITCODE -ne 0) { throw "quartus_ipgenerate failed" }
} finally {
    Pop-Location
}
