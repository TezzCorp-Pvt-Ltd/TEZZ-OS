# TEZZOS desktop and hardware integration

## Laptop retest

### Latitude 5480 input and desktop

Use the [single-partition USB image](https://tezznative.org/download/tezzos/0.1.5/tezzos-usb.img) for this test. The UEFI loader contains the same TEZZ KERNAL as the ISO. It does not need to open a separate kernel file on the USB. It prefers the console display, preserves compatible panel modes and tries lower resolutions in recovery. The 0.1.5 images are unsigned.

The Latitude reached Notes with a stationary pointer on option 1 in 0.1.4. Options 2 and 3 accepted keyboard input because they skipped both mouse drivers. The cause of the option 1 freeze is still unconfirmed.

1. Press F12 at the Dell logo and choose the **UEFI** entry for the USB. Press **2** at the TEZZOS menu. Move the touchpad, click Start, then test a wired USB mouse plugged directly into the laptop. Press F1 and run `mouse` and `usb`. Take a photo of the output if a device fails.
2. Choose **3** on another boot. Check pointer movement over Terminal, type `version` and then `desktop`. Both recovery paths use polled PS/2 and USB keyboard and mouse input, skip mass-storage attachment and leave networking off. The touchpad needs PS/2 compatibility. I2C-only touchpads still need a separate driver.
3. Choose **1** for the normal desktop. Test typing and pointer motion before connecting Ethernet. Intel USB platforms use polled input and the TSC clock to avoid dependence on legacy interrupt routing. The experimental I219 starts only when you choose Connect. Press F6 and Enter to try it. If the system stops responding, record whether this happened before or after Connect and whether the blue light next to the clock kept blinking.
4. If the USB probe itself stalls, choose **4** for a minimal built-in keyboard Terminal without USB or pointing-device initialization.

### Normal desktop checks

Repeat these checks on the Latitude or the previous i5-6300U laptop. No serial cable is required.

1. In Notes, type and edit text. Watch the small blue indicator beside the taskbar clock. If input stops, record whether the indicator keeps blinking and whether F1 opens Terminal. This helps distinguish a lost input stream from a stalled desktop.
2. Press F1 and run `usb`. Plug a USB mouse directly into the laptop, move it, then disconnect and reconnect it. Look for the notification and compare the counts from `usb`. A rising two-note sound uses the PC speaker. Machines that only route audio through an HD Audio codec may be silent. The driver supports boot-protocol mice on xHCI root ports. External hubs and some composite receivers need additional support.
3. Run `wifi` and `net`. Record the PCI subsystem ID and firmware status. For wired testing, connect the cable, select Connect in the network panel and check for a DHCP lease. The physical Intel I219-LM (8086:15D7) path is experimental. QEMU exercised DHCP reconnect with the Intel 82540EM.

4. Press F6. If a lease is present, disconnect and reconnect with Enter. Check whether the IP address, gateway and DNS reappear. Open Browser with F5, press Enter to load the default HTTP page and immediately switch back to Notes to check typing.
5. Try moving a window in outline and live modes. Leave the activity light on for freeze reports. Record the mode, input device, last action and whether the clock advances.

The Intel 8265/8275 (8086:24FD) path identifies the controller and checks the bundled firmware container. TEZZOS still needs a native device transport, firmware upload, scanning, association and authentication before this radio can connect. Linux kernel modules depend on Linux kernel interfaces. Copying a module into the ISO cannot supply those interfaces.

The image contains the unmodified [Intel API 36 firmware](https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/intel/iwlwifi/iwlwifi-8265-36.ucode) and [Intel redistribution notice](../vendor/intel/LICENCE.iwlwifi-firmware). The firmware SHA-256 is `1336afcd028ed094d1fe33893c84c273bb5711be52970040344a75a12f276d56`.

## Desktop controls

| Key | App | Try it |
| --- | --- | --- |
| F1 | Terminal | Type `version`, `clear` twice and `net`. Scroll with the wheel or Page Up and Page Down. |
| F2 | Settings | Choose a solid or wave wallpaper, toggle the activity light and switch between outline and live dragging. Settings persist on a mounted TEZZFS home volume. RAM-only sessions reset on reboot. |
| F3 | Notes | Edit a single line of up to 511 bytes. Use Ctrl+S and check `cat /home/desktop-note.txt` in Terminal. The note survives reboot only with a mounted TEZZFS home volume. |
| F4 | Files | Navigate folders, preview a text file or create a file or folder. Enter in the name field creates a file. Names take 1–31 bytes. Confirm a deletion before it takes effect. |
| F5 | Browser | Ctrl+L selects the address. Enter opens it, Esc stops a request and Alt+Left or Alt+Right navigates history. Click a link row to follow it. |
| F6 | Network | Click the taskbar network indicator or press F6. Toggle wired networking with Enter. Wi-Fi shows hardware status only. |

Use Ctrl+A, Ctrl+C and Ctrl+V to transfer text between editor fields. Try copying a short note into the Files name field, creating a file and verifying its name with `ls /home`.

## Responsiveness and networking

The event loop services network timers while a page is loading. It limits input batches to 64 events with a time check every eight events and drains at most eight frames per network poll. Outline dragging updates thin edges during motion. The terminal tracks changed text rows and the compositor trims unchanged pixels before scanout.

In one QEMU q35 software-display comparison, the host injected 24 keys per app through QMP. For each key it timed the first changed pixel region in repeated screen captures. Times include host scheduling and screenshot overhead. The p95 is the 23rd sorted sample. These figures cannot predict input latency on a physical laptop.

| App | 0.1.2 median / p95 | 0.1.3 median / p95 |
| --- | --- | --- |
| Terminal | 28.80 / 31.24 ms | 15.74 / 29.27 ms |
| Notes | 16.04 / 29.45 ms | 15.56 / 17.35 ms |

The [freestanding network modules](https://github.com/TezzCorp-Pvt-Ltd/TezzNative/blob/c81be82623787feefbd811c77a02ef443f72e48b/docs/FREESTANDING_NETWORK.md) use kernel Ethernet frames and monotonic milliseconds. Only one HTTP exchange runs at a time. The 64 KiB limit includes the headers. The browser lays out basic HTML as text with printable ASCII glyphs. It supports a limited set of type, class, ID and inline CSS rules for text, whitespace, visibility and alignment. Scripts stay inert. There is no TLS, general CSS layout or process isolation. The transport has four TCP channels and link-local IPv6. Browser uses channel zero. Use test pages without private data.

Run `tezzc run scratch/test_native_network.tn --bc` from the TEZZOS checkout to exercise parsing without a NIC. For a QEMU end-to-end test, use an e1000 adapter and user networking on a test machine. The restricted network in the README allows DHCP but blocks external browsing. With a local HTTP test server on the host loopback interface at port 18089 and unrestricted QEMU user networking, open `http://10.0.2.2:18089/`. Check that a redirect to a chunked HTML page loads, follow a link, then start a four-second delayed response. Press F1 and run `version` before the page completes.

## 0.1.5 verification

The [release record](https://tezznative.org/download/tezzos/0.1.5/release.json) separates the x64 ISO and USB checks. QEMU emulates the display and network interface. A successful run does not establish that the Latitude panel, firmware, I219 or Intel 8265 works. The current desktop still composites in software, and all built-in apps share kernel privileges.

With QEMU VGA requesting 1366 × 768, OVMF reported a pitch of 5464 bytes but the captured display was 1360 pixels wide. That combination produced diagonal bands. The loader now prefers an aligned alternative when available. The same QEMU test selected 1280 × 800 and showed readable Terminal output with COM1 disabled. This is one reproducible display fault. The cause of the original physical black screen remains unconfirmed.

Add `--panel-1366 --usb-storage` to the UEFI verifier command with `tezzos-usb.img` to compare the kernel's reported geometry with the captured frame and exercise the desktop. Run the UEFI USB verifier separately with `--recovery 2`, `--recovery 3` and `--recovery 4`. Repeat 2 and 3 with `--usb` to disable PS/2 and exercise xHCI alone. For normal startup add `--intel-usb` to exercise polling with a virtual Intel USB controller. The USB image path does not require the host USB drive.

Run these checks in the TEZZ-OS directory with the matching SDK.

```sh
tezzc run scratch/test_native_network.tn --bc
tezzc run scratch/test_network_channels.tn --bc
tezzc run scratch/test_browser.tn --bc
tezzc run scratch/test_wireless.tn --bc
```

## Event loop and drivers

The x86-64 TEZZ KERNAL starts from the ELF entry shared by the TEZZOS UEFI loader and Limine BIOS boot. It initializes x86 SSE state, installs a 64-bit IDT, and sets up the PIC and PIT. Interrupt entry saves general registers and floating-point state before dispatching to TezzNative. Idle waits use bounded pause instructions so polled USB input can recover if timer delivery stops. This may increase idle CPU usage. Serial and polling provide an input path when legacy interrupt delivery is unavailable.

The shared i8042 input queue separates keyboard and auxiliary bytes before decoding. Both decoded queues are available to TezzShell and the desktop. The USB driver maps the PCI xHCI controller into the active page tables, hands off from firmware ownership, and submits control and interrupt transfers through DMA rings. It accepts USB 2 boot keyboards and relative boot mice on root ports, including devices attached after boot. Disconnect releases held keys and buttons. The driver reclaims a device's DMA storage after the controller confirms that its slot is disabled. Input uses the same key and pointer events as i8042. Unsupported interfaces and unavailable controllers leave the other input transports usable.

The active loader supplies the framebuffer address, dimensions, pitch, and RGB masks. TEZZOS validates the mapping and converts XRGB pixels to the reported channel layout. Notes, Settings, Files and Browser use retained XRGB surfaces. Terminal binds the console renderer to a third surface. The physical pointer bounds and display report stay tied to the boot framebuffer. The TezzNative compositor composites changed regions in window order into a kernel-owned scanout backbuffer. The physical allocator reserves the backbuffer and the GUI allocator arena separately from the shell heap. The desktop reads the kernel timer and routes input to the selected window, retaining pointer capture for title-bar drags and control presses. The cursor restores its old region when it moves and redraws when a window update touches it. The wallpaper is rasterized once and restored by damaged span. The terminal moves the text area in four-pixel steps at normal scale, rasterizing the incoming row once per line. Large wheel bursts can skip intermediate positions. Keyboard input settles a pending transition before painting.

The desktop starts after hardware initialization. The shell remains available in a recovery console when no usable framebuffer exists. F1 opens Terminal, F2 opens Settings and F3 opens Notes. Drag titles to move windows. Alt+Tab switches focus and Esc cancels a drag or minimizes the active window. Commands and the desktop share the kernel VFS and privilege level. Hiding a window preserves the app state.

The checked-in desktop glyphs cover printable ASCII in six sizes with four-bit coverage. Run `python desktop/generate-font /path/to/dejavu` with Pillow and DejaVu Sans 2.37 to regenerate them. The graphical shell uses the fixed-cell console font. The ISO runs without host font libraries.

The title bar also provides minimize and maximize controls. Alt+F9 minimizes the active window, and Alt+F10 toggles maximize. A minimized view keeps its contents and can be raised from the taskbar. A maximized window fills the available desktop area and retains its normal bounds for restore. The page allocator supplies each view's framebuffer, while the GUI arena serves its widget tree. Allocation failure leaves the current view usable.

The note editor saves under `/home`. With a TEZZFS volume mounted, Save commits the note to disk and the GUI can reopen it after reboot. Otherwise, the note is kept in RAM for the current session. Display and wireless diagnostics distinguish device discovery from a functioning driver.

The build produces an x64 hybrid ISO for BIOS and UEFI. `tools/make_usb.ps1 -Image` makes a disk image from a checksum-verified ISO. The `-Drive` path stages the x64 UEFI files on a selected non-system USB disk. `-Format` erases the selected USB volume and `-LegacyBios` writes the selected disk's legacy boot sector.

The QEMU checks attach input devices to an empty controller after the desktop starts and reconnect the keyboard and mouse while input is held. Native board boot and display modesetting still require physical validation. The xHCI path covers a single controller with direct root-port devices. USB hubs, touch, vendor GPU drivers, userspace isolation, persistent storage, and the native ARM64 port have separate acceptance work.

[Limine boot protocol](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md) ·
[Intel xHCI specification](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/extensible-host-controler-interface-usb-xhci.pdf)
