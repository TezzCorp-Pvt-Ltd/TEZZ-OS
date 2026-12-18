# Local development channel only. The password is protected for this Windows user.
[CmdletBinding()]
param([string]$OutputDir="build/preview037", [long]$FactorySequence=45, [switch]$PackageOnly)
$ErrorActionPreference = 'Stop'
$dir = Join-Path $env:LOCALAPPDATA "TEZZOS\preview-signing"
$key = Join-Path $dir 'preview.pem'
$pub = Join-Path $dir 'preview.pub.pem'
$vault = Join-Path $dir 'password.dpapi'
$previous = $env:TEZZ_SIGN_PASSWORD
Push-Location (Split-Path -Parent $PSScriptRoot)
try {
    if (!(Test-Path -LiteralPath $vault)) {
        if ((Test-Path $key) -or (Test-Path $pub)) { throw "Existing key has no DPAPI file. Restore the original password file." }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        $bytes = New-Object byte[] 32
        $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
        try { $rng.GetBytes($bytes) } finally { $rng.Dispose() }
        $password = ConvertTo-SecureString ([Convert]::ToBase64String($bytes)) -AsPlainText -Force
        ConvertFrom-SecureString $password | Out-File -LiteralPath $vault -NoClobber -Encoding ascii
    }
    if (!(Test-Path $key)) {
        $password = Get-Content -LiteralPath $vault | ConvertTo-SecureString
        $env:TEZZ_SIGN_PASSWORD = [Net.NetworkCredential]::new('', $password).Password
        python tools/release.py keygen $key
        if ($LASTEXITCODE) { throw "Preview key generation failed" }
    }
    Remove-Item Env:TEZZ_SIGN_PASSWORD -ErrorAction SilentlyContinue
    if (!$PackageOnly) {
        & ./build.ps1 -OutputDir $OutputDir -UsbImage -Iso -UpdatePublicKey $pub -FactorySequence $FactorySequence
    }
    $version = (Select-String '^version = (\d+\.\d+\.\d+)$' tezz.mod).Matches.Groups[1].Value
    $package = "$OutputDir/tezzos-preview-$version-$FactorySequence.tezupd"
    $elf = "$OutputDir/tezz-kernal.elf"
    if (Test-Path -LiteralPath $package) {
        python tools/release.py verify $package $pub
        if ($LASTEXITCODE) { throw 'Existing package failed verification.' }
        python -c "from pathlib import Path;import sys;sys.exit(Path(sys.argv[1]).read_bytes()[512:]!=Path(sys.argv[2]).read_bytes())" $package $elf
        if ($LASTEXITCODE) { throw 'This preview sequence was already used. Choose a new -FactorySequence.' }
    } else {
        $password = Get-Content -LiteralPath $vault | ConvertTo-SecureString
        $env:TEZZ_SIGN_PASSWORD = [Net.NetworkCredential]::new('', $password).Password
        python tools/release.py sign $elf $key $pub $FactorySequence $version $package
        if ($LASTEXITCODE) { throw 'Preview signing failed.' }
        Remove-Item Env:TEZZ_SIGN_PASSWORD
        python tools/release.py verify $package $pub
        if ($LASTEXITCODE) { throw 'Preview package failed verification.' }
    }
    if (!$PackageOnly) {
        $password = Get-Content -LiteralPath $vault | ConvertTo-SecureString
        $env:TEZZ_SIGN_PASSWORD = [Net.NetworkCredential]::new('', $password).Password
        python tools/release.py installer $package "$OutputDir/standalone.efi" $key $pub "$OutputDir/tezzos-usb.img" "$OutputDir/tezzos-installer.img"
        if ($LASTEXITCODE) { throw 'Installer packaging failed.' }
        Remove-Item Env:TEZZ_SIGN_PASSWORD
    }
    Write-Host "Signed development package $package"
    Write-Host "Local preview. Keep the private key and DPAPI file in $dir on this account."
} finally {
    $env:TEZZ_SIGN_PASSWORD = $previous
    Pop-Location
}