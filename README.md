# TEZZOS 0.1.0

TEZZOS is a freestanding x86-64 operating system written in TezzNative. The TEZZOS UEFI loader reads the higher-half TEZZ KERNAL ELF from the boot volume, prepares page tables, and hands the firmware memory map and framebuffer to the kernel. The hybrid ISO also supports legacy BIOS through Limine.

## Run TEZZOS

[Download the x64 ISO](https://tezznative.org/download/tezzos/0.1.0/tezzos-x64.iso) and [SHA-256 checksum](https://tezznative.org/download/tezzos/0.1.0/tezzos-x64.iso.sha256).

Open the x64 ISO in QEMU with a standard VGA display, then type `desktop` in TezzShell. Type a note and select **Save note** to store it at `/home/desktop-note.txt`. Select **Back to shell** or press **Esc** to return to the console. The file stays in memory for this boot session.

```sh
qemu-system-x86_64 -machine q35 -m 512M -cdrom build/tezzos.iso -boot d -serial stdio -vga std
```

Use `gpuinfo` for the detected PCI display controller and the actual framebuffer geometry. `tezz list` shows built-in tools available in the shell.
`version` and `cat /boot/kernel.info` report the active loader. To boot the UEFI path in QEMU, supply OVMF firmware as shown in the verifier command below. This release uses unsigned x64 UEFI boot media and is verified in QEMU.

## Build from source

Use the TezzNative v1.0.0 SDK with the freestanding GUI runtime sources, or the matching TezzNative source checkout. The kernel and UEFI loader build with TezzC, Clang, and LLD. ISO packaging uses Python 3 to create the EFI boot volume and xorriso to create the hybrid image. On Linux the build uses a native C compiler to build the bundled Limine BIOS installer.

| Platform | Kernel ELF | Hybrid x64 ISO |
| --- | --- | --- |
| Windows | `./build.ps1` | `./build.ps1 -Iso` |
| Linux or WSL | `bash build.sh` | `bash build.sh --iso` |

The scripts find the SDK automatically when TEZZOS is under a TezzNative source checkout. On Windows use `-SdkRoot` and optionally `-TezzC` to select another SDK or compiler. On Linux set `TEZZ_OS_SDK` and optionally `TEZZC`. Both builders write the ISO and its SHA-256 sidecar to the build directory. Use `-OutputDir` on Windows or `TEZZ_OS_BUILD_DIR` on Linux to choose a separate output directory.

The top-level build compiles `kernel/main.tn` with the x64 assembly emitter and links the freestanding `desktop/main.tn` lowering into the same ELF, `tezz-kernal.elf`. The module root is `lib/`; the kernel imports its operational shell and drivers from there.

`boot/uefi.tn` implements ELF validation, loading, page-table construction, and the kernel handoff. The firmware adapter opens `KERNAL.ELF` beside the `EFI` directory, obtains the GOP framebuffer, and provides the UEFI calls the loader needs. A short assembly entry switches page tables and transfers control to the kernel. The OS continues to use a RAM-backed filesystem after boot.

## Verify the desktop

The test verifies the active loader and TEZZOS release metadata, then checks the first frame, PIT interrupt delivery, editor input including Backspace, cursor movement, mouse activation, VFS save and reload, reopening the desktop, and return to the shell.

```sh
python scratch/test_uefi_vm.py build/tezzos.iso --out build/verify-bios
python scratch/test_uefi_vm.py build/tezzos.iso --out build/verify-uefi \
    --firmware /path/to/OVMF_CODE.fd --vars /path/to/OVMF_VARS.fd --usb --disk
```

The optional `--usb` flag runs with the i8042 controller disabled and adds a boot keyboard and mouse to QEMU's xHCI controller. `--disk` exposes the ISO as a disk through a temporary snapshot. The tool records guest serial logs, screenshots, and the tested ISO hash.

## Hardware and kernel scope

| Area | Implemented in TEZZOS | Further work |
| --- | --- | --- |
| Boot | x64 TEZZOS UEFI loader and Limine legacy BIOS fallback. | Secure Boot signing, physical firmware validation, and ARM64. |
| Display | Validated 32-bit RGB masks from GOP or Limine, a bitmap console, and retained TezzNative widgets. The desktop publishes damaged rectangles and uses its own backbuffer. | Physical display validation, display mode changes, and native GPU acceleration. |
| Input and timing | Interrupt-driven i8042 input with a polled fallback, serial input, and polled xHCI USB 2 boot keyboards and relative boot mice attached to root ports at boot. The PIT wakes the kernel when timer interrupts are available. | Physical USB validation, hubs, device reattachment, richer HID reports, and additional pointing devices. |
| Memory | Boot memory-map-based physical allocation, a kernel heap, and four-level kernel page mapping for MMIO. | Process address spaces, full memory protection, and multi-core support. |
| OS services | TezzShell and a RAM-backed VFS with basic ATA inspection. | Persistent filesystems, userspace scheduling and executable loading, networking, and external package installation. |
| Architecture | x86-64 kernel and x64 ISO. | Native ARM64 kernel port. |

Architectural details and the platform references are in [Desktop and hardware integration](docs/nova_desktop.md).
