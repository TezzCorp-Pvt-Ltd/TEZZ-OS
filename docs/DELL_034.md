# TEZZOS 0.1.34 for the Dell Latitude 5480

**Local development preview, sequence 40.** The owner heard the HDA test tone on the preceding build. That build detected the webcam but failed to capture a frame. The Bluetooth controller rejected initialization. The changes in this preview target those two failures. They still need confirmation on this laptop.

## Choose your media

| File | Use |
| --- | --- |
| `tezzos-installer.img` | Raw UEFI image for a spare USB stick. Start here to try the desktop. |
| `tezzos.iso` | Live image for a VM. It lacks the factory USB payload for SSD installation. |
| `tezzos-preview-0.1.34-40.tezupd` | Signed kernel package for compatible systems below sequence 40 that trust the same key. Keep this separate from the installer. |

If the SSD still runs **0.1.32 R2**, Settings cannot convert its standalone loader and TEZZFS2 layout. **0.1.33** supports compatible online updates. This local preview has not been published to that feed. The manual USB package button starts with **0.1.34** and accepts a later release. See [USB updates](USB_UPDATES.md). A package cannot update itself.

## Try it without installing

1. Extract the archive. Check the SHA-256 of `tezzos-installer.img` with `Get-FileHash .\tezzos-installer.img`. Expect `5015cbd92b874ac1c298b2ca9eb8e85afade84304e169715c6a5d61244b79904`.
2. Use a **spare blank** USB stick. Writing the image overwrites that drive. Keep the current recovery stick. From the extracted directory in administrator PowerShell, first run the checks below. Identify the spare USB by model, serial and size. Replace N with its disk number. Review the dry run before using the last command. The tool requires an eligible empty disk and reads back the written image.

~~~powershell
.\tools\setup_usb.ps1 -Image .\tezzos-installer.img -CheckImage
.\tools\setup_usb.ps1 -Image .\tezzos-installer.img
.\tools\setup_usb.ps1 -Image .\tezzos-installer.img -DiskNumber N -WhatIf
.\tools\setup_usb.ps1 -Image .\tezzos-installer.img -DiskNumber N
~~~

3. Eject after verification. Decline any Windows request to format the second partition. Connect the Dell to power. Insert the stick, turn on and tap **F12**. Choose the UEFI USB entry and the normal desktop. Choose **Try TEZZOS** if prompted. Skip USB enrollment, SSD installation, repair and updates on this stick.
4. Check `version` for 0.1.34, then `lsblk` and `df` for the mounted home. The live session has a separate home. Keep important files off the test system.

## Test the changes

| Check | Action | Evidence to look for |
| --- | --- | --- |
| Bluetooth | Run `bt` first, then `bt scan` or **Settings → Devices → Scan Bluetooth LE**. | An HCI version and a count of nearby advertisers. Zero can mean no nearby device is advertising. The first request may take several seconds while the controller loads firmware. |
| Camera | Aim at a non-sensitive subject. Run `camera` and then `camera snap` or use **Settings → Devices → Take and save photo**. | A single file at `/home/camera.jpg`. Move any existing file first. Check the image on a trusted viewer. Only run `sync` if you want to keep it on the mounted home. |
| Audio | Set **Settings → Display / WAV** to a low volume. Attach a separate FAT16/32 stick containing a small `TONE.WAV` file in its root. Run `usb import` and select the WAV under `/home/USB` in Files. Choose **Play**, then **Stop**. | Clear audio beyond six seconds and working stop. Terminal equivalents are `sound volume 20`, `sound play /home/USB/TONE.WAV` and `sound stop`. Match the imported filename. Use PCM mono or stereo, 8 or 16 bits, 8 to 96 kHz, under 8 MiB for USB import. |
| Wi-Fi | Press **F6**, join a WPA2 hotspot and check `net`. Briefly interrupt the signal, then restore it. | After sustained silence and failed probes the driver makes one retry for the same access point. Check for a new handshake and a working DHCP lease. Power cycling a phone hotspot may change its network identity. Manual disconnect and reboot clear the retry key. |
| Ethernet | Attach a cable, run `wifi off`, `net connect` and `net`. | Verify the Ethernet adapter, a DHCP lease and actual network traffic. A PCI listing alone proves only detection. |
| Storage | Shut down with the USB attached. Remove it after power-off, then start the SSD. | The previous version, profile and a previously saved note should still be there. |

For a Bluetooth or camera failure, run `usb` immediately and retain the AV step, opcode, status and USB completion code. Do not share private photos, passwords or keys. If a transfer times out, wait for the device to reappear before retrying.

## What the tests cover

QEMU covered UEFI installation and repair on disposable media, 34 MiB of persistent files across restart, A/B trials, fallback and recovery, an upgrade from sequence 39 to 40 and rollback to A. The offline Settings test used a sequence 39 development fixture with the new USB reader and a second virtual FAT16 stick. It tested review, cancel, recheck, install and confirmation. It does not imply that the original 0.1.33 desktop has this button.

Virtual audio playback covered a stereo test tone and a seven-second resampled WAV. Virtual Ethernet supported DHCP, SSH and downloads. Simulated USB tests covered Bluetooth event routing, firmware framing and multi-transaction camera capture. The virtual display comparison covered VMware SVGA II and standard VGA. A separate virtual SATA test started the OS 20 consecutive times with fresh firmware variables and no USB. Each start after the first read the previous file, then wrote and synced a new value. This does not cover physical power cycles.

## Daily-use limits

Intel HD 520 still uses software rendering. Bluetooth pairing and audio profiles, continuous video and microphone capture remain unavailable. Wi-Fi credentials do not persist across reboot. Login and lock, suspend and resume, modern browser compatibility, physical Ethernet, physical update recovery and long-session reliability still need work. Use a separate test system for a fresh installation following the [Setup guide](SETUP.md). The preview has no production release approval.
