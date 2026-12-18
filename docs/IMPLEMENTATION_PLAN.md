# TEZZOS native installation roadmap

The 0.2.0 goal is a Dell laptop that cold boots from its own SSD, retains applications and files, and updates through Settings. Keep the USB as a recovery option. The versions below are milestones. Promotion requires the stated evidence.

## Phase 1 · 0.1.30 · Native storage and reliability

- Identify SATA disks through AHCI, including controller, port, model, capacity, logical sector size and drive identity. Keep this inventory separate from UEFI and from selection of the boot USB.
- Discover partitions and validate GPT headers, both entry arrays, checksums, identities and ranges. Refuse ambiguous targets and restrict writes to the selected home region.
- Exercise multi-command transfers, flush, readback, interrupted writes, snapshot recovery and cold starts. Report storage errors in Setup, the terminal and read-only diagnostics.
- Reproduce the Dell's failed USB commit with stage and device diagnostics. Preserve the previous snapshot on failure.
- Pass the disposable Q35 SATA and USB tests, then confirm the Dell inventory read-only and repeat persistence tests on a spare physical drive before trusting hardware. Record evidence below.

## Phase 2 · 0.1.31 · TEZZFS 2.0

Replace the 1 MiB, 127-record snapshot limit with an on-disk allocator and bounded memory use. Support large files, directories, metadata, owners, permissions, free-space reporting and crash recovery. Provide check, repair and migration tools. Preserve /home compatibility while introducing /system, /applications, /users, /config, /var and /tmp.

Exit when large files, applications, preferences and multiple users survive cold boots, full disks, interrupted transactions and a verified migration from v1.

### Phase 2 evidence

**0.1.31 software and virtual storage checks passed on 17 December 2026. The Dell passed the USB note persistence check on storage r3 after earlier builds failed. Power-loss durability remains unverified.** See [TEZZFS 2.0](tezzfs.md) for the layout, directory aliases, provisioning, offline checks and recovery procedure.

- Q35 AHCI preserved a 1,561,859-byte binary, more than 127 records, a TEZ1 application, preferences and two separately owned private directories. The application ran after migration and cold boot. The desktop UID could not read the second user's private file.
- A duplicate large file exceeded the volume. Sync refused it, then committed after removal. The previous generation survived interrupted data, missing publication, a torn header and a corrupt extent. Repair reconstructed both banks in a new image. V1 compatibility tests also passed.
- UEFI USB tests passed Setup, protected-media diagnostics, multiple cold boots, permission enforcement, rollback and boot partition preservation. GPT tests passed selection, boundary checks, unrelated drive preservation and rejection of ambiguous targets.
- The General UDisk was backed up and both prior v1 generations checked empty. The 52 MiB write and complete device readback matched SHA-256 6d79cd5b7bba3df157344e2caeadd1fe744490e8fff1677d7252334445c37534. Windows reported a healthy TEZZOS volume with EFI/BOOT/BOOTX64.EFI. The Dell booted 0.1.31 via UEFI.
- Dell SSH verification on 17 December 2026 confirmed that the 7,680 MiB USB stick (ABCD:1234, port 1) mounted as TEZZFS at `/home`. Setup remained pending. The last sync reported "Home data flush failed" and "USB command rejected". The active snapshot stayed at generation 1 with 0 entries and 0 of 2,030,592 bytes used. The SSH report does not include the SCSI sense code. Retest durable writes and cold boots after resolving the flush failure.
- Both UEFI and AHCI detected the Geonix Supersonic 256GB SSD (244,198 MiB, 512-byte logical sectors, port 2). The native parser reported "invalid protective MBR" and stopped after one sector read. AHCI reported zero writes, flushes and command errors. Check the protective entry against the device capacity read-only before drawing conclusions about GPT health.
- The preview uses 1,024 records and a bounded RAM-resident working set. The USB has 2,030,592 usable file bytes. Larger SSD deployment requires further scaling. Account setup belongs to Phase 3.

### Phase 2 storage retest · 0.1.31 storage r2

