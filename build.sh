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
for name in boot font interrupts; do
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
for source in "$out/desktop.c" desktop/platform.c drivers/xhci.c "$runtime"/{gui_scanout.c,gui_surface_heap.c,gui_bitmap_abi.c,hardware/common/minic.c}; do
    flags=(-fno-builtin)
    if [[ $source == "$out/desktop.c" ]]; then flags=(-fbuiltin -Dmain=nova_desktop_main); fi
    name=${source##*/}
    object=$out/${name%.c}.o
    "$clang" "${common[@]}" "${flags[@]}" -c "$source" -o "$object"
    objects+=("$object")
done
"$lld" -m elf_x86_64 -T tools/linker.ld "${objects[@]}" -o "$out/tezz-kernal.elf"
echo "TEZZ KERNAL x64 $out/tezz-kernal.elf"

if ((iso)); then
    efi_target=--target=x86_64-pc-windows-msvc
    "$compiler" buildir boot/uefi.tn "$out/uefi.c" --target hosted-c --freestanding
    efi_flags=("$efi_target" -std=c11 -O2 -flto -ffreestanding
        -mno-stack-arg-probe -fno-stack-protector -fno-unwind-tables -I "$runtime")
    "$clang" "${efi_flags[@]}" -Dmain=tezz_uefi_main -c "$out/uefi.c" -o "$out/uefi-core.obj"
    "$clang" "${efi_flags[@]}" -fno-builtin -c boot/uefi_platform.c -o "$out/uefi-platform.obj"
    "$clang" "$efi_target" -c boot/uefi_entry.s -o "$out/uefi-entry.obj"
    "$lld" -flavor link /nodefaultlib /subsystem:efi_application /entry:tezz_efi_entry /machine:x64 \
        /opt:ref "/out:$out/BOOTX64.EFI" "$out/uefi-core.obj" "$out/uefi-platform.obj" "$out/uefi-entry.obj"
    stage=$out/iso-x64
    mkdir -p -- "$stage/boot/limine" "$stage/EFI/BOOT"
    rm -f -- "$stage/boot/tezzos.elf" "$stage/boot/limine/limine-uefi-cd.bin"
    cp -- "$out/tezz-kernal.elf" "$stage/boot/tezz-kernal.elf"
    cp -- boot/limine.cfg "$stage/boot/limine/limine.conf"
    cp -- "$out/BOOTX64.EFI" "$stage/EFI/BOOT/"
    cp -- "$out/tezz-kernal.elf" "$stage/KERNAL.ELF"
    "${PYTHON:-python3}" tools/efi_image.py "$out/BOOTX64.EFI" "$out/tezz-kernal.elf" "$stage/boot/uefi.img"
    cp -- tools/limine/{limine-bios.sys,limine-bios-cd.bin} "$stage/boot/limine/"
    "${XORRISO:-xorriso}" -as mkisofs -b boot/limine/limine-bios-cd.bin -no-emul-boot \
        -boot-load-size 4 -boot-info-table --efi-boot boot/uefi.img \
        -efi-boot-part --efi-boot-image --protective-msdos-label "$stage" -o "$out/tezzos.iso"
    limine=${LIMINE:-$out/limine}
    if [[ -z ${LIMINE:-} ]]; then
        "${CC:-cc}" -O2 -std=c99 -D_FILE_OFFSET_BITS=64 tools/limine/limine.c -o "$limine"
    fi
    "$limine" bios-install "$out/tezzos.iso"
    (cd -- "$out" && sha256sum tezzos.iso > tezzos.iso.sha256)
    echo "x64 ISO $out/tezzos.iso"
fi
if ((run)); then
    qemu-system-x86_64 -machine q35 -m 512M -cdrom "$out/tezzos.iso" -boot d -serial stdio -vga std
fi
