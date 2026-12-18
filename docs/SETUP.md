# TEZZOS 0.1.36 graphical Setup preview

## Media

Run these commands from TEZZ-OS in PowerShell with the SDK and normal build dependencies. The preview build uses the local development key. Keep the key and DPAPI files private.

~~~powershell
./tools/preview.ps1
$build = "build/preview036"
./tools/setup_usb.ps1 -CheckImage
$fw = "C:/msys64/clangarm64/share/qemu"
python scratch/test_setup_vm.py "$build/tezzos-installer.img" "$fw/edk2-x86_64-code.fd" "$fw/edk2-i386-vars.fd"
~~~

The VM test uses disposable files, a copy of the installer and fresh firmware variables on each boot. The image check only reads the build output. No physical drive is needed.

- **tezzos-installer.img** is the 52 MiB raw UEFI installer. The USB factory loader boots the live desktop. Its two unused update slots store the installation package and signed-by-digest standalone EFI file. Keep this stick for recovery. An A/B update can overwrite these slots.
- **tezzos-usb.img** is the standard persistent A/B image. Use it for the existing USB update tests.
- **tezzos.iso** is the live and recovery ISO. Disk installation requires a matched factory USB with the signed installer payload.

Never overwrite the only copy of a persistent home. Use a separate test stick. The installed system writes its own home and update state. Test this preview on a spare disk. There is no automatic upgrade from 0.1.32 R2. Keep that installation intact. Only explicit whole-disk replacement may discard a saturated protective size after both GPT copies validate. Setup never fixes it automatically.

## Local workflow

1. Boot the installer in normal UEFI desktop mode. Press **F7**, then **Try / Install / Repair**. **Try TEZZOS** returns to the current live session. **Finish USB setup** enrolls the USB for persistence and is separate from disk installation.
2. Choose **Install on SATA disk**. The UI language is English. Cycle the US or UK ASCII keyboard and select the regional date format. Network settings can connect Wi-Fi. The installer works offline.
3. Connect AC. Setup blocks a discharging laptop. When telemetry is unavailable the operator must confirm external power. Use a local name of 1 to 16 lowercase letters or digits, starting with a letter. The reserved name root is blocked. Setup creates the existing UID 1000 user's profile, private directory and preferences. Login credentials and additional users are future work.
4. Select the SATA disk by number, capacity and model, then **Inspect disk**. Check its serial and the exact start and exclusive end of the selected range in MiB before proceeding.
   - **Erase entire disk** replaces the selected GPT disk with five new TEZZOS partitions. The Dell Geonix 256 GB drive shows 244198 MiB. Review **Preview partitions**, continue and accept permanent data loss only if you can lose the existing OS and all files. Type the displayed word locally (for example, `erase1` for Disk 1), then press **Erase disk and install**. The first payload writes can already destroy existing data before the new GPT appears. This quick installation does not securely sanitize unused sectors.
   - **Use free space** preserves existing GPT partitions or uses a blank disk. Use **Next free range** when several qualify. Review the partitions, confirm a verified backup, type `install` and press **Write disk**. Setup never switches to erase automatically.
5. Keep AC and the USB attached. Watch progress during signature verification, recovery, EFI, System A, home creation and partition publication. After **Installation verified**, shut down normally and remove the installer before testing a dedicated disk. Use the firmware file chooser for the new EFI partition if necessary. Check `whoami` and `lsblk`. Save a note, sync and verify it after a cold boot.
6. For **Repair EFI file and System A**, use the original installer, choose the installation, verify your backup and type **repair**. Setup requires the expected five-partition layout, matching recovery package and intact EFI directory and allocation tables. It rewrites the EFI payload and System A with verified bytes. It leaves the partition map, user data, recovery and B unchanged. It cannot rebuild a damaged partition map or recover lost user files.

## Write policy and limits

Only uniquely identified 512-byte logical sector AHCI disks are eligible. An existing SATA home on another disk, duplicate identities, inconsistent partition metadata or an unsupported sector size block selection. The free-space path accepts a raw disk only when its first 34 and last 33 sectors are zero. These checks cannot prove that a raw disk contains no valuable files. Setup cannot shrink or convert partitions.

Whole-disk replacement requires a verified standard GPT and matching boot inventory. It accepts an otherwise valid protective entry starting at LBA 1 with a saturated length of 4294967295. The new protective length is computed from the drive capacity. A fresh disk GUID and five fresh partition GUIDs replace the previous identities. A corrupt GPT, hybrid MBR or any other size mismatch remains blocked. Ordinary mounts, coexistence and repair keep their strict size checks.

Coexistence requires two matching standard GPT copies with 92-byte headers, 128 entries of 128 bytes, standard table locations and five available entries. Setup writes only the selected aligned free space and new GPT metadata. It retains the disk GUID, existing entries, protective MBR, existing EFI files and firmware variables. Each qualifying free range must fit at least 5664 MiB.

The new range holds a 512 MiB FAT32 ESP with `EFI/BOOT/BOOTX64.EFI`, 2 GiB each for System A and B, 1 GiB for recovery and the rest for [TEZZFS3](tezzfs.md). Setup provisions A and recovery and leaves B empty. Use the firmware boot menu if needed. Setup does not create a firmware boot entry.

The loader checks the boot disk and five partition identities against redundant boot records. An update writes the inactive slot, verifies readback and schedules one trial. The loader consumes the trial before handing control to the kernel. The desktop confirms after its first paint. If the trial stalls before confirmation, restart the machine to return to the previous slot. There is no hardware watchdog. If both slots fail verification the loader can use signed recovery. Recovery is for booting and inspection and cannot apply updates.

Repair requires valid boot metadata, a matching original System A sequence and no pending trial. It preserves the boot records. Do not use factory repair to downgrade an updated installation.

The installer authenticates the package header, sequence, kernel hash and EFI hash before writing. It rechecks the source boot records, SATA identity and partition map. It flushes and compares every batch, publishes the backup GPT before the primary and reopens both GPT copies. This verifies the disk contents. Only booting the resulting disk proves that the specific firmware can start it. These checks do not provide UEFI Secure Boot.

If interrupted before publication, the free-space path can leave payloads in unallocated sectors. A dedicated replacement can already have overwritten existing filesystems. Do not boot the previous OS after starting erase. Recheck the original map and backup before retrying. Losing power during the GPT writes can leave incomplete or conflicting tables. Stop if that happens and recover from verified media. No automatic table repair is attempted.