- Setup now includes preferences in the verified home snapshot before enrollment. A completed USB command abort permits one retry of the flush alone. On unsupported commands, the driver can use a bounded dirty range, a 16-byte flush or explicit cache-off mode data. A failed transport, media change, write protection or an unverified cache after failed flushes blocks publication. The last USB flush result, command, attempt count and available SCSI sense codes survive subsequent reads in `lsblk`.
- A nonzero protective length mismatch at LBA 1 permits read-only inventory after both GPT headers and arrays validate. A mismatch excludes every partition on that disk from home selection. Bad starts, empty protective ranges, hybrid MBRs and GPT errors remain blocked.
- On 17 December, QEMU injected one failed flush and Setup recovered at snapshot 2 with preferences. Repeated flush errors kept Setup pending at snapshot 1. Tests also passed write protection, stale protective length, unchanged SATA media, USB cold boots and fallback, migration, user permissions, full volume, torn writes, corrupt data and repair. The simulated abort exercised a separate recovery path from the Dell failure below.
- The new factory image uses sequence 32. For the existing General UDisk, Windows backed up the first 52 MiB, retained `EFI/BOOT/TEZZR1.BAK` and updated only the standalone loader at `EFI/BOOT/BOOTX64.EFI`. Its SHA-256 matched `e242639aad42849ab0836e0784e0ae22b2546ba621b813ef2866ed54554be81c`. The MBR, A/B records including the original sequence floor, both slots and TEZZFS home matched the backup. The Dell booted this loader in UEFI mode.

### Dell verification on 17 December 2026

