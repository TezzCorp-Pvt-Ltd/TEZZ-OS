# TEZZOS 0.1.35 on the Dell Latitude 5480

**Private hardware preview, sequence 42.** The installer USB is for UEFI startup and recovery. Keep it separate from any USB drive used to deliver updates. The ISO is for live testing.

## Start with a live test

1. Connect AC power, insert the installer and press F12 at the Dell logo. Select the UEFI USB drive and start the normal desktop. Stay in the live session to preserve the current SSD installation.
2. Open Terminal with F1. Run `version` and `gpuinfo`. Check the cursor mode and move the pointer over windows and screen edges. The C driver can use the Intel 1916 cursor plane only when the existing display and memory configuration permits. The desktop still renders in software on the Dell.
3. Run `bt`. If an HCI version appears, run `bt scan` near a known BLE advertiser. If either fails, run `usb` immediately and record the Intel step, opcode, status and USB completion. Discovery does not provide pairing or headset audio.
4. Check Wi-Fi, `sound test` and, if desired, `camera snap`. The last command saves a personal photo locally. Keep sharing off. The owner previously confirmed a tone and a saved camera frame on earlier builds.

## Try the desktop

- Press Alt+D to show the desktop. Drag an icon by its image and release. Positions last for the session. A long label may be clipped. Use Start or the dock to reopen apps.
- Open Settings with F2 and Notes with F3. Try Alt+Tab, Alt+Left or Alt+Right to tile windows, and Alt+F10 to toggle maximization. Use Ctrl+Alt+Left or Right in Browser to avoid the history shortcut. The apps share a cooperative event loop, so a long operation can delay other windows.
- In Notes use Ctrl+N for a new text file, Ctrl+O to choose a file in Files and Edit it, Ctrl+S to save, or Ctrl+Shift+S to enter a new filename in Files and choose Save as. Use Ctrl+F and Enter for repeated searches. Test editing multiple lines and reopening the saved file. This line editor supports up to 64 KiB per document and 511 bytes per editable line.
- Open Browser with F5. Check the styled welcome page and its script-generated message. The C reader handles a CSS subset including RGB colors and limited inline JavaScript including variables, integer arithmetic and document.write. External scripts, a full DOM and modern web applications remain unsupported.

## Choose the correct SSD path

**A fresh whole-disk installation destroys all partitions, including the current home and OS.** A USB test requires no installation.

- For an existing compatible native A/B system running 0.1.34 with the same preview key, start the SSD without the installer. Copy `tezzos-preview-0.1.35-42.tezupd` to the root of a separate FAT16 or FAT32 drive as `TEZZOS.UPD`. In Settings > Update select **Check USB for TEZZOS.UPD**, verify the release and choose **Install verified update**. Restart from the SSD and check the version and a saved note. Never use the installer itself as the package drive.
- A standalone 0.1.32 R2 installation cannot be converted by the kernel updater. For a fresh installation, boot the installer and select **F7 > Try / Install / Repair > Install on SATA disk**. Verify the exact model, serial and capacity using **Inspect disk**. Review the partition preview before any erase confirmation. See SETUP.md. After successful installation, shut down, remove the USB and boot the SSD. Save a note, run `sync`, then check it after a cold boot.
- After installing sequence 42, Settings > Update > Check for updates needs a newer compatible package signed by the trusted key. This preview has not been published online. The preview and production signing roots are separate. The updater replaces the kernel in the inactive slot and does not migrate the loader or disk format.

## Dell live USB results

On 18 December 2026 the Dell reported 0.1.35 via read-only SSH. The USB held the mounted home at snapshot 30. The Geonix 256 GB SATA SSD passed GPT validation with five partitions. It remained inventory-only with zero AHCI writes and zero command errors. This session did not exercise an SSD update.

- Intel 8265 Wi-Fi carried the SSH session. The embedded controller reported 89% and a decreasing charge while discharging.
- Intel 8087:0A2B reached Bluetooth scan completion with opcode 0x200C and status 0. The owner confirmed that the local scan saw at least one LE advertiser. Pairing and Bluetooth audio remain unavailable.
- The UVC driver reported a photo capture. The check did not read the image or verify persistence. One USB timeout and one command recovery were recorded. Neither counter increased on the next check.
- Intel 8086:1916 drove a 1366 x 768, 32-bit framebuffer. Rendering stayed in software. The hardware cursor did not activate. The current diagnostic does not identify the failed prerequisite. The owner reported clipping around desktop names or the taskbar on this build.
- Ethernet and HDA controllers enumerated. This does not test wired connectivity or sound playback in 0.1.35.

## Evidence and limits

Windows readback matched the full 52 MiB installer SHA-256 `22747fcff2ec4bddebbf51d61266b5c9f24b62a3250d24c7ba1dcf49920f62fd`. This check covers the written image, not unused space beyond it.

QEMU covered UEFI installation and repair, signed trial boot, failed trial fallback, a corrupt active slot, unconfirmed boot recovery and 34 MiB of persistent files across restart. A disposable native SSD running test sequence 41 accepted sequence 42 through Settings from a separate virtual FAT16 drive, booted slot B without USB and retained home. The desktop test recorded 1280 x 800 screenshots and checked saved text in Terminal. These tests do not establish physical SSD recovery, Bluetooth reliability, hardware acceleration or everyday stability.

For repeatable VM checks see scratch/test_desktop035_vm.py and scratch/test_ssd_settings_vm.py. Run each with --help for prerequisites and arguments. The desktop recorder requires Pillow.
