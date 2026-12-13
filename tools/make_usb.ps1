[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$BuildDir = "build",
    [string]$Drive,
    [switch]$Format,
    [switch]$Force,
    [switch]$LegacyBios,
    [switch]$IsoHybrid,
    [switch]$Image,
    [int]$SizeMB = 0,
    [switch]$Help
)

$ErrorActionPreference = "Stop"
if ($Help -or (!$Drive -and !$IsoHybrid -and !$Image)) {
    Write-Host "Build an x64 ISO with build.ps1 -Iso first."
    Write-Host "Use -IsoHybrid to print the ISO path and checksum."
    Write-Host "Use -Image to copy the hybrid ISO to a bootable disk image."
    Write-Host "Use -Drive E: to copy UEFI files onto an existing FAT32 USB drive."
    Write-Host "Add -Format to erase a selected USB volume or -LegacyBios to install its BIOS boot sector."
    return
}

$root = Split-Path -Parent $PSScriptRoot
Push-Location $root
try {
    $build = (Resolve-Path -LiteralPath $BuildDir).Path
    $iso = Join-Path $build "tezzos.iso"
    $expected = ((Get-Content -LiteralPath "$iso.sha256" -Raw).Trim() -split "\s+")[0]
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $iso).Hash.ToLowerInvariant()
    if ($actual -ine $expected) { throw "The ISO does not match its SHA-256 sidecar." }
    if ($IsoHybrid) {
        Write-Host "$actual  $iso"
        return
    }
    if ($Image) {
        $target = Join-Path $build "tezzos_usb.img"
        $length = (Get-Item -LiteralPath $iso).Length
        if ($SizeMB -lt 0 -or ($SizeMB -gt 0 -and $SizeMB * 1MB -lt $length)) {
            throw "The disk image must be at least as large as the hybrid ISO."
        }
        if ($PSCmdlet.ShouldProcess($target, "Create bootable x64 disk image")) {
            Copy-Item -LiteralPath $iso -Destination $target -Force
            if ($SizeMB -gt 0) {
                $stream = [IO.File]::Open($target, [IO.FileMode]::Open)
                try { $stream.SetLength($SizeMB * 1MB) } finally { $stream.Dispose() }
            }
            Write-Host "Created $target"
        }
        return
    }
    if ($Drive -notmatch '^([A-Za-z])(?::\\?)?$') { throw "Specify a drive letter such as E:." }
    $letter = $Matches[1].ToUpperInvariant()
    $partition = Get-Partition -DriveLetter $letter
    $disk = Get-Disk -Number $partition.DiskNumber
    if ($disk.BusType -ne "USB" -or $disk.IsBoot -or $disk.IsSystem) {
        throw "Select a non-system USB disk."
    }
    $volume = Get-Volume -DriveLetter $letter
    $destination = $letter + ":\"
    $stage = Join-Path $build "iso-x64"
    $files = @("EFI/BOOT/BOOTX64.EFI")
    if (Test-Path -LiteralPath (Join-Path $stage "KERNAL.ELF") -PathType Leaf) { $files += "KERNAL.ELF" }
    if ($LegacyBios) { $files += @("boot/limine/limine.conf", "boot/limine/limine-bios.sys", "boot/tezz-kernal.elf") }
    foreach ($name in $files) {
        if (!(Test-Path -LiteralPath (Join-Path $stage $name) -PathType Leaf)) {
            throw "Missing ISO source $name. Rebuild with build.ps1 -Iso."
        }
    }

    if ($Format -and $PSCmdlet.ShouldProcess($destination, "Erase and format USB volume as FAT32")) {
        if (!$Force) {
            $confirmation = Read-Host "Type the drive letter $letter to confirm erasure"
            if ($confirmation -cne $letter) { return }
        }
        Format-Volume -DriveLetter $letter -FileSystem FAT32 -NewFileSystemLabel TEZZOS -Confirm:$false | Out-Null
        $volume = Get-Volume -DriveLetter $letter
    }
    if (!$WhatIfPreference -and $volume.FileSystem -ne "FAT32") { throw "The USB volume must use FAT32." }
    if ($PSCmdlet.ShouldProcess($destination, "Copy the x64 UEFI kernel and loader")) {
        foreach ($name in $files) {
            $target = Join-Path $destination $name
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
            Copy-Item -LiteralPath (Join-Path $stage $name) -Destination $target -Force
        }
        Write-Host "Installed x64 UEFI boot files to $destination"
    }
    if ($LegacyBios -and $PSCmdlet.ShouldProcess($disk.FriendlyName, "Update the USB disk BIOS boot sector")) {
        $device = "\\.\PhysicalDrive" + $disk.Number
        $ErrorActionPreference = "Continue"
        & ".\tools\limine\limine.exe" bios-install $device
        if ($LASTEXITCODE -ne 0) { throw "Limine BIOS installation failed." }
    }
}
finally {
    Pop-Location
}
