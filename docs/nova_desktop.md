# Nova desktop and hardware integration

The x86-64 Nova kernel starts from its Limine ELF entry. It initializes x86 SSE state, installs a 64-bit IDT, and sets up the PIC and PIT. Interrupt entry saves general registers and floating-point state before dispatching to TezzNative. The kernel verifies PIT delivery before using `hlt` for idle waits. Serial and polling provide an input path when legacy interrupt delivery is unavailable.

The shared i8042 input queue separates keyboard and auxiliary bytes before decoding. Both decoded queues are available to TezzShell and the desktop. The USB driver maps the PCI xHCI controller into the active page tables, hands off from firmware ownership, and submits control and interrupt transfers through DMA rings. It accepts USB 2 boot keyboards and relative boot mice connected to root ports at boot. Input is normalized into the same key and pointer events. Unsupported interfaces and unavailable controllers leave the other input transports usable.

Limine supplies the framebuffer address, dimensions, pitch, and RGB masks. Nova validates the mapping and converts XRGB pixels to the reported channel layout. The desktop uses `app_open_surface` with a kernel-owned backbuffer. The physical allocator reserves the backbuffer and the GUI allocator arena separately from the shell heap. The desktop reads the kernel timer, translates the input queues into GUI events, and presents each damaged rectangle. The cursor restores its old region from the backbuffer. Leaving the desktop frees its buffers and repaints the shell scrollback.

The note editor stores its contents in Nova's RAM filesystem. The GUI can reopen the saved note without rebooting. Display and wireless diagnostics distinguish device discovery from a functioning driver. Networking and remote package installation report unavailable until Nova has those services.

The build produces an x64 hybrid ISO for BIOS and UEFI. `tools/make_usb.ps1 -Image` makes a disk image from a checksum-verified ISO. The `-Drive` path stages the x64 UEFI files on a selected non-system USB disk. `-Format` erases the selected USB volume and `-LegacyBios` writes the selected disk's legacy boot sector.

Native board boot and display modesetting still require physical validation. The xHCI path covers a single controller with direct root-port devices. USB hubs, dynamic device discovery, touch, vendor GPU drivers, userspace isolation, persistent storage, and the native ARM64 port have separate acceptance work.

[Limine boot protocol](https://github.com/limine-bootloader/limine-protocol/blob/trunk/PROTOCOL.md) ·
[Intel xHCI specification](https://www.intel.com/content/dam/www/public/us/en/documents/technical-specifications/extensible-host-controler-interface-usb-xhci.pdf)
