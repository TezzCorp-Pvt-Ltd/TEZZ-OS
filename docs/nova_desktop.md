# Nova desktop and hardware integration

The x86-64 Nova kernel starts from its Limine ELF entry. It initializes x86 SSE state, installs a 64-bit IDT, and sets up the PIC and PIT. Interrupt entry saves general registers and floating-point state before dispatching to TezzNative. The kernel verifies PIT delivery before using `hlt` for idle waits. Serial and polling provide an input path when legacy interrupt delivery is unavailable.

The shared i8042 input queue separates keyboard and auxiliary bytes before decoding. Both decoded queues are available to TezzShell and the desktop. The USB driver maps the PCI xHCI controller into the active page tables, hands off from firmware ownership, and submits control and interrupt transfers through DMA rings. It accepts USB 2 boot keyboards and relative boot mice on root ports, including devices attached after boot. Disconnect releases held keys and buttons. The driver reclaims a device's DMA storage after the controller confirms that its slot is disabled. Input uses the same key and pointer events as i8042. Unsupported interfaces and unavailable controllers leave the other input transports usable.

Limine supplies the framebuffer address, dimensions, pitch, and RGB masks. Nova validates the mapping and converts XRGB pixels to the reported channel layout. Each window uses `app_open_surface` with its own XRGB surface. The TezzNative compositor composites changed regions in window order into a kernel-owned scanout backbuffer. The physical allocator reserves the backbuffer and the GUI allocator arena separately from the shell heap. The desktop reads the kernel timer and routes input to the selected window, retaining pointer capture for title-bar drags and control presses. The cursor restores its old region when it moves and redraws when a window update touches it. Leaving the desktop frees its buffers and repaints the shell scrollback.

Run `desktop` in TezzShell to open Notes. F2 or the taskbar opens the System window. Drag the title bar to move a window and use Alt+Tab to switch between windows. Esc cancels an in-progress drag, closes System, or returns from Notes to the shell. Both windows run inside the kernel. The QEMU fixture checks overlap, window movement, focus isolation, and note persistence with PS/2 and xHCI devices.

Drag the lower-right handle to resize a window. The compositor draws an outline during the gesture and replaces the view's framebuffer only after release. Notes reflows its field and buttons while preserving the text and focus. Escape discards the proposed bounds. The BIOS and UEFI tests verify the outline, cancellation, redraw, and note persistence across a grow and shrink.

The note editor stores its contents in Nova's RAM filesystem. The GUI can reopen the saved note without rebooting. Display and wireless diagnostics distinguish device discovery from a functioning driver. Networking and remote package installation report unavailable until Nova has those services.

The build produces an x64 hybrid ISO for BIOS and UEFI. `tools/make_usb.ps1 -Image` makes a disk image from a checksum-verified ISO. The `-Drive` path stages the x64 UEFI files on a selected non-system USB disk. `-Format` erases the selected USB volume and `-LegacyBios` writes the selected disk's legacy boot sector.

The QEMU checks attach input devices to an empty controller after the shell starts and reconnect the keyboard and mouse while input is held. Native board boot and display modesetting still require physical validation. The xHCI path covers a single controller with direct root-port devices. USB hubs, touch, vendor GPU drivers, userspace isolation, persistent storage, and the native ARM64 port have separate acceptance work.

[Limine boot protocol](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md) ·
[Intel xHCI specification](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/extensible-host-controler-interface-usb-xhci.pdf)
