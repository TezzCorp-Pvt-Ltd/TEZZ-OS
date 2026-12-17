# TEZZOS daily-use implementation plan

The [0.1.25 workspace guide](WORKSPACE_0.1.25.md) covers the next USB test build, verification steps and outstanding implementation work.

## 0.1.24 • One combined hardware test build

The 0.1.23 Latitude test reached the desktop, associated with Airtel and served a live SSH report. The report showed a RAM-backed home directory, 987 MiB free, 1,949 MiB labelled used and four TX frames even during SSH. The allocator tracked only the first GiB. This release addresses those three findings.

Phases 1 through 3 are implemented together for the 0.1.24 hardware trial. Physical testing and publication are pending. Phases 4 through 7 are planned separately.

Use a single write of the UEFI USB image for all three phases. Keep the hybrid ISO for BIOS, recovery and VM checks. All media preparation in this release happens in a new image file. Never auto-format an attached drive.

| Phase | Deliverable | Acceptance check |
| --- | --- | --- |
| 1 • Persistent home | Keep the existing FAT32 boot partition and append a separate pre-initialized TEZZFS v1 partition. Surface home type, snapshot size and generation. Propagate USB flush failures. | Boot a writable copy, save files, power off, cold boot and verify the files. Damage the newest snapshot in the copy and recover the previous generation. Check boot partition bytes. Confirm normal ISO and recovery still work without persistence. |
| 2 • Memory | Extend the UEFI direct map and page bitmap to 16 GiB. Cap BIOS at its 4 GiB map. Keep DMA allocations within 32-bit address space. Separate managed, allocated, free and excluded memory. | Test maps with holes, reservations and RAM above 4 GiB. Boot small and large VM configurations. Check that allocated plus free equals managed in pages. |
| 3 • Diagnostics | Include SSH traffic in network statistics. Include persistent home information in the read-only report. | Run an OpenSSH session in QEMU, compare counters across requests and verify authorization and revocation. Repeat Wi-Fi station tests. |

## Test the combined build

From the TEZZ-OS root, build both images from the same revision. Supply matching OVMF firmware and variable template paths through `OVMF_CODE` and `OVMF_VARS`.

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Iso -UsbImage
python scratch/test_usb_home_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS
python scratch/test_usb_home_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS --memory 5G
python scratch/test_uefi_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS --usb-storage --recovery 2 --out build/safe
python scratch/test_uefi_vm.py build/tezzos.iso --out build/bios
python scratch/test_ssh_vm.py build/tezzos.iso --out build/ssh
python scratch/test_wifi_station.py --dhcp
```

- The USB fixture saves a note with Ctrl+S, updates it in Terminal, validates exact page counts and checks recovery from a damaged snapshot. The 5 GiB run exercises CPU buffers above 4 GiB alongside 32-bit USB DMA.
- The allocator fixture in [test_pmem.tn](../scratch/test_pmem.tn) runs with `tezzc run scratch/test_pmem.tn --native`. It checks reserved and overlapping ranges, partial pages, invalid frees, the BIOS ceiling and the upper edge of the UEFI map.
- The SSH fixture uses local QEMU forwarding and temporary keys. It checks local approval, a read-only report, increasing TX counts, command restrictions and revocation. The Wi-Fi fixture runs without a radio. Physical disconnections and hotspot compatibility still need separate tests.

## 0.1.24 verification record

| Check | Result on the test build |
| --- | --- |
| USB and home | Passed four cold boots each with 512 MiB and 5 GiB. The GUI note survived, a second revision survived, and corruption of the newer revision restored the earlier note. Boot partition hashes stayed unchanged. |
| Platform | BIOS and UEFI ISO boots, normal USB desktop, offline safe mode and SATA recovery passed in QEMU. Physical USB write durability is still unverified. |
| Memory | The 5 GiB guest managed 1,294,811 pages. It allocated 7,418 and had 1,287,393 free. The sparse-map and DMA tests passed. |
| Network | The read-only SSH test measured 16 then 61 transmitted frames. USB tethering, Ethernet DHCP, Wi-Fi fixtures and driver tests passed. The live HTTPS checks timed out intermittently during parallel testing. All four passed in a separate run. |

## Later phases

4. **Connectivity.** Capture POCO F7 channel, security and reason codes across repeated scans. Test idle, sleep, AP restart and rekey on WPA2 and WPA3. Add bounded rejoin with explicit opt-in and cancel, without storing plaintext credentials. Require a two-hour soak and fresh DHCP after link changes.
5. **Storage and upgrades.** Add backup and restore, larger volumes and an upgrade path that preserves home. Test full volumes, unplug during writes and recovery on disk copies. Require explicit target selection before any disk changes.
6. **Display and audio.** Measure frame times on the 1366x768 panel before optimizing redraws. Keep framebuffer fallback. Enumerate the Intel audio codec and test low-volume playback, mute and jack events on the laptop.
7. **Peripherals.** Implement Bluetooth and webcam support independently. Require explicit user activation, visible device status, unplug/replug tests and no regression in USB mouse or home storage.

## Release checks

- Verify both images and SHA-256 files. Test an isolated copy of the USB image and never run write tests on the release file.
- Use a spare USB for physical testing. Back up any previous home before reimaging. Normal boot should show TEZZFS in Notes and `lsblk`. Save a non-sensitive note and a setting, reboot and verify both. Safe mode should remain offline and RAM-only.
- Compare `free`, `lsblk`, `wifi` and `net` with a locally approved SSH `report`. Check charging and input while saving. Record any missing volume, controller error or unexpected disconnect before proceeding.
- Publish only after hardware checks. Keep the previous image and backups for rollback. The USB snapshot has a 1 MiB payload limit and is unencrypted.
