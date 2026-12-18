# Install only onto a spare RAW or explicitly identified empty GPT USB disk. Never select by drive letter.
[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$Image,
    [int]$DiskNumber = -1,
    [string]$ExpectedUniqueId,
    [guid]$EmptyGptId = [guid]::Empty,
    [switch]$CheckImage
)
$ErrorActionPreference = 'Stop'
function Get-SetupDisk([int]$Number) {
    $target = Get-Disk -Number $Number
    $blank = $target.PartitionStyle -eq 'RAW'
    if ($EmptyGptId -ne [guid]::Empty) {
        $blank = $ExpectedUniqueId -and $target.UniqueId -ceq $ExpectedUniqueId -and
            $target.PartitionStyle -eq 'GPT' -and [guid]$target.Guid -eq $EmptyGptId
    }
    if ($Number -le 0 -or $target.IsBoot -or $target.IsSystem -or $target.IsOffline -or
        $target.IsReadOnly -or $target.BusType -ne 'USB' -or $target.LogicalSectorSize -ne 512 -or
        $target.Size -lt 52MB -or !$blank -or $target.NumberOfPartitions -ne 0 -or
        !$target.UniqueId) { throw 'Select a spare blank RAW USB disk with no partitions and 512-byte sectors.' }
    return $target
}
function Get-SetupDigest([byte[]]$Bytes) {
    $hash = [Security.Cryptography.SHA256]::Create()
    try { return [BitConverter]::ToString($hash.ComputeHash($Bytes)).Replace('-','').ToLowerInvariant() }
    finally { $hash.Dispose() }
}
if (!$Image) { $Image = Join-Path $PSScriptRoot '..\build\preview037\tezzos-installer.img' }
$path = (Resolve-Path -LiteralPath $Image).Path
if ((Get-Item -LiteralPath $path).Length -ne 52MB) { throw 'Expected a 52 MiB TEZZOS A/B USB image.' }
$bytes = [IO.File]::ReadAllBytes($path)
$expected = ((Get-Content -Raw -LiteralPath "$path.sha256").Trim() -split '\s+')[0]
if ((Get-SetupDigest $bytes) -ne $expected) { throw 'Image checksum mismatch.' }
if ([BitConverter]::ToUInt32($bytes,440) -ne 0x545A1401 -or
    [BitConverter]::ToUInt32($bytes,454) -ne 2048 -or
    [BitConverter]::ToUInt32($bytes,458) -ne 96256 -or
    [BitConverter]::ToUInt32($bytes,470) -ne 98304 -or
    [BitConverter]::ToUInt32($bytes,474) -ne 8192 -or
    [BitConverter]::ToUInt16($bytes,1MB+14) -ne 24608 -or
    [Text.Encoding]::ASCII.GetString($bytes,1MB+8192,8) -ne 'TZBOOT01' -or
    [Text.Encoding]::ASCII.GetString($bytes,1MB+12288,8) -ne 'TZBOOT01' -or
    [Text.Encoding]::ASCII.GetString($bytes,48MB,8) -ne 'TZFSVOL2') { throw 'Wrong USB layout.' }
Write-Host "Verified A/B USB image $expected"
if ($CheckImage) { return }
if ($DiskNumber -lt 0) {
    Get-Disk | Where-Object { $_.BusType -eq 'USB' } |
        Format-Table Number,FriendlyName,SerialNumber,Size,PartitionStyle,NumberOfPartitions
    Write-Host 'Run with -DiskNumber N to select a blank drive. All data on that drive will be lost.'
    return
}
$disk = Get-SetupDisk $DiskNumber
$description = "USB disk $DiskNumber  $($disk.FriendlyName)  $($disk.SerialNumber)  $($disk.Size) bytes"
if (!$PSCmdlet.ShouldProcess($description,'Install TEZZOS and overwrite disk contents')) { return }
Write-Warning "Data on $description will be lost."
if ($ExpectedUniqueId) {
    if ($ExpectedUniqueId -cne $disk.UniqueId) { throw 'USB identity mismatch.' }
} elseif ((Read-Host "Type INSTALL $DiskNumber to continue") -cne "INSTALL $DiskNumber") { throw 'Cancelled.' }
$again = Get-SetupDisk $DiskNumber
if ($again.UniqueId -ne $disk.UniqueId -or $again.Size -ne $disk.Size -or $again.Path -ne $disk.Path) {
    throw 'USB device changed.'
}
# Open the specific device interface. Keep the partition table invisible until
# the two volumes have been written. No partition removal or disk cleaning.
# Windows PowerShell 5 can reject device interface paths in the filename overload.
if (-not ('TezzUsbWriter' -as [type])) {
    Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
using Microsoft.Win32.SafeHandles;
public static class TezzUsbWriter {
    [DllImport("kernel32.dll", CharSet=CharSet.Unicode, SetLastError=true)]
    public static extern SafeFileHandle CreateFile(string path, uint access, uint share,
        IntPtr security, uint mode, uint flags, IntPtr template);
}
"@
}
$handle = [TezzUsbWriter]::CreateFile($again.Path,3221225472,3,[IntPtr]::Zero,3,2147483648,[IntPtr]::Zero)
if ($handle.IsInvalid) { throw [ComponentModel.Win32Exception]::new([Runtime.InteropServices.Marshal]::GetLastWin32Error()) }
try { $stream = [IO.FileStream]::new($handle,[IO.FileAccess]::ReadWrite,65536,$false) }
catch { $handle.Dispose(); throw }
try {
    if ($EmptyGptId -ne [guid]::Empty) {
        # Windows sometimes re-initializes a cleared removable drive as GPT.
        # Verify the primary header on the opened handle before erasing its backup.
        $header = New-Object byte[] 512
        $stream.Position = 512
        if ($stream.Read($header,0,512) -ne 512 -or
            [Text.Encoding]::ASCII.GetString($header,0,8) -ne 'EFI PART' -or
            [guid]::new([byte[]]$header[56..71]) -ne $EmptyGptId -or
            [BitConverter]::ToUInt64($header,32) -ne ($again.Size/512-1) -or
            [BitConverter]::ToUInt32($header,80) -ne 128 -or [BitConverter]::ToUInt32($header,84) -ne 128) {
            throw 'Unexpected empty GPT layout.'
        }
        $stream.Position = $again.Size-33*512
        $stream.Write((New-Object byte[] (33*512)),0,33*512)
        $stream.Flush($true)
    }
    $stream.Position = 1MB
    $stream.Write($bytes,1MB,$bytes.Length-1MB)
    $stream.Flush($true)
    $stream.Position = 0
    $stream.Write($bytes,0,1MB)
    $stream.Flush($true)
    $stream.Position = 0
    $offset = 0
    while ($offset -lt $bytes.Length) {
        $read = $stream.Read($bytes,$offset,$bytes.Length-$offset)
        if ($read -le 0) { throw 'Incomplete USB readback.' }
        $offset += $read
    }
    if ((Get-SetupDigest $bytes) -ne $expected) { throw 'USB readback mismatch.' }
} finally { $stream.Dispose() }
Write-Host 'Installation verified. Safely eject, boot in UEFI mode and press F7 for Setup.'
