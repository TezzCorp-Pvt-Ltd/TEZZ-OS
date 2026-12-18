#!/usr/bin/env bash
set -euo pipefail

iso=0
run=0
for arg in "$@"; do
    case "$arg" in
        --iso) iso=1 ;;
        --run) iso=1; run=1 ;;
        *) echo "Usage: $0 [--iso] [--run]" >&2; exit 2 ;;
    esac
done
cd -- "$(dirname -- "$0")"
sdk=${TEZZ_OS_SDK:-}
if [[ -z $sdk && -f ../TEZZ/lib/tzgui/app.tn ]]; then sdk=..; fi
sdk=${sdk:-${TEZZ_SDK_ROOT:-}}
if [[ -z $sdk ]]; then echo "Set TEZZ_OS_SDK or TEZZ_SDK_ROOT to a TezzNative SDK." >&2; exit 1; fi
sdk=$(cd -- "$sdk" && pwd)
export TEZZ_SDK_ROOT=$sdk
runtime=$sdk/runtime
if [[ -f $sdk/TEZZC/runtime/gui_scanout.c ]]; then runtime=$sdk/TEZZC/runtime; fi
if [[ ! -f $runtime/gui_scanout.c ]]; then echo "The SDK lacks the freestanding GUI runtime." >&2; exit 1; fi
compiler=${TEZZC:-$sdk/bin/tezzc}
if [[ ! -x $compiler && -z ${TEZZC:-} ]]; then compiler=$sdk/TEZZC/bin/tezzc; fi
if [[ ! -x $compiler ]]; then echo "Set TEZZC to the matching SDK compiler executable." >&2; exit 1; fi
clang=${CLANG:-clang}
lld=${LLD:-ld.lld}
out=${TEZZ_OS_BUILD_DIR:-build}
mkdir -p -- "$out"
out=$(cd -- "$out" && pwd)
triple=--target=x86_64-unknown-none-elf
objects=()
for name in boot font interrupts firmware; do
    "$clang" "$triple" -c "boot/$name.s" -o "$out/$name.o"
    objects+=("$out/$name.o")
done
"$compiler" buildir kernel/main.tn "$out/tezzos.s" --target x86_64 --freestanding
"$clang" "$triple" -c "$out/tezzos.s" -o "$out/tezzos.o"
objects+=("$out/tezzos.o")
"$compiler" buildir desktop/main.tn "$out/desktop.c" --target hosted-c --freestanding
common=("$triple" -std=c11 -O2 -flto -mcmodel=kernel -mno-red-zone -ffreestanding
    -fno-pie -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables
    -I "$runtime" -DTN_MINIC_HOSTED_C_ABI=1)
"$clang" "$triple" -Os -ffreestanding -fpie -fno-stack-protector -mno-red-zone -c kernel/worker.c -o "$out/worker.o"
"$lld" -T tools/worker.ld --oformat=binary "$out/worker.o" -o "$out/worker.bin"
"$clang" "$triple" "-Wa,-I$out" -c kernel/worker_blob.s -o "$out/worker_blob.o"
objects+=("$out/worker_blob.o")
for source in kernel/tasks.c "$out/desktop.c" desktop/platform.c desktop/typography.c drivers/xhci.c drivers/ahci.c drivers/storage.c drivers/fat_import.c drivers/mtp.c drivers/power_ec.c drivers/e1000.c drivers/hda.c drivers/net_stack.c "$runtime"/{gui_scanout.c,gui_surface_heap.c,hardware/common/minic.c}; do
    flags=(-fno-builtin)
    if [[ $source == "$out/desktop.c" ]]; then flags=(-fbuiltin -Dmain=tezz_desktop_main); fi
    name=${source##*/}
    object=$out/${name%.c}.o
    "$clang" "${common[@]}" "${flags[@]}" -c "$source" -o "$object"
    objects+=("$object")
done
for source in drivers/update.c drivers/install.c drivers/https.c drivers/wifi.c drivers/ssh.c vendor/bearssl/src/*/*.c; do
    name=${source##*/}
    object=$out/tls-${name%.c}.o
    "$clang" "${common[@]}" -Os -fno-builtin -Idrivers/tls-include -Ivendor/bearssl/inc \
        -Ivendor/bearssl/src -DBR_RDRAND=0 -DBR_AES_X86NI=0 -DBR_SSE2=0 -c "$source" -o "$object"
    objects+=("$object")
done
"$lld" -m elf_x86_64 -T tools/linker.ld "${objects[@]}" -o "$out/tezz-kernal.elf"
echo "TEZZ KERNAL x64 $out/tezz-kernal.elf"

