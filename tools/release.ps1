# Trusted signing workstation. Stage by default. No secrets in process arguments.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][long]$Sequence,
    [Parameter(Mandatory)][string]$PublicKey,
    [Parameter(Mandatory)][string]$PrivateKey,
    [string]$Notes,
    [switch]$PublishStable
)
$ErrorActionPreference = 'Stop'
$pub = (Resolve-Path -LiteralPath $PublicKey).Path
$key = (Resolve-Path -LiteralPath $PrivateKey).Path
$options = @()
if ($Notes) { $options = @('--notes', (Resolve-Path -LiteralPath $Notes).Path) }
$password = $env:TEZZ_SIGN_PASSWORD
if (!$password) { throw 'Provide TEZZ_SIGN_PASSWORD from your signing environment.' }
if ($Sequence -lt 1) { throw 'Sequence must be positive.' }
Remove-Item Env:TEZZ_SIGN_PASSWORD
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    $version = (Select-String '^version = (\d+\.\d+\.\d+)$' tezz.mod).Matches.Groups[1].Value
    $out = "build/releases/$Sequence"
    if (Test-Path -LiteralPath $out) { throw "Build directory already exists. Use a fresh sequence or inspect and archive the prior build." }
    & ./build.ps1 -UsbImage -OutputDir $out -UpdatePublicKey $pub -FactorySequence $Sequence
    $package = "$out/tezzos-$version-$Sequence.tezupd"
    $env:TEZZ_SIGN_PASSWORD = $password
    python tools/release.py sign "$out/tezz-kernal.elf" $key $pub $Sequence $version $package
    if ($LASTEXITCODE) { throw 'Signing failed.' }
    Remove-Item Env:TEZZ_SIGN_PASSWORD
    python tools/release.py verify $package $pub
    if ($LASTEXITCODE) { throw 'Verification failed.' }
    python tools/release.py publish $package $pub build/release-stage @options
    if ($LASTEXITCODE) { throw 'Staging failed.' }
    if ($PublishStable) {
        python tools/deploy_release.py $package $pub --publish-stable @options
        if ($LASTEXITCODE) { throw 'Remote publish or HTTPS check failed. Inspect live state before retry.' }
    }
} finally {
    $env:TEZZ_SIGN_PASSWORD = $password
    Pop-Location
}