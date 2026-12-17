# TEZZOS 0.1.25 (hardware test build)

TEZZOS is a freestanding x86-64 operating system written in TezzNative. The TEZZOS UEFI loader prepares page tables and hands the memory map and framebuffer to TEZZ KERNAL. The hybrid ISO also boots through the [TEZZOS BIOS loader](boot/bios.s). Both paths use the same kernel entry and boot information structure.

The [0.1.22 desktop](https://tezznative.org/download/tezzos/0.1.22/desktop.png) has framed windows, separate taskbar buttons, a larger pointer and padding around Terminal text. The input caret blinks every half second while Terminal has focus. The [network panel](https://tezznative.org/download/tezzos/0.1.22/network.png) separates Wi-Fi diagnostics from Ethernet. Both screenshots show QEMU.

### Testing 0.1.25

See the [workspace guide](docs/WORKSPACE_0.1.25.md) for Notes, Files, Settings, device import, locally approved SSH file exchange, the console interpreter and hardware checks. This is an experimental build. The desktop and network services still run in kernel space.

Build the current source with `powershell -ExecutionPolicy Bypass -File build.ps1 -Iso -UsbImage`. The public 0.1.22 images below predate these changes.

- **One USB image for boot and home.** Write the new 52 MiB `tezzos-usb.img` to a spare stick in raw mode. The second partition stores notes, files and settings. Back up the stick before imaging. Reimaging erases saved files. The hybrid ISO still needs a separate home volume for persistence.
- **Memory.** UEFI manages usable pages within the first 16 GiB of physical address space. BIOS uses the first 4 GiB. `free` shows the allocator totals and exact page counts. MiB figures are rounded down individually.
- **Diagnostics.** `net` includes successful SSH transmissions. `lsblk` and SSH `report` identify the home volume and show its last committed generation and payload size. See the [implementation plan](docs/IMPLEMENTATION_PLAN.md) for the release checks and later phases.

### Also included from 0.1.23

- Intel 8265 discovery now reconciles the primary channel advertised by the access point with the scan channel. Idle links send keepalives. WPA2 and WPA3 Personal can renew group keys. Check `wifi` for idle probes, group renewals and any disconnect reason reported by the access point.
- [Read-only SSH diagnostics](docs/tezz_desktop.md#ssh-diagnostics) are off by default. Run `ssh on` locally and use [the client helper](tools/tezz_ssh.py) from a second computer on the same trusted LAN. This is experimental kernel code.

### What's new in 0.1.22

- **Join Wi-Fi from the desktop.** Press **F6**, open **Wi-Fi** and select a network. Enter the password if prompted and click **Connect**. The popup shows signal strength, security, connection progress and the assigned IPv4 address. Open, WPA2 Personal and WPA3 Personal networks are supported experimentally. Protected networks require AES-CCMP.
- **Intel 8265 channel timing.** The driver waits for the matching firmware start notification before sending authentication frames. It retries a missed or denied reservation up to twice. The Latitude 5480 reached [association and DHCP](docs/tezz_desktop.md#intel-8265-discovery) on Airtel. The POCO F7 hotspot and longer idle periods need a retest.

## Run TEZZOS

- Earlier 0.1.22 test release. [UEFI USB image, 48 MiB](https://tezznative.org/download/tezzos/0.1.22/tezzos-usb.img) · [SHA-256](https://tezznative.org/download/tezzos/0.1.22/tezzos-usb.img.sha256). One FAT32 partition with a self-contained unsigned EFI loader.
- Desktop test image 0.1.22, unsigned. [x64 ISO](https://tezznative.org/download/tezzos/0.1.22/tezzos-x64.iso) · [SHA-256](https://tezznative.org/download/tezzos/0.1.22/tezzos-x64.iso.sha256)

Write the raw image to a spare USB with an imaging tool. Writing replaces the contents of the selected USB. Select the UEFI USB entry via the one-time boot menu. The 0.1.22 test images require firmware that accepts unsigned EFI applications. For BIOS boot, write the entire ISO in raw (DD) mode. BIOS requires x86-64, extended disk reads, E820 memory reporting and VBE 1024×768 at 32 bits per pixel. BIOS boots directly into normal mode.

For the Latitude 5480 retest, choose **1** and leave the pendrive connected. Press **F6** and click **Wi-Fi** or press **Enter** to start discovery. Check the pointer and blue dot beside the clock. Press **F6** again to close the popup. **2** provides an offline fallback. The [USB mouse issue](docs/usb_mouse_latitude_5480.md) is deferred.

At the UEFI menu, press **1** for normal startup (automatic after three seconds), **2** for safe desktop, or **3** for recovery Terminal. Options 2 and 3 poll PS/2 and direct xHCI USB input with RAM storage and networking off. Type `desktop` in Terminal to start the safe GUI. **4** keeps a minimal PS/2 keyboard path if USB initialization fails. [Laptop retest steps](docs/tezz_desktop.md#laptop-retest).

Normal startup opens Notes on a supported framebuffer. Open the app menu at the lower left or press **F1** for Terminal, **F2** for Settings, **F3** for Notes, **F4** for Files, **F5** for Browser or **F6** for the network panel. Use **Alt+Tab** to switch apps and **Esc** to minimize the current view or cancel a drag. Terminal runs TezzShell in a window. Use the wheel, Page Up and Page Down to browse history. Type `desktop` or `exit` to hide Terminal. The Start menu asks for a second click before restarting.

The desktop favors quick input on software-rendered displays. Moving a window draws an outline by default. Select live dragging in Settings to see window contents during the move. [Desktop controls and test results](docs/tezz_desktop.md#desktop-controls).

Browser is a TezzNative text reader for small pages. Press **Ctrl+L**, enter an `https://` or `http://` URL and press Enter. [HTTPS](vendor/TLS.md) requires a DNS hostname, a UTC hardware clock and RDRAND. The client supports TLS 1.2. Use public test data only. The reader recognizes limited CSS and literal document.write calls. General JavaScript and an application sandbox are unavailable.

Press **Ctrl+S** or select **Save note** to store a note at `/home/desktop-note.txt`. Choose normal boot and check for `TEZZFS USB` in `lsblk` before relying on the new stick. Settings also saves wallpaper, activity light and dragging preferences in `/home/.tezz-settings` on a mounted volume.

Run `net` for Ethernet and DHCP status. The emulated Intel 82540EM passed DHCP and reconnect tests. For Intel I219, plug in a cable and run `net connect` in **F1** Terminal or select **Enable Ethernet** with **F6**, **Tab**, **Enter**. Run `net` to check the lease and `net off` to disconnect. Without a wired link the driver waits before resetting the adapter. The I219-LM (8086:15D7) driver needs a physical test. Run `wifi` for inventory or `wifi check` for an optional read-only radio diagnostic. On an Intel 8265 with disabled PCI memory decoding, run `wifi prepare`, wait a second, then run `wifi` to see the controller result. Use `wifi off` to release the hardware. Repeating preparation preserves a ready controller. The optional [wifi init test](docs/tezz_desktop.md#intel-8265-initialization-test) attempts to load and start the bundled Intel initialization firmware on the reported Latitude card and then stops it. The test now handles a stopped controller and reports `CSR_RESET` before and after recovery. Use `wifi scan` for the separate discovery path. Run `wifi` for the numbered results and `wifi join N` to connect. See the [hardware retest guide](docs/tezz_desktop.md#laptop-retest).

```sh
qemu-system-x86_64 -machine q35 -m 512M -cdrom build/tezzos.iso -boot d -serial stdio -vga std -netdev user,id=lan,restrict=on -device e1000,netdev=lan
```

Use `gpuinfo` for the detected PCI display controller and the actual framebuffer geometry. `tezz list` shows built-in tools available in the shell.
`version` and `cat /boot/kernel.info` report the active loader. To boot the UEFI path in QEMU, supply OVMF firmware as shown in the verifier command below.

## Build from source

Use the [matching TezzNative source checkout](https://github.com/TezzCorp-Pvt-Ltd/TezzNative/tree/23122981073c2b1f8cffebc0b6ff213d19d2571c) with the freestanding GUI runtime and the new `bare_net` and `bare_http` modules. Older SDKs without these modules cannot build this release. The kernel and UEFI loader build with TezzC, Clang, and LLD. ISO packaging uses Python 3 to create the EFI boot volume and xorriso to create the hybrid image. The BIOS stage uses the same Clang and LLD toolchain.

| Platform | Kernel ELF | Hybrid x64 ISO |
| --- | --- | --- |
| Windows | `./build.ps1` | `./build.ps1 -Iso` |
| Linux or WSL | `bash build.sh` | `bash build.sh --iso` |

On Windows, add `-UsbImage` to `build.ps1` to produce both `tezzos.iso` and `tezzos-usb.img`. The [TezzNative image writer](tools/uefi_usb.tn) builds a regular file and never selects a physical drive.

The scripts find the SDK automatically when TEZZOS is under a TezzNative source checkout. On Windows use `-SdkRoot` and optionally `-TezzC` to select another SDK or compiler. On Linux set `TEZZ_OS_SDK` and optionally `TEZZC`. Both builders write the ISO and its SHA-256 sidecar to the build directory. Use `-OutputDir` on Windows or `TEZZ_OS_BUILD_DIR` on Linux to choose a separate output directory.

The top-level build compiles `kernel/main.tn` with the x64 assembly emitter and links the freestanding `desktop/main.tn` lowering into the same ELF, `tezz-kernal.elf`. The module root is `lib/`; the kernel imports its operational shell and drivers from there.

`boot/uefi.tn` implements ELF validation, loading, page-table construction, and the kernel handoff. The ISO's standard UEFI image reads `KERNAL.ELF` from its boot volume. The signed UEFI image carries the same ELF in its signed PE payload. A short assembly entry switches page tables and transfers control to the kernel.

## Secure Boot

The signed UEFI image requires the TEZZOS public certificate in the firmware's allowed signature database (`db`). Keep the platform's existing trust keys when adding the certificate on a machine you administer. The release certificate is a TEZZOS signing certificate, so a stock firmware configuration may require enrollment before the signed image boots. Enrollment procedures depend on the firmware. [UEFI image authorization](https://uefi.org/specs/UEFI/2.10_A/32_Secure_Boot_and_Driver_Signing.html).

The loader uses its embedded kernel when the firmware authenticates the image. A loader built for an external kernel refuses to hand off when Secure Boot is active. Legacy BIOS boot does not provide UEFI Secure Boot.

To build with your own signing identity on Linux or WSL, install `sbsign` and `sbverify` and provide the corresponding PEM files.

```sh
TEZZ_OS_BUILD_DIR=build/signed \
  TEZZOS_SIGNING_KEY=/secure/path/db.key \
  TEZZOS_SIGNING_CERT=/secure/path/db.pem bash build.sh --iso
```

The verifier accepts `--secure-boot` with Secure Boot-capable OVMF firmware and a writable vars template already provisioned with a platform key and the signing certificate in `db`. It checks for Secure Boot in the guest and supports rejection cases.

For a physical x64 boot, copy the ISO to a spare USB drive as a disk image, then select the corresponding UEFI USB entry from the machine's one-time boot menu. On the signed path, keep Secure Boot enabled and look for `TEZZOS: UEFI Secure Boot active` in the boot output. Check `version`, `gpuinfo`, and desktop input before recording a hardware pass. The previous 0.1.0 image reached the desktop via UEFI on an i5-6300U laptop with a 1366 by 768 framebuffer and PS/2 input. Restart failed there. The 0.1.22 image needs a physical retest.

## Persistent home directory

TEZZFS v1 mounts `/home` from a marked volume on a SATA/AHCI disk or supported xHCI USB storage with 512-byte logical sectors. The kernel looks on AHCI first. The 0.1.25 UEFI USB image includes a 4 MiB TEZZFS partition with a **1 MiB unencrypted snapshot limit**, including file metadata. Keep the drive connected through shutdown. Use a spare USB without sensitive data. Without a recognized volume, `/home` runs in RAM. A new TEZZFS volume starts empty. Ordinary disks without the format marker are left untouched.

```sh
python tools/tezzfs_image.py build/home.img
qemu-system-x86_64 -machine q35 -m 512M -cdrom build/tezzos.iso -boot d -serial stdio -vga std \
  -drive if=none,format=raw,cache=writeback,id=home,file=build/home.img \
  -device ide-hd,bus=ide.4,drive=home
```

Use `sync` to commit shell changes. **Save note**, `shutdown`, and `reboot` also commit a mounted home volume. Only the contents of `/home` are persistent.

TEZZFS alternates between two checksummed snapshots of up to 1 MiB each. It writes the inactive payload, flushes it, reads it back and verifies its CRC before writing the new header. After a second flush it checks the header CRC, generation, size, entry count and payload checksum before switching the active slot. The disk format stays at v1. A failed commit leaves the previous slot available. If the last flush or read fails, the outcome of the new write is uncertain until remount.
[TEZZFS format](docs/tezzfs.md).

```sh
python scratch/test_tezzfs_vm.py build/tezzos.iso build/home.img --out build/verify-tezzfs
```

Use a fresh output directory and an empty test volume. The verifier copies the volume and records two successive guest commits. It then cold-boots copies with a partial payload, a complete payload under the old header, and a header missing its final CRC update. The first two recoveries must leave the disk byte-identical. The third must allow a new commit that survives another cold boot. These scenarios simulate interrupted disk writes on QEMU Q35 SATA/AHCI. Physical power-loss behavior remains unverified.

For the signed image, pass `--firmware` and `--vars` with a matching Secure Boot firmware and enrolled variable store. Add `--desktop-volume` with the image saved by the desktop test to check the note on a separate cold boot. See the [release test record and image digests](https://tezznative.org/download/tezzos/0.1.0/release.json).

## Verify the desktop

The [0.1.22 verification record](https://tezznative.org/download/tezzos/0.1.22/release.json) lists the tested paths. The desktop suite checks GUI startup, the timer, editor input, drag and resize, window switching, VFS save and readback, repeated clear, scrolling and display reporting. Add `--ethernet --restart` for DHCP link recovery and a complete guest reboot or `--inventory --menu-restart` for an unsupported PCI device and the two-click menu command.

```sh
python scratch/test_uefi_vm.py build/tezzos.iso --out build/verify-bios
python scratch/test_uefi_vm.py build/tezzos.iso --out build/verify-uefi \
    --firmware /path/to/OVMF_CODE.fd --vars /path/to/OVMF_VARS.fd --usb --disk
```

### USB boot and physical test report

Use `--usb-storage` to boot the hybrid image from an emulated USB stick.
`--usb` independently selects an xHCI keyboard and mouse. The verifier uses
a temporary disk overlay and a private copy of the UEFI variables.

```sh
python scratch/test_uefi_vm.py build/tezzos.iso --out build/usb-bios --usb-storage --usb
python scratch/test_uefi_vm.py build/tezzos.iso --out build/usb-uefi --usb-storage --usb \
    --firmware /path/to/OVMF_CODE.fd --vars /path/to/OVMF_VARS.fd
```

For a physical test use an x86-64 machine and its one-time boot menu.
If firmware rejects the standard image, record the exact message. The
standard release is unsigned. Leave firmware keys and internal disks alone.

| Check | What to report |
| --- | --- |
| Boot | PC model, USB entry, firmware mode, last visible message and `version` output |
| Display | `gpuinfo` output, resolution and any clipping or corruption |
| Input | In Notes type and erase text, and use the mouse to drag a window |
| Files | Save a test note, press F1 and run `cat /home/desktop-note.txt`. Report the text and any TEZZFS mount message |
| Restart | Run `reboot`, select the USB again and report whether the desktop returns |

On the 0.1.25 USB image, check `lsblk` before and after saving. Confirm the snapshot
generation advances and the note reappears after a cold boot. If you see
`Session memory`, changes last until shutdown. Safe mode deliberately runs in RAM.

The optional `--usb` flag runs with the i8042 controller disabled and adds a boot keyboard and mouse to QEMU's xHCI controller. `--disk` exposes the ISO as a disk through a temporary snapshot. The tool records guest serial logs, screenshots, and the tested ISO hash.

## Hardware and kernel scope

| Area | Implemented in TEZZOS | Further work |
| --- | --- | --- |
| Boot | TEZZOS x64 UEFI and BIOS loaders. Earlier owner-enrolled Secure Boot tests used 0.1.0. | Physical firmware validation and ARM64. |
| Display | Validated 32-bit RGB masks from GOP or VBE, a bitmap console, and retained TezzNative widgets. The desktop publishes damaged rectangles and uses its own backbuffer. | Physical display validation, display mode changes, and native GPU acceleration. |
| Input and timing | Interrupt-driven i8042 input, bounded polling, optional serial input, xHCI root-port keyboards and relative mice. Hotplug produces a desktop notice and a PC speaker chime. | Physical USB and speaker validation, hubs and richer HID reports. |
| Memory | Boot memory-map-based physical allocation, a kernel heap, and four-level kernel page mapping for MMIO. | Process address spaces, full memory protection, and multi-core support. |
| OS services | TezzShell, VFS, Files, Notes, Settings, text Browser, SATA/AHCI and experimental USB mass storage. | Physical USB persistence, NVMe, process isolation and executable loading. |
| Network | USB RNDIS and Intel 82540EM DHCPv4 in QEMU, CDC NCM in driver tests, PCI inventory and experimental I219 support. ARP, IPv4, DNS A, four TCP channels, link-local IPv6 and asynchronous HTTP and HTTPS GET. | Physical Wi-Fi validation, broader Ethernet coverage, routed IPv6, AAAA lookup and TLS 1.3. |
| Architecture | x86-64 kernel and x64 ISO. | Native ARM64 kernel port. |

Architectural details and the platform references are in [Desktop and hardware integration](docs/tezz_desktop.md).
