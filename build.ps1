param(
    [string]$TezzC,
    [string]$SdkRoot,
    [string]$OutputDir = "build",
    [switch]$Iso,
    [switch]$Run
)

$ErrorActionPreference = "Stop"

function Invoke-BuildTool {
    param([string]$Tool, [string[]]$Arguments)
    $ErrorActionPreference = "Continue"
    $lines = & $Tool @Arguments 2>&1
    $code = $LASTEXITCODE
    foreach ($line in $lines) { Write-Host $line }
    if ($code -ne 0) { throw "$Tool returned $code" }
}

$oldSdk = $env:TEZZ_SDK_ROOT
if ($TezzC) { $TezzC = (Resolve-Path -LiteralPath $TezzC).Path }
if ($SdkRoot) { $SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).Path }
Push-Location $PSScriptRoot
try {
    if (!$SdkRoot) {
        $SdkRoot = if (Test-Path ../TEZZ/lib/tzgui/app.tn) { (Resolve-Path ..).Path } else { $oldSdk }
    }
    if (!$SdkRoot) { throw "Set -SdkRoot or TEZZ_SDK_ROOT to a matching TezzNative SDK." }
    $SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).Path
    $runtime = Join-Path $SdkRoot "runtime"
    if (Test-Path (Join-Path $SdkRoot "TEZZC/runtime/gui_scanout.c")) {
        $runtime = Join-Path $SdkRoot "TEZZC/runtime"
    }
    if (!(Test-Path (Join-Path $runtime "gui_scanout.c"))) { throw "The SDK lacks the freestanding GUI runtime." }
    if (!$TezzC) {
        $TezzC = Join-Path $SdkRoot "bin/tezzc.exe"
        if (!(Test-Path $TezzC)) { $TezzC = Join-Path $SdkRoot "TEZZC/bin/tezzc.exe" }
    }
    if (!(Test-Path $TezzC)) { throw "Set -TezzC to the SDK compiler executable." }
    $env:TEZZ_SDK_ROOT = $SdkRoot
    New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
    $out = (Resolve-Path -LiteralPath $OutputDir).Path

    $triple = "--target=x86_64-unknown-none-elf"
    $objects = @()
    foreach ($name in @("boot", "font", "interrupts")) {
        $object = Join-Path $out "$name.o"
        Invoke-BuildTool clang @($triple, "-c", "boot/$name.s", "-o", $object)
        $objects += $object
    }
    $kernel = Join-Path $out "tezzos.s"
    Invoke-BuildTool $TezzC @("buildir", "kernel/main.tn", $kernel, "--target", "x86_64", "--freestanding")
    $object = Join-Path $out "tezzos.o"
    Invoke-BuildTool clang @($triple, "-c", $kernel, "-o", $object)
    $objects += $object

    $desktop = Join-Path $out "desktop.c"
    Invoke-BuildTool $TezzC @("buildir", "desktop/main.tn", $desktop, "--target", "hosted-c", "--freestanding")
    $common = @($triple, "-std=c11", "-O2", "-flto", "-mcmodel=kernel", "-mno-red-zone",
        "-ffreestanding", "-fno-pie", "-fno-stack-protector", "-fno-unwind-tables",
        "-fno-asynchronous-unwind-tables", "-I", $runtime, "-DTN_MINIC_HOSTED_C_ABI=1")
    $sources = @($desktop, "desktop/platform.c", "drivers/xhci.c")
    $sources += @("gui_scanout.c", "gui_surface_heap.c", "gui_bitmap_abi.c", "hardware/common/minic.c") |
        ForEach-Object { Join-Path $runtime $_ }
    foreach ($source in $sources) {
        $object = Join-Path $out ("{0}.o" -f [IO.Path]::GetFileNameWithoutExtension($source))
        $flags = if ($source -eq $desktop) { @("-fbuiltin", "-Dmain=nova_desktop_main") } else { @("-fno-builtin") }
        Invoke-BuildTool clang ($common + $flags + @("-c", $source, "-o", $object))
        $objects += $object
    }
    $elf = Join-Path $out "tezz-kernal.elf"
    Invoke-BuildTool ld.lld (@("-m", "elf_x86_64", "-T", "tools/linker.ld") + $objects + @("-o", $elf))
    Write-Host "TEZZ KERNAL x64 $elf"

    if ($Iso -or $Run) {
        $stage = Join-Path $out "iso-x64"
        New-Item -ItemType Directory -Force -Path "$stage/boot/limine","$stage/EFI/BOOT" | Out-Null
        $legacyElf = Join-Path $stage "boot/tezzos.elf"
        if (Test-Path -LiteralPath $legacyElf -PathType Leaf) { Remove-Item -LiteralPath $legacyElf -Force }
        Copy-Item -LiteralPath $elf -Destination "$stage/boot/tezz-kernal.elf"
        Copy-Item -LiteralPath "boot/limine.cfg" -Destination "$stage/boot/limine/limine.conf"
        Copy-Item -LiteralPath "tools/limine/BOOTX64.EFI" -Destination "$stage/EFI/BOOT/"
        foreach ($file in @("limine-bios.sys", "limine-bios-cd.bin", "limine-uefi-cd.bin")) {
            Copy-Item -LiteralPath "tools/limine/$file" -Destination "$stage/boot/limine/"
        }
        $image = Join-Path $out "tezzos.iso"
        $resolved = Get-Command xorriso -ErrorAction SilentlyContinue
        $xorriso = if ($resolved) { $resolved.Source } else { "C:/msys64/usr/bin/xorriso.exe" }
        $stageArg = $stage
        $imageArg = $image
        $cygpath = Join-Path (Split-Path -Parent $xorriso) "cygpath.exe"
        if (Test-Path -LiteralPath $cygpath) {
            $stageArg = & $cygpath -u $stage
            if ($LASTEXITCODE -ne 0) { throw "Unable to convert ISO staging path" }
            $imageArg = & $cygpath -u $image
            if ($LASTEXITCODE -ne 0) { throw "Unable to convert ISO output path" }
        }
        $isoArgs = @("-as", "mkisofs", "-b", "boot/limine/limine-bios-cd.bin", "-no-emul-boot",
            "-boot-load-size", "4", "-boot-info-table", "--efi-boot", "boot/limine/limine-uefi-cd.bin",
            "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label", $stageArg, "-o", $imageArg)
        Invoke-BuildTool $xorriso $isoArgs
        Invoke-BuildTool ".\tools\limine\limine.exe" @("bios-install", $image)
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $image).Hash.ToLowerInvariant()
        Set-Content -LiteralPath "$image.sha256" -Value "$hash  tezzos.iso" -Encoding Ascii
        Write-Host "x64 ISO $image"
    }
    if ($Run) {
        Invoke-BuildTool qemu-system-x86_64 @("-machine", "q35", "-m", "512M",
            "-cdrom", $image, "-boot", "d", "-serial", "stdio", "-vga", "std")
    }
}
finally {
    $env:TEZZ_SDK_ROOT = $oldSdk
    Pop-Location
}
