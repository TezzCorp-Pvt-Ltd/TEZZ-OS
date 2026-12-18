# Dell USB test for TEZZOS 0.1.33

The installer contains preview build 39. The Dell's 0.1.32 R2 installation cannot acquire the new bootloader, boot records and TEZZFS3 through Settings. Booting this stick lets you test the preview while keeping the installed system.

## Try the preview

1. After the USB write has been verified, safely eject the stick from Windows. Cancel any request to format its second partition.
2. Save work on the Dell, shut it down and connect AC power. Insert the stick. Power on and tap **F12** at the Dell logo. Choose the UEFI entry for the USB drive from the one-time boot menu. Leave the default boot order unchanged.
3. Choose the normal desktop. If Setup appears, choose **Try TEZZOS**. To see it manually use **F7 → Try / Install / Repair**. Skip **Finish USB setup**, **Install on SATA disk**, **Repair** and all update actions on this installer.
4. In Terminal run `version`, `lsblk` and `df`. Expect 0.1.33, the USB and the internal SSD in the inventory, and TEZZFS v2 for the USB home. The SSD profile and saved notes are separate. If you see 0.1.32, restart and select the USB in the boot menu.
5. Press **F6** and join Wi-Fi. Check `net` for an IPv4 address. For a separate Ethernet test, disconnect Wi-Fi, plug in a cable, run `net connect`, then `net`. Check which adapter obtained the address.
6. Run `gpuinfo` to inspect graphics. Use `sound test` for a short tone. Run `bt` and `bt scan` to check Bluetooth discovery. Run `camera` to check detection. If you want a test photo, aim the camera at a non-sensitive subject and run `camera snap`. This creates `/home/camera.jpg` if capture succeeds and the file does not exist.
7. Shut down normally with the stick attached. Remove it once power is off. Boot the SSD and check `version` and your existing note. The SSD should still report 0.1.32.

## Installing on a separate disk

Use a spare eligible SATA disk for a fresh install. Follow the [Setup guide](SETUP.md) and verify the target by model, serial number and capacity. Stop if Setup reports another existing SATA home or you cannot positively identify the spare. **Erase entire disk destroys the selected disk's installation and files.** A backup of the installer USB does not cover the SSD.

After installation, boot the new disk without the USB. Confirm 0.1.33 with `version`, AHCI storage with `lsblk`, TEZZFS v3 with `df` and your profile with `whoami`. Save a test note, run `sync`, shut down and reopen the note on the next boot. Settings can only accept a newer signed release from a compatible feed. The preview package with sequence 39 cannot upgrade itself.
