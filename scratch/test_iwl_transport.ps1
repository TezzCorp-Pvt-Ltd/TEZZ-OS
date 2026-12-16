param([string]$TezzC = "$PSScriptRoot/../../TEZZC/tezzc.exe")
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$fixture = Join-Path $root 'build/iwl-transport-test'
New-Item -ItemType Directory -Force -Path "$fixture/lib" | Out-Null
Copy-Item -LiteralPath "$root/lib/iwl_transport.tn","$root/lib/iwl_service.tn","$root/lib/iwl_scan.tn","$PSScriptRoot/transport/iwl_io.tn" -Destination "$fixture/lib" -Force
Copy-Item -LiteralPath "$PSScriptRoot/transport/test.tn","$PSScriptRoot/transport/service.tn" -Destination $fixture -Force
Set-Content -LiteralPath "$fixture/tezz.mod" -Encoding ASCII -Value @(
    'name = transporttest','version = 0.1.0','module_root = lib','dep.iwl_io = 0.1.0','dep.iwl_transport = 0.1.0','dep.iwl_service = 0.1.0','dep.iwl_scan = 0.1.0'
)
$compiler = (Resolve-Path -LiteralPath $TezzC).Path
Push-Location $fixture
try {
    foreach ($mode in '--bc','--native') {
        & $compiler run test.tn $mode
        if ($LASTEXITCODE) { throw "Intel transport test failed on $mode with $LASTEXITCODE" }
        & $compiler run service.tn $mode
        if ($LASTEXITCODE) { throw "Intel scan service test failed on $mode with $LASTEXITCODE" }
    }
} finally { Pop-Location }
