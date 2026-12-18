[CmdletBinding(SupportsShouldProcess = $true)]
param(
    [switch]$List,
    [int]$DiskNumber = -1,
    [int]$PartitionNumber = 0,
    [int]$SizeMB = 32,
    [string]$RawImage = "",
    [long]$OffsetBytes = 0,
    [switch]$Force
)

$ErrorActionPreference = "Stop"

function Get-Crc32Table {
    $table = New-Object int64[] 256
    for ($i = 0; $i -lt 256; $i++) {
        [int64]$v = [int64]$i
        for ($b = 0; $b -lt 8; $b++) {
            if (($v -band 1L) -ne 0L) {
                $v = (($v -shr 1) -bxor 0xEDB88320L) -band 0xFFFFFFFFL
            } else {
                $v = ($v -shr 1) -band 0xFFFFFFFFL
            }
        }
        $table[$i] = $v
    }
    return ,$table
}

function Compute-Crc32([byte[]]$Data, [int]$Offset, [int]$Length, [int64[]]$Table) {
    [int64]$crc = 0xFFFFFFFFL
    for ($i = 0; $i -lt $Length; $i++) {
        [int]$idx = [int](($crc -bxor [int64]$Data[$Offset + $i]) -band 0xFFL)
        $crc = (($crc -shr 8) -bxor $Table[$idx]) -band 0xFFFFFFFFL
    }
    return ($crc -bxor 0xFFFFFFFFL) -band 0xFFFFFFFFL
}

function Write-U32LE([byte[]]$Buf, [int]$Offset, [int64]$Val) {
    $Buf[$Offset + 0] = [byte]($Val -band 0xFFL)
    $Buf[$Offset + 1] = [byte](($Val -shr 8) -band 0xFFL)
    $Buf[$Offset + 2] = [byte](($Val -shr 16) -band 0xFFL)
    $Buf[$Offset + 3] = [byte](($Val -shr 24) -band 0xFFL)
}

function Write-U64LE([byte[]]$Buf, [int]$Offset, [int64]$Val) {
    for ($k = 0; $k -lt 8; $k++) {
        $Buf[$Offset + $k] = [byte](($Val -shr ($k * 8)) -band 0xFFL)
    }
}

function Build-TezzFsVolumeHeader {
    # Builds Sector 0 (TZFSVOL1) + Bank 0 Sector (TZFSSNP1, empty generation 1).
    $table = Get-Crc32Table
    $buf = New-Object byte[] (2 * 512)

    # Sector 0: "TZFSVOL1", version=1, bank_sectors=2049, sector_size=512, crc32(0..20)
    $volMagic = [System.Text.Encoding]::ASCII.GetBytes("TZFSVOL1")
    [System.Array]::Copy($volMagic, 0, $buf, 0, 8)
    Write-U32LE $buf 8 1
    Write-U32LE $buf 12 2049
    Write-U32LE $buf 16 512
    $volCrc = Compute-Crc32 $buf 0 20 $table
    Write-U32LE $buf 20 $volCrc

    # Sector 1 (bank 0 header): "TZFSSNP1", gen=1, bytes=0, records=0, data_crc=0, hdr_crc(0..28)
    $bankOff = 512
    $bankMagic = [System.Text.Encoding]::ASCII.GetBytes("TZFSSNP1")
    [System.Array]::Copy($bankMagic, 0, $buf, $bankOff, 8)
    Write-U64LE $buf ($bankOff + 8) 1
    Write-U32LE $buf ($bankOff + 16) 0
    Write-U32LE $buf ($bankOff + 20) 0
    Write-U32LE $buf ($bankOff + 24) 0
    $hdrCrc = Compute-Crc32 $buf $bankOff 28 $table
    Write-U32LE $buf ($bankOff + 28) $hdrCrc

    return ,$buf
}

if ($List) {
    $usbDisks = Get-Disk | Where-Object { $_.BusType -eq 'USB' }
    if (-not $usbDisks) {
        Write-Host "No USB disks detected."
        exit 0
    }
    $usbDisks | Select-Object Number, FriendlyName, PartitionStyle,
        @{N='SizeGB';E={[math]::Round($_.Size / 1GB, 2)}},
        @{N='FreeMB';E={[math]::Floor($_.LargestFreeExtent / 1MB)}} | Format-Table -AutoSize
    exit 0
}

$headerBytes = Build-TezzFsVolumeHeader

