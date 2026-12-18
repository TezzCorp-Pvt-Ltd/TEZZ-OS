param(
    [string]$TezzC,
    [string]$SdkRoot,
    [string]$OutputDir = "build",
    [switch]$Iso,
    [switch]$UsbImage,
    [string]$UpdatePublicKey,
    [long]$FactorySequence = 35,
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
    foreach ($name in @("boot", "font", "interrupts", "firmware")) {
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
    Invoke-BuildTool clang @($triple,"-Os","-ffreestanding","-fpie","-fno-stack-protector","-mno-red-zone","-c","kernel/worker.c","-o","$out/worker.o")
    Invoke-BuildTool ld.lld @("-m","elf_x86_64","-T","tools/worker.ld","--oformat=binary","$out/worker.o","-o","$out/worker.bin")
    Invoke-BuildTool clang @($triple,"-Wa,-I$out","-c","kernel/worker_blob.s","-o","$out/worker_blob.o")
    $objects += "$out/worker_blob.o"
    $sources = @($desktop, "kernel/tasks.c", "desktop/platform.c", "desktop/typography.c", "drivers/xhci.c", "drivers/ahci.c", "drivers/storage.c", "drivers/fat_import.c", "drivers/mtp.c", "drivers/power_ec.c", "drivers/e1000.c", "drivers/hda.c", "drivers/net_stack.c")
    $sources += @("gui_scanout.c", "gui_surface_heap.c", "hardware/common/minic.c") |
        ForEach-Object { Join-Path $runtime $_ }
    foreach ($source in $sources) {
        $object = Join-Path $out ("{0}.o" -f [IO.Path]::GetFileNameWithoutExtension($source))
        $flags = if ($source -eq $desktop) { @("-fbuiltin", "-Dmain=tezz_desktop_main") } else { @("-fno-builtin") }
        Invoke-BuildTool clang ($common + $flags + @("-c", $source, "-o", $object))
        $objects += $object
    }
    $tlsFlags = @("-Os", "-fno-builtin", "-Idrivers/tls-include", "-Ivendor/bearssl/inc",
        "-Ivendor/bearssl/src", "-DBR_RDRAND=0", "-DBR_AES_X86NI=0", "-DBR_SSE2=0")
    if ($UpdatePublicKey) {
        Invoke-BuildTool python @("tools/release.py", "header", $UpdatePublicKey, (Join-Path $out "update_key.h"))
        $tlsFlags += @("-DTEZZ_UPDATE_KEY", "-I", $out)
    } elseif ($UsbImage) {
        Write-Warning "No release key supplied. This USB will reject all downloaded updates."
    }
    $tlsSources = @("drivers/update.c", "drivers/install.c", "drivers/https.c", "drivers/wifi.c", "drivers/ssh.c") + @(Get-ChildItem vendor/bearssl/src -Recurse -Filter *.c |
        Sort-Object FullName | ForEach-Object { $_.FullName })
    foreach ($source in $tlsSources) {
        $object = Join-Path $out ("tls-{0}.o" -f [IO.Path]::GetFileNameWithoutExtension($source))
        Invoke-BuildTool clang ($common + $tlsFlags + @("-c", $source, "-o", $object))
        $objects += $object
    }
    $elf = Join-Path $out "tezz-kernal.elf"
    Invoke-BuildTool ld.lld (@("-m", "elf_x86_64", "-T", "tools/linker.ld") + $objects + @("-o", $elf))
    Write-Host "TEZZ KERNAL x64 $elf"

    if ($Iso -or $Run -or $UsbImage) {
        $efiTarget = "--target=x86_64-pc-windows-msvc"
        $efiSource = Join-Path $out "uefi.c"
        $efi = Join-Path $out "BOOTX64.EFI"
        Invoke-BuildTool $TezzC @("buildir", "boot/uefi.tn", $efiSource, "--target", "hosted-c", "--freestanding")
        $efiFlags = @($efiTarget, "-std=c11", "-O2", "-flto", "-ffreestanding",
            "-mno-stack-arg-probe", "-fno-stack-protector", "-fno-unwind-tables", "-I", $runtime)
        $efiCore = Join-Path $out "uefi-core.obj"
        $efiPlatform = Join-Path $out "uefi-platform.obj"
        $efiEntry = Join-Path $out "uefi-entry.obj"
        Invoke-BuildTool clang ($efiFlags + @("-Dmain=tezz_uefi_main", "-c", $efiSource, "-o", $efiCore))
        Invoke-BuildTool clang ($efiFlags + @("-fno-builtin", "-c", "boot/uefi_platform.c", "-o", $efiPlatform))
        Invoke-BuildTool clang @($efiTarget, "-c", "boot/uefi_entry.s", "-o", $efiEntry)
        Invoke-BuildTool lld-link @("/nodefaultlib", "/subsystem:efi_application", "/entry:tezz_efi_entry",
            "/machine:x64", "/opt:ref", "/out:$efi", $efiCore, $efiPlatform, $efiEntry)
        if ($UsbImage) {
            # Keep a self-contained EFI payload separate from the ISO's loader.
            $payload = Join-Path $out "embedded.s"
            $embedded = Join-Path $out "embedded.obj"
            $adapter = Join-Path $out "embedded-platform.obj"
            $standalone = Join-Path $out "standalone.efi"
            $builder = Join-Path $out "uefi_usb.exe"
            $usb = Join-Path $out "tezzos-usb.img"
            $pending = Join-Path $out ("usb-" + [Guid]::NewGuid().ToString("N") + ".img")
            Invoke-BuildTool python @("tools/efi_payload.py", $elf, $payload)
            Invoke-BuildTool clang @($efiTarget, "-c", $payload, "-o", $embedded)
            $verifyObjects = @()
            $crypto = $tlsSources | Where-Object { $_ -match '[\\/](i31_.*|ccopy|i32_div32|ec_prime_i31|ec_secp.*|ecdsa_i31_bits|ecdsa_i31_vrfy_raw|sha2small|dec32be|enc32be|enc64be)\.c$' }
            foreach ($source in $crypto) {
                $object = Join-Path $out ("verify-{0}.obj" -f [IO.Path]::GetFileNameWithoutExtension($source))
                Invoke-BuildTool clang ($efiFlags + $tlsFlags + @("-c", $source, "-o", $object))
                $verifyObjects += $object
            }
            Invoke-BuildTool clang ($efiFlags + $tlsFlags + @("-DTEZZ_AB", "-DTEZZ_EFI_EMBED_KERNEL", "-c", "boot/uefi_platform.c", "-o", $adapter))
            Invoke-BuildTool lld-link (@("/nodefaultlib", "/subsystem:efi_application", "/entry:tezz_efi_entry",
                "/machine:x64", "/opt:ref", "/out:$standalone", $efiCore, $adapter, $efiEntry, $embedded) + $verifyObjects)
            Invoke-BuildTool $TezzC @("buildexe", "tools/uefi_usb.tn", $builder)
            Invoke-BuildTool $builder @($standalone, "vendor/intel/LICENCE.iwlwifi-firmware", $pending)
            Invoke-BuildTool python @("tools/release.py", "prepare", $pending, "$FactorySequence")
            Move-Item -LiteralPath $pending -Destination $usb -Force
            $digest = (Get-FileHash -Algorithm SHA256 -LiteralPath $usb).Hash.ToLowerInvariant()
            Set-Content -LiteralPath "$usb.sha256" -Value "$digest  tezzos-usb.img" -Encoding Ascii
            Write-Host "UEFI FAT32 USB image $usb"
        }
        $stage = Join-Path $out "iso-x64"
        New-Item -ItemType Directory -Force -Path "$stage/boot","$stage/EFI/BOOT" | Out-Null
        Invoke-BuildTool clang @($triple,"-c","boot/bios.s","-o","$out/bios.o")
        Invoke-BuildTool ld.lld @("-m","elf_x86_64","--image-base=0","-Ttext=0x7c00","--oformat=binary","$out/bios.o","-o","$out/bios.bin")
        Copy-Item -LiteralPath $efi -Destination "$stage/EFI/BOOT/"
        Copy-Item -LiteralPath $elf -Destination "$stage/KERNAL.ELF"
        Copy-Item -LiteralPath "vendor/intel/LICENCE.iwlwifi-firmware" -Destination "$stage/INTEL-WIFI-LICENSE.txt"
        $pack = @("tools/efi_image.py", $efi, $elf, "$stage/boot/uefi.img")
        Invoke-BuildTool python ($pack + @("--bios","$out/bios.bin"))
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
        $isoArgs = @("-as", "mkisofs", "-b", "boot/bios.img", "-no-emul-boot",
            "-boot-load-size", "8", "-boot-info-table", "--efi-boot", "boot/uefi.img",
            "-efi-boot-part", "--efi-boot-image", "--protective-msdos-label", "-o", $imageArg, "-graft-points")
        foreach ($path in @("boot/bios.img","boot/uefi.img","EFI/BOOT/BOOTX64.EFI","KERNAL.ELF","INTEL-WIFI-LICENSE.txt")) {
            $isoArgs += "$path=$stageArg/$path"
        }
        Invoke-BuildTool $xorriso $isoArgs
        Invoke-BuildTool python ($pack + @("--hybrid",$image))
        $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $image).Hash.ToLowerInvariant()
        Set-Content -LiteralPath "$image.sha256" -Value "$hash  tezzos.iso" -Encoding Ascii
        Write-Host "x64 ISO $image"
    }
    if ($Run) {
        Invoke-BuildTool qemu-system-x86_64 @("-machine", "q35", "-cpu", "max", "-m", "512M",
            "-cdrom", $image, "-boot", "d", "-serial", "stdio", "-vga", "std")
    }
}
finally {
    $env:TEZZ_SDK_ROOT = $oldSdk
    Pop-Location
}