- Read-only SSH confirmed `0.1.31 storage r2`. Intel 8265 Wi-Fi stayed connected throughout the check. File sharing stayed off.
- **SSD inventory passed.** AHCI validated both GPT copies on the Geonix 256GB SSD and listed four partitions. The protective entry starts at LBA 1 and covers 4,294,967,295 sectors where 500,118,191 were expected. Inventory stayed read-only with 67 sectors read, zero writes, zero flushes and zero command errors. No partition changes were attempted.
- **USB persistence failed.** The 7,680 MiB stick (ABCD:1234, port 1) mounted at `/home`. A fresh F7 Setup attempt reproduced "USB cache status unknown". Before and after, `lsblk` showed nine attempts, initial sense `0x052400`, final opcode `0x5A` and final sense `0x052400`. The [T10 sense code list](https://www.t10.org/lists/asc-num.txt) identifies 24h/00h as an invalid command field. The intermediate responses and specific rejected field are unknown.
- The data flush failed before publication. Setup remained pending at snapshot 1 with zero entries. Test the USB command handling and compare with a second stick before qualifying persistence. Require a confirmed sync and a saved note that survives two cold boots.

### Phase 2 USB compatibility retest - 0.1.31 storage r3

The read-only Windows probe on 17 December reproduced the invalid-field response to whole-device and explicit-range SYNCHRONIZE CACHE(10). Both current-page and all-page MODE SENSE(6) returned only a 12-byte header plus descriptor response starting with `0B 00 00 08`. MODE SENSE(10) failed with `0x052400`. This does not establish whether volatile caching is enabled.

- The compatibility path matches removable General UDisk revision 5.00, ABCD:1234, 15,728,640 logical sectors of 512 bytes. The driver reads and compares every written chunk. Only the matched A/B USB home and first factory enrollment may proceed after recognized unsupported flushes, both descriptor-only replies and a successful readiness check. The filesystem still verifies data and extents before publishing the alternate header, then reads the header back. Enrollment revalidates the new boot record.
- `lsblk` reports `Readback only (no USB flush)` on this path. Shut down before removal. Sudden power loss can still lose recent saves. Release checks remain available, but system installation, automatic updates and rollback are disabled on this model. Use media with confirmed flush support for update testing.
- Host policy tests cover the captured responses, malformed data, wrong device identity, media errors and protection. A separate QEMU build emulating the bridge responses passed GUI Setup, persisted preferences at generation 2, saved notes over cold boots and recovered the previous snapshot after corruption. The ordinary build passed isolation, failed and retried flushes, migration and recovery in QEMU.
- The fresh factory image uses sequence 33. On the existing stick, Windows backed up the first 52 MiB and replaced only the standalone boot file, keeping the r2 loader as TEZZR2.BAK. SHA-256 on the USB matched the r3 build (6a60f7a41c2e1e2143bfc21962391ad5b45beffa43e3230bd18b8c05389857d8). The MBR, boot records, system slots and 4 MiB home partition matched the backup byte for byte by SHA-256. The last valid home snapshot before testing is generation 1 with zero entries.

#### Dell R3 verification on 17 December 2026

**Passed the USB note persistence check across two cold boots.** Read-only SSH showed UEFI storage r3 with Setup complete and TEZZFS mounted on the 7,680 MiB USB at /home. Snapshot 3 held five entries and 512 bytes. After the save, snapshot 4 held six entries and 1,024 bytes. The tester confirmed the note survived both power cycles. A fresh SSH session showed snapshot 5 with the same six entries and 1,024 bytes. File sharing stayed off, so SSH verified metadata only.

Both boots inspected over SSH showed all four Geonix SSD partitions in read-only inventory with 67 sectors read, zero writes, zero flushes and zero AHCI command errors. The protective MBR size mismatch remains. USB diagnostics showed one timeout and one command recovery per inspected boot. The stick still lacks a confirmed flush. Sudden power loss, update installation and physical SATA writes remain unqualified.

~~~powershell
$build = "build/preview031-storage-r3"
$fw = "C:/msys64/clangarm64/share/qemu"
python tools/tezzfs_image.py --check "$build/tezzos-usb.img"
python scratch/test_tezzfs2_vm.py "$build/tezzos.iso" --out "$build/phase2"
python scratch/test_usb_home_vm.py "$build/tezzos-usb.img" --firmware "$fw/edk2-x86_64-code.fd" --vars "$fw/edk2-i386-vars.fd"
python scratch/test_storage_phase1.py "$build/tezzos.iso" "$build/tezzos-usb.img" "$fw/edk2-x86_64-code.fd" "$fw/edk2-i386-vars.fd"
~~~

For the Dell check, boot the USB in normal UEFI mode, confirm version 0.1.31 storage r3 and TEZZFS USB in lsblk, then finish USB setup with F7. Save a note, run sync, df and lsblk, then shut down and cold boot twice. Confirm the note, generation and free space. Record the exact sync error and storage counters if the stick fails.

## Phase 3 · 0.1.32 · Graphical Setup

Build Try, Install and Repair in TezzNative. Include language, keyboard, region, networking, hardware and AC checks, backup confirmation, account creation, target selection, partition preview, installation progress and boot verification. Protect the running medium. Recheck target identity before writing and require explicit local confirmation of destructive changes.

Proposed dedicated GPT layout for the 256 GB Dell drive:

| Partition | Size | Use |
| --- | ---: | --- |
| EFI system | 512 MiB | FAT32 bootloader |
| System A | 2 GiB | Signed OS |
| System B | 2 GiB | Alternate signed OS |
| Recovery | 1 GiB | Repair environment |
| Data | Remainder | TEZZFS users, apps and settings |

Decide dedicated disk or coexistence after read-only inventory and a verified backup. For coexistence, preserve existing partitions, boot entries and EFI files, and allocate only explicitly selected unallocated space. Test cancellation, disk swaps, low space, multi-disk installs and interrupted installation in VMs.

### Phase 3 evidence on 17 December 2026

**0.1.32 implementation and virtual tests passed. Physical SATA writes remain unqualified.** The [Setup guide](SETUP.md) covers the workflow, exact media, limits and reproducible tests. The signed local preview uses factory sequence 34. The installer image SHA-256 is `eaab2b4ec3a814b208b74417711e7544db38962c77b238f308e41f934cf569c2`. Rebuilding creates a new media identifier and signature.

- F7 retains Finish USB setup and adds a TezzNative Try / Install / Repair wizard. The desktop uses a SysV wrapper for the kernel USB status call. This fixed the optimized build showing Update controls on the Setup tab.
- Q35 with OVMF rejected an 8 MiB target, installed on a separate 6 GiB SATA disk and booted it using fresh firmware variables without the USB. The mounted home returned the new account through `whoami`. Repair restored deliberately corrupted EFI and A payloads with identical home bytes.
- Cancellation before writing, a same-size backing disk swap after preview and a modified installer signature all prevented installation. A simulated power cut while writing A preserved both original GPT copies. Retrying with the same free range preserved existing entries, EFI contents, unrelated data, disk GUID and protective MBR. Both GPT copies and installed payloads passed independent checks.
- The existing storage VM suite passed USB write protection, flush fault and retry, Setup isolation, SATA cold boot, ambiguous homes, corrupt backup and protective-size mismatch cases. The host storage policy and release tests passed.
- The 0.1.32 factory EFI fallback starts its embedded kernel. System B is reserved. Recovery supplies repair data. Native slot selection, firmware registration and recovery boot belong to Phase 4. A power loss during GPT publication can still require external recovery. The Dell disk remains blocked until its inconsistent metadata is resolved separately and a verified backup is available. No physical drive was written.

### Phase 3 R2 dedicated installation on 18 December 2026

[Setup R2](SETUP.md) adds an explicit whole-disk replacement choice with a serial preview, data loss warning and local disk-specific confirmation. The signed development installer uses factory sequence 35. Its SHA-256 is `3d149615198da80180c151b86924b5aa82d581b317ea846e94d0608e574ead56`.

- The Dell reported a 500118192-sector Geonix SATA SSD, four GPT partitions and a saturated protective length. Normal mounts, repair and coexistence still reject that mismatch. Only replacement can rebuild the table, after both GPT copies and the boot inventory agree.
- The Q35/OVMF test duplicated the Dell sector count and partition extents. It rejected free-space installation and a wrong disk number. Cancellation preserved the original map. Confirmed replacement wrote a new protective length of 500118191 and five partitions. The VM booted without USB and mounted the SSD profile. The test with both GPT header checksums damaged refused replacement. OVMF repaired a single damaged copy before entering TEZZOS, so the negative test corrupts both.
- Blank-disk installation, repair, coexistence, interruption, swapped media and invalid package tests passed. The hardware results follow.

### Dell SSD verification on 18 December 2026

- After local installation, the operator booted without the installer. The 0.1.32 R2 UEFI inventory reported only the Geonix Supersonic 256 GB SSD. USB diagnostics showed zero storage devices. Both GPT copies verified. All five partition starts and lengths matched the virtual test. TEZZFS selected AHCI for `/home`.
- The operator confirmed the installed UID 1000 profile, a note save and a successful sync. Read-only SSH samples observed snapshots 1, 2 and 3, with AHCI sectors written rising from 0 to 7 to 14 and flushes from 0 to 2 to 4. Command errors stayed at zero.
- The final sample before shutdown showed snapshot 5, 28 sectors written, 8 flushes and zero command errors. The operator confirmed the saved note reopened after a USB-free cold boot. Two read-only SSH checks found snapshot 6 with 10 entries on the SSD, the same five GPT partitions, zero USB storage devices and zero AHCI writes or command errors since power-on.
- The data partition spans 238565 MiB. The Dell installation still uses TEZZFS2 with a snapshot payload limit of 16710656 bytes (15.94 MiB). The standalone EFI loader starts its embedded kernel and reports no USB A/B handoff. The 0.1.33 virtual tests below use a new disk layout and loader.
- Intel 8265 Wi-Fi sustained several authenticated SSH connections. The battery reported charging, the USB mouse delivered events and the framebuffer ran at 1366 by 768 with software rendering. PCI enumeration alone does not verify audio playback or Ethernet traffic. The USB camera and Bluetooth interfaces reported unsupported.

## Phase 4 · 0.1.33 · Native boot and recovery

Install the TEZZOS EFI loader and register a firmware boot entry. Bind boot metadata, system slots and data to their GUIDs. Add redundant boot records, failed-boot counting, automatic fallback, manual rollback, filesystem checks and bootloader repair. Verify USB-free cold starts and recovery from a corrupt slot and damaged metadata.

### 0.1.33 preview evidence and remaining checks

The local development build uses sequence 39. Physical Dell persistence results below apply to the older R2 installation. Leave that disk intact and qualify the preview on spare media.

- Q35 and OVMF installed and repaired a SATA system. A virtual disk matching the Dell capacity exposed 250,153,400,832 payload bytes. A separate copy and cold remount verified 34 MiB. Full-capacity testing remains open.
- The native updater test staged signed build 39 over build 38. OVMF booted B and then booted A with a simulated rollback request. Separate tests covered unconfirmed trials, corrupt slots and recovery. Test physical power interruption and the Settings workflow on a spare drive. Firmware boot entry registration remains open.
- QEMU VMware SVGA II issued 2D fills and matched the software desktop above the taskbar. Check `gpuinfo` on hardware. Intel graphics still use CPU rendering.
- QEMU HDA produced a stereo 750 Hz waveform. Test `sound test` locally at a comfortable volume. QEMU e1000 obtained DHCP and carried SSH traffic. Test the Dell Ethernet port separately using `net connect` and `net` with a cable attached and Wi-Fi disconnected.
- USB fixture tests covered descriptor parsing, LE advertisements and MJPEG assembly. Check `bt` and `bt scan` for passive BLE discovery. Pairing and Bluetooth audio remain open. With permission, check `camera` and `camera snap` for a single MJPEG photo at `/home/camera.jpg`. Move any previous photo first. Use `sync` to persist it. Neither USB path has been qualified on the Dell.

## Phase 5 · 0.1.34 · Installed system updates

Use https://updates.tezzcorp.com/tezzos/v1/latest/stable.json in Settings. Provision production signing trust and automate release publication. Verify signed .tezupd packages, target compatibility and sequence. Write and read back only the inactive slot, trial boot, check health and confirm or roll back. Test tampering, power loss, network interruption, downgrade rejection, both slots and unchanged user data on virtual and physical media.

### 0.1.34 preview evidence

See [the Dell test guide](DELL_034.md) for sequence 40. This preview uses a development key. The public feed and the Dell SSD were left untouched.

- The Settings test started a local sequence 39 build with the offline reader, attached a FAT16 disk after boot, checked the package, cancelled and checked again. Only explicit installation scheduled a trial. OVMF confirmed slot A after restart. The original 0.1.33 image lacks this local package button.
- Host tests rejected a truncated package, altered header, corrupted payload and downgrade. Injected write, flush and readback failures did not activate an incomplete slot. The installed SATA fixture accepted sequence 40 over 39, confirmed B and rolled back to A while retaining the release floor. A separate clean install tested EFI repair, failed trial, corrupt slot, recovery and 34 MiB across remounts.
- The Dell owner heard the 0.1.33 speaker test. QEMU played a seven-second 24 kHz mono WAV through the new 48 kHz stereo path. USB transport tests simulated Intel boot notifications and multi-transaction UVC MJPEG capture. QEMU verified SSH over e1000, downloads and an SVGA II desktop pixel comparison. The physical Bluetooth and camera failures still require a retest on 0.1.34.
- An established WPA2 session can retry a silent link once with a fresh handshake. The retry is limited to the same network identity. Credentials do not survive reboot. Simulated WPA2, WPA3 and DHCP tests passed.
- The 0.1.34 virtual SATA fixture passed 20 consecutive USB-free boots. Each boot wrote and synced a marker. The following boot checked it. Repeat with `python scratch/test_daily_vm.py build/vm34/target.img CODE.fd VARS.fd` after the dedicated Setup test. Physical cold boots remain separate.
- Production signing, physical fault and rollback tests, reliable power management and the remaining daily use checks are open.

## Phase 6 · 0.1.35 · Daily use

Validate persistent Wi-Fi credentials and reconnect, SSH identity and approved clients, login and lock, shutdown, restart and suspend/resume. Test brightness, audio playback, Bluetooth, file management, application install/removal, diagnostics and crash reporting. Measure CPU, memory and long-session stability on the Dell.

## Phase 7 · 0.2.0 · Native installation release

Require 20 consecutive cold boots without USB, persisted files and apps, automatic Wi-Fi reconnection, interrupted update recovery, failed release rollback, filesystem repair, independent recovery boot and extended daily-use testing. Publish tested hardware, limitations, checksums, signed artifacts and recovery instructions together.

## Phase 1 evidence

**0.1.30 software and VM checks passed. Physical qualification is pending.** The build uses the local preview public key. No release was published and no physical media were written.

The 0.1.29 Dell report identified a Geonix Supersonic 256 GB through firmware. Setup failed and sync reported a generic commit error. Keep the internal disk unchanged through this phase. A virtual test cannot certify the Dell or its USB stick.

### Implementation and limits

- Normal startup reads the native AHCI inventory once. Local and approved SSH sessions can use `lsblk` to see model, controller, port, logical bytes, MiB, partition LBAs, read/write sector counts, successful flushes and command errors. These counters cover I/O since boot. They do not measure SSD wear. The report omits raw serial numbers.
- Supports 512-byte logical sectors, up to 16 reported SATA disks and up to 128 GPT entries of 128, 256 or 512 bytes. A damaged or unsupported GPT stays unavailable. Both copies must agree. The GPT data type reserved by this project is `a13bc902-b24c-45cb-9858-de7ab5273fa9`. Existing generic GPT data partitions are excluded. Dedicated raw v1 volumes and primary MBR type 0x83 volumes still need a TEZZFS marker.
- An A/B boot binds home to its matching USB. For SATA, ambiguous homes or duplicate drive identities block selection. Before a snapshot write, the driver checks port, serial, model, capacity, partition identity, range and marker. The snapshot interface restricts writes to the two declared banks, excluding the marker and any partition tail.
- Setup separates mount, snapshot and enrollment errors. `sync` and `lsblk` include failed commit stages. If no supported flush succeeds, only a validated report of disabled write caching can satisfy the barrier after unsupported-command responses. Unknown caching after a rejected flush, failed transfers and CRC errors prevent confirmation.
- Implementation references include the [UEFI GPT layout](https://uefi.org/specs/UEFI/2.11/05_GUID_Partition_Table_Format.html), [ATA IDENTIFY fields](https://codebrowser.dev/linux/linux/include/linux/ata.h.html) and [SCSI caching mode page handling](https://codebrowser.dev/linux/linux/drivers/scsi/sd.c.html).

### Repeatable checks

Run from TEZZ-OS with a freshly built preview, Clang, QEMU and Python. The VM tests use disposable image files.

~~~powershell
$build = "build/preview031-storage-r3"
$test = Join-Path $build ([guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $test
$fw = "C:/msys64/clangarm64/share/qemu"
./tools/setup_usb.ps1 -Image "$build/tezzos-usb.img" -CheckImage
clang -std=c11 scratch/test_storage_policy.c -o "$test/policy.exe"
& "$test/policy.exe"
clang -std=c11 scratch/test_boot_usb.c -o "$test/selection.exe"
& "$test/selection.exe"
python tools/tezzfs_image.py --inspect "$build/tezzos-usb.img"
python tools/tezzfs_image.py --legacy "$test/blank.img"
python scratch/test_tezzfs_vm.py "$build/tezzos.iso" "$test/blank.img" --out "$test/sata"
python scratch/test_storage_phase1.py "$build/tezzos.iso" "$build/tezzos-usb.img" "$fw/edk2-x86_64-code.fd" "$fw/edk2-i386-vars.fd"
~~~

| Check | Result on 17 December 2026 |
| --- | --- |
| Host policy and selection | Passed malformed GPT, duplicate IDs, read failures, cache policy, delayed USB, boundary and identity changes |
| Q35 SATA | Passed multi-command data, cold reads, append, delete, partial payload, torn header, rollback, recommit and corrupt-volume refusal |
| UEFI USB and GPT | Passed read-only error reporting, GUI enrollment with unchanged SATA, partition 98 cold read, duplicate homes, corrupt backup and unrelated disk preservation |
| Offline inspection | Passed empty home, partial payload, recovered bank and rejection when both banks are invalid |
| Dell and physical media | Storage r2 verified all four SSD partitions read-only. F7 reproduced the USB flush failure with sense code `0x052400`. |

### Hardware checks

1. Keep the original drive backed up. Boot the 0.1.31 storage r3 A/B image from a spare USB in normal UEFI mode. Keep the Dell SSD unchanged. Run `version` and `lsblk`. Compare the firmware and native SATA reports and confirm that home is on USB. Record the initial AHCI writes and command errors.
2. On the spare stick, select **F7 then Finish USB setup**. Save a note, run `sync` and `lsblk`, and record the complete error if either fails. Check the generation and verify no SATA writes. Cold boot twice and confirm the note persists.
3. Qualify writes separately on an explicitly designated disposable SATA drive with a prepared v1 volume, with valuable drives disconnected. Boot the live ISO, check the target, save, sync, cold boot and verify the same data and an increased generation. Confirm healthy flush and error counters. Keep the original SSD out of write tests.
4. Record the model, sector size, result and diagnostics here before marking hardware qualified. Phase 3 owns SSD installation.
