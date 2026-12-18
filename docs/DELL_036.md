# TEZZOS 0.1.36 on the Dell Latitude 5480

Private preview, sequence 44. This build changes desktop captions and the taskbar. See [the 0.1.35 hardware results](DELL_035.md) for the Bluetooth discovery test and earlier limitations.

## Update an existing A/B SSD

1. Start TEZZOS from the SSD with the installer unplugged. Check the version and mounted home with `version` and `lsblk`. Save a short note, run `sync` and keep a copy of any important files elsewhere.
2. Use a separate FAT16 or FAT32 USB drive. Copy `tezzos-preview-0.1.36-44.tezupd` to its root as `TEZZOS.UPD`. Check that Windows did not append another extension. Do not reimage the drive for this step.
3. Connect the package drive to the running Dell. Press **F2 > Update > Check USB for TEZZOS.UPD**. Confirm the verified version is 0.1.36, sequence 44, then select **Install verified update**. Wait for staging to finish before restarting from the SSD.
4. Check `version` again and reopen the saved note. If the system returned to the previous version, record the Update screen and leave the previous slot intact.

The SSD needs a compatible native A/B loader and the same preview signing key. An older standalone installation cannot take this update. If verification fails, stop and record the exact message. The package updates the inactive kernel slot. It leaves the loader and partition layout alone. This preview is unavailable on the public update feed.

## Live USB alternative

Use a spare installer stick made from `tezzos-installer.img` as described in [Setup](SETUP.md). Writing an image erases the stick's existing contents. At the Dell logo press **F12** and choose the UEFI USB entry. Stay on the live desktop for display testing. There is no need to install or erase the SSD. The ISO is for live boot and recovery.

## Check the display

- Press **Alt+D**. Look for complete application names. Try a file named `quarterly-report-2026.txt` and a very long filename. Captions wrap to two lines and abbreviate long names while retaining the end of the filename. The filename on disk stays unchanged.
- Drag an icon to the lower right. Its caption should stay above the dock. Open Start and click the network icon to check the popup.
- In **F2 > Date & time**, alternate between 12-hour and 24-hour clocks. Check the Wi-Fi icon, battery, time and date after several clock ticks. Confirm each control still responds where it is drawn.

## Test coverage

QEMU ran the desktop flow at 1280 x 800 and with a test loader exposing a 1366 x 768 viewport on a larger framebuffer. Tests checked caption bounds, the network popup, Wi-Fi icon redraw and saved Notes text. A virtual SSD running sequence 42 accepted sequence 44 via Settings from a separate FAT16 drive, confirmed slot B and retained home. The owner confirmed all desktop labels, Wi-Fi, battery and clock were visible on the physical 1366 x 768 Dell panel in both 12-hour and 24-hour formats on 0.1.36.

## Reproduce the desktop checks

After building with `tools/preview.ps1`, run these commands from TEZZ-OS in PowerShell with QEMU, Python and Pillow available. Set `$fw` to the directory containing your QEMU firmware files. Use new output directories each time.

~~~powershell
$fw = "C:/msys64/clangarm64/share/qemu"
$img = "build/preview036/tezzos-installer.img"
$common = @($img, "--firmware", "$fw/edk2-x86_64-code.fd", "--vars", "$fw/edk2-i386-vars.fd")
python scratch/test_desktop035_vm.py @common --out build/test036-standard
python scratch/test_desktop035_vm.py @common --out build/test036-dell --dell-panel
~~~

The first run boots a copy of the factory image. The second links a test EFI loader with the build objects next to the image. It uses a 1440 x 900 GOP framebuffer with the original pitch and exposes 1366 x 768 to the kernel. Keep all test images separate from deployment media.
