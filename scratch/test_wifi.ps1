# Isolate the hardware boundary. Test the exact production state machine.
param([string]$TezzC = "$PSScriptRoot/../../TEZZC/tezzc.exe")
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$fixture = Join-Path $root 'build/wifi-test'
New-Item -ItemType Directory -Force -Path "$fixture/lib" | Out-Null
Copy-Item -LiteralPath "$root/lib/iwl8265.tn","$root/lib/iwl_boot.tn","$PSScriptRoot/wifi/iwl_io.tn" -Destination "$fixture/lib" -Force
Copy-Item -LiteralPath "$PSScriptRoot/wifi/test.tn" -Destination $fixture -Force
Set-Content -LiteralPath "$fixture/tezz.mod" -Encoding ASCII -Value @(
    'name = wifitest','version = 0.1.0','module_root = lib','dep.iwl8265 = 0.1.0','dep.iwl_io = 0.1.0','dep.iwl_boot = 0.1.0'
)
$compiler = (Resolve-Path -LiteralPath $TezzC).Path
Push-Location $fixture
try {
    foreach ($mode in '--bc','--native') {
        & $compiler run test.tn $mode
        if ($LASTEXITCODE) { throw "Wi-Fi test failed on $mode with $LASTEXITCODE" }
    }
} finally { Pop-Location }