if ($RawImage -ne "") {
    if (-not (Test-Path $RawImage)) {
        throw "Raw image not found: $RawImage"
    }
    if ($OffsetBytes % 512 -ne 0) {
        throw "OffsetBytes must be a multiple of 512."
    }
    if ($PSCmdlet.ShouldProcess($RawImage, "Write TEZZFS volume header at byte offset $OffsetBytes")) {
        $fs = [System.IO.File]::Open($RawImage, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::ReadWrite)
        try {
            if ($fs.Length -lt ($OffsetBytes + 4099 * 512)) {
                throw "Target region too small: need at least $((4099 * 512)) bytes (~2 MiB) from offset $OffsetBytes."
            }
            $fs.Seek($OffsetBytes, [System.IO.SeekOrigin]::Begin) | Out-Null
            $fs.Write($headerBytes, 0, $headerBytes.Length)
            $fs.Flush()
        } finally {
            $fs.Dispose()
        }
        Write-Host "Initialized TEZZFS volume in '$RawImage' at offset $OffsetBytes."
    }
    exit 0
}

if ($DiskNumber -lt 0) {
    Write-Host "Usage:"
    Write-Host "  List USB drives:        .\tools\make_usb_persist.ps1 -List"
    Write-Host "  Create on USB drive:    .\tools\make_usb_persist.ps1 -DiskNumber <N> [-SizeMB 32]"
    Write-Host "  Use existing partition: .\tools\make_usb_persist.ps1 -DiskNumber <N> -PartitionNumber <P> [-Force]"
    exit 1
}

$identity = [Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()
if (-not $identity.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    throw "Administrator privileges are required to partition and write raw TEZZFS sectors to a USB disk. Run PowerShell as Administrator."
}

$disk = Get-Disk -Number $DiskNumber -ErrorAction Stop
if ($disk.BusType -ne 'USB') {
    throw "Refusing disk $DiskNumber ('$($disk.FriendlyName)'): BusType is '$($disk.BusType)', not USB."
}
if ($disk.IsSystem -or $disk.IsBoot -or $disk.Number -eq 0) {
    throw "Refusing disk $DiskNumber because it is marked System/Boot or Disk 0."
}
if ($SizeMB -lt 4) {
    throw "SizeMB must be at least 4 MiB (TEZZFS requires 4099 sectors = ~2.05 MiB)."
}

$targetPart = $null
if ($PartitionNumber -gt 0) {
    $targetPart = Get-Partition -DiskNumber $DiskNumber -PartitionNumber $PartitionNumber -ErrorAction Stop
    if ($targetPart.Size -lt (4099 * 512)) {
        throw "Partition $PartitionNumber is smaller than 4099 sectors."
    }
    if (($targetPart.DriveLetter -or ($targetPart | Get-Volume -ErrorAction SilentlyContinue)) -and -not $Force) {
        throw "Partition $PartitionNumber appears to contain a mounted volume/drive letter. Pass -Force only if you explicitly want to overwrite it with TEZZFS."
    }
} else {
    $needBytes = [uint64]$SizeMB * 1MB
    if ($disk.LargestFreeExtent -lt $needBytes) {
        throw "Not enough unallocated space on USB disk $DiskNumber. Free: $([math]::Floor($disk.LargestFreeExtent / 1MB)) MB, requested: $SizeMB MB. Hint: flash tezzos.iso in Rufus DD mode (or shrink an existing partition)."
    }
    if ($PSCmdlet.ShouldProcess("USB Disk $DiskNumber ($($disk.FriendlyName))", "Create unformatted $SizeMB MB partition for TEZZFS persistence")) {
        $targetPart = New-Partition -DiskNumber $DiskNumber -Size $needBytes -AssignDriveLetter:$false
        Start-Sleep -Milliseconds 500
    }
}

if (-not $targetPart) {
    exit 0
}

$partOffset = [long]$targetPart.Offset
if ($partOffset -le 0 -or ($partOffset % 512) -ne 0) {
    throw "Unexpected partition offset $partOffset."
}

$rawPath = "\\.\PhysicalDrive$DiskNumber"
if ($PSCmdlet.ShouldProcess("$rawPath partition $($targetPart.PartitionNumber) at byte offset $partOffset", "Write TEZZFS (TZFSVOL1 + TZFSSNP1) header")) {
    $fs = [System.IO.File]::Open($rawPath, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::ReadWrite)
    try {
        $fs.Seek($partOffset, [System.IO.SeekOrigin]::Begin) | Out-Null
        $fs.Write($headerBytes, 0, $headerBytes.Length)
        $fs.Flush()
    } finally {
        $fs.Dispose()
    }
    Write-Host "TEZZFS persistent /home partition is ready on USB Disk $DiskNumber, Partition $($targetPart.PartitionNumber) ($([math]::Round($targetPart.Size / 1MB, 1)) MB)."
}
