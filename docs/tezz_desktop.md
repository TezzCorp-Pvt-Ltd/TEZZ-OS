# TEZZOS desktop and hardware integration

## Laptop retest

Boot the unsigned 0.1.2 x64 image on the i5-6300U laptop. Use the same firmware mode as the previous test. No serial cable is required.

1. In Notes, type and edit text. Watch the small blue indicator beside the taskbar clock. If input stops, record whether the indicator keeps blinking and whether F1 opens Terminal. This helps distinguish a lost input stream from a stalled desktop.
2. Press F1 and run `usb`. Plug a USB mouse directly into the laptop, move it, then disconnect and reconnect it. Look for the notification and compare the counts from `usb`. A rising two-note sound uses the PC speaker. Machines that only route audio through an HD Audio codec may be silent. The driver supports boot-protocol mice on xHCI root ports. External hubs and some composite receivers need additional support.
3. Run `wifi` and `net`. Record the PCI subsystem ID and firmware status. For wired testing, connect Ethernet and check for a DHCP lease. The physical Intel I219-LM (8086:15D7) path is experimental. QEMU exercised DHCP reconnect with the Intel 82540EM.

The Intel 8265/8275 (8086:24FD) path identifies the controller and checks the bundled firmware container. TEZZOS still needs a native device transport, firmware upload, scanning, association and authentication before this radio can connect. Linux kernel modules depend on Linux kernel interfaces. Copying a module into the ISO cannot supply those interfaces.

The image contains the unmodified [Intel API 36 firmware](https://gitlab.com/kernel-firmware/linux-firmware/-/raw/main/intel/iwlwifi/iwlwifi-8265-36.ucode) and [Intel redistribution notice](../vendor/intel/LICENCE.iwlwifi-firmware). The firmware SHA-256 is `1336afcd028ed094d1fe33893c84c273bb5711be52970040344a75a12f276d56`.

## Event loop and drivers

The x86-64 TEZZ KERNAL starts from the ELF entry shared by the TEZZOS UEFI loader and Limine BIOS boot. It initializes x86 SSE state, installs a 64-bit IDT, and sets up the PIC and PIT. Interrupt entry saves general registers and floating-point state before dispatching to TezzNative. Idle waits use bounded pause instructions so polled USB input can recover if timer delivery stops. This may increase idle CPU usage. Serial and polling provide an input path when legacy interrupt delivery is unavailable.

The shared i8042 input queue separates keyboard and auxiliary bytes before decoding. Both decoded queues are available to TezzShell and the desktop. The USB driver maps the PCI xHCI controller into the active page tables, hands off from firmware ownership, and submits control and interrupt transfers through DMA rings. It accepts USB 2 boot keyboards and relative boot mice on root ports, including devices attached after boot. Disconnect releases held keys and buttons. The driver reclaims a device's DMA storage after the controller confirms that its slot is disabled. Input uses the same key and pointer events as i8042. Unsupported interfaces and unavailable controllers leave the other input transports usable.

The active loader supplies the framebuffer address, dimensions, pitch, and RGB masks. TEZZOS validates the mapping and converts XRGB pixels to the reported channel layout. Notes and System use retained XRGB surfaces. Terminal binds the console renderer to a third surface. The physical pointer bounds and display report stay tied to the boot framebuffer. The TezzNative compositor composites changed regions in window order into a kernel-owned scanout backbuffer. The physical allocator reserves the backbuffer and the GUI allocator arena separately from the shell heap. The desktop reads the kernel timer and routes input to the selected window, retaining pointer capture for title-bar drags and control presses. The cursor restores its old region when it moves and redraws when a window update touches it. The wallpaper is rasterized once and restored by damaged span. The terminal moves the text area in four-pixel steps at normal scale, rasterizing the incoming row once per line. Large wheel bursts can skip intermediate positions. Keyboard input settles a pending transition before painting.

The desktop starts after hardware initialization. The shell remains available in a recovery console when no usable framebuffer exists. F1 opens Terminal, F2 opens System and F3 opens Notes. Drag titles to move windows. Alt+Tab switches focus and Esc cancels a drag or minimizes the active window. Commands and the desktop share the kernel VFS and privilege level. Hiding a window preserves the app state.

The checked-in desktop glyphs cover printable ASCII in six sizes with four-bit coverage. Run `python desktop/generate-font /path/to/dejavu` with Pillow and DejaVu Sans 2.37 to regenerate them. The graphical shell uses the fixed-cell console font. The ISO runs without host font libraries.

The title bar also provides minimize and maximize controls. Alt+F9 minimizes the active window, and Alt+F10 toggles maximize. A minimized view keeps its contents and can be raised from the taskbar. A maximized window fills the available desktop area and retains its normal bounds for restore. The page allocator supplies each view's framebuffer, while the GUI arena serves its widget tree. Allocation failure leaves the current view usable.

The note editor saves under `/home`. With a TEZZFS volume mounted, Save commits the note to disk and the GUI can reopen it after reboot. Otherwise, the note is kept in RAM for the current session. Display and wireless diagnostics distinguish device discovery from a functioning driver.

The build produces an x64 hybrid ISO for BIOS and UEFI. `tools/make_usb.ps1 -Image` makes a disk image from a checksum-verified ISO. The `-Drive` path stages the x64 UEFI files on a selected non-system USB disk. `-Format` erases the selected USB volume and `-LegacyBios` writes the selected disk's legacy boot sector.

The QEMU checks attach input devices to an empty controller after the desktop starts and reconnect the keyboard and mouse while input is held. Native board boot and display modesetting still require physical validation. The xHCI path covers a single controller with direct root-port devices. USB hubs, touch, vendor GPU drivers, userspace isolation, persistent storage, and the native ARM64 port have separate acceptance work.

[Limine boot protocol](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md) ·
[Intel xHCI specification](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/extensible-host-controler-interface-usb-xhci.pdf)