if ((iso)); then
    efi_target=--target=x86_64-pc-windows-msvc
    "$compiler" buildir boot/uefi.tn "$out/uefi.c" --target hosted-c --freestanding
    efi_flags=("$efi_target" -std=c11 -O2 -flto -ffreestanding
        -mno-stack-arg-probe -fno-stack-protector -fno-unwind-tables -I "$runtime")
    signing_key=${TEZZOS_SIGNING_KEY:-}
    signing_cert=${TEZZOS_SIGNING_CERT:-}
    if [[ -n $signing_key || -n $signing_cert ]]; then
        if [[ ! -r $signing_key || ! -r $signing_cert ]]; then
            echo "Set both TEZZOS_SIGNING_KEY and TEZZOS_SIGNING_CERT to PEM files." >&2
            exit 1
        fi
        signing_key=$(realpath -- "$signing_key")
        signing_cert=$(realpath -- "$signing_cert")
    fi
    "$clang" "${efi_flags[@]}" -Dmain=tezz_uefi_main -c "$out/uefi.c" -o "$out/uefi-core.obj"
    payload=()
    image_flags=()
    efi_input=$out/BOOTX64.EFI
    if [[ -n $signing_key ]]; then
        "${PYTHON:-python3}" tools/efi_payload.py "$out/tezz-kernal.elf" "$out/uefi-payload.s"
        "$clang" "$efi_target" -c "$out/uefi-payload.s" -o "$out/uefi-payload.obj"
        payload+=("$out/uefi-payload.obj")
        efi_flags+=(-DTEZZ_EFI_EMBED_KERNEL)
        image_flags+=(--embedded)
        efi_input=$out/uefi-unsigned.efi
    fi
    "$clang" "${efi_flags[@]}" -fno-builtin -c boot/uefi_platform.c -o "$out/uefi-platform.obj"
    "$clang" "$efi_target" -c boot/uefi_entry.s -o "$out/uefi-entry.obj"
    "$lld" -flavor link /nodefaultlib /subsystem:efi_application /entry:tezz_efi_entry /machine:x64 \
        /opt:ref "/out:$efi_input" "$out/uefi-core.obj" "$out/uefi-platform.obj" "$out/uefi-entry.obj" "${payload[@]}"
    if [[ -n $signing_key ]]; then
        "${SBSIGN:-sbsign}" --key "$signing_key" --cert "$signing_cert" --output "$out/BOOTX64.EFI" "$efi_input"
        "${SBVERIFY:-sbverify}" --cert "$signing_cert" "$out/BOOTX64.EFI"
    fi
    stage=$out/iso-x64
    mkdir -p -- "$stage/boot" "$stage/EFI/BOOT"
    "$clang" "$triple" -c boot/bios.s -o "$out/bios.o"
    "$lld" -m elf_x86_64 --image-base=0 -Ttext=0x7c00 --oformat=binary "$out/bios.o" -o "$out/bios.bin"
    cp -- "$out/BOOTX64.EFI" "$stage/EFI/BOOT/"
    cp -- vendor/intel/LICENCE.iwlwifi-firmware "$stage/INTEL-WIFI-LICENSE.txt"
    if [[ -z $signing_key ]]; then
        cp -- "$out/tezz-kernal.elf" "$stage/KERNAL.ELF"
    else
        rm -f -- "$stage/KERNAL.ELF"
    fi
    pack=(tools/efi_image.py "$out/BOOTX64.EFI" "$out/tezz-kernal.elf" "$stage/boot/uefi.img")
    "${PYTHON:-python3}" "${pack[@]}" "${image_flags[@]}" --bios "$out/bios.bin"
    files=(boot/bios.img boot/uefi.img EFI/BOOT/BOOTX64.EFI INTEL-WIFI-LICENSE.txt)
    if [[ -z $signing_key ]]; then files+=(KERNAL.ELF); fi
    graft=()
    for file in "${files[@]}"; do graft+=("$file=$stage/$file"); done
    "${XORRISO:-xorriso}" -as mkisofs -b boot/bios.img -no-emul-boot \
        -boot-load-size 8 -boot-info-table --efi-boot boot/uefi.img \
        -efi-boot-part --efi-boot-image --protective-msdos-label -o "$out/tezzos.iso" -graft-points "${graft[@]}"
    "${PYTHON:-python3}" "${pack[@]}" --hybrid "$out/tezzos.iso"
    (cd -- "$out" && sha256sum tezzos.iso > tezzos.iso.sha256)
    echo "x64 ISO $out/tezzos.iso"
fi
if ((run)); then
    qemu-system-x86_64 -machine q35 -cpu max -m 512M -cdrom "$out/tezzos.iso" -boot d -serial stdio -vga std
fi
