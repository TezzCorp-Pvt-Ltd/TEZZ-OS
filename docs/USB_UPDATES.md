# TEZZOS Setup and stable updates

This is the x86-64 UEFI hardware preview introduced in 0.1.27. Keep the original stick and a separate backup of your files. An ISO, a raw image from before 0.1.27 and a copy of BOOTX64.EFI lack the reserved update layout. The migration requires writing a new USB once. Future compatible kernels can be installed from Settings. Finish USB setup targets only the matching USB home. In 0.1.32 the separate [Try / Install / Repair wizard](SETUP.md) can write a selected SATA disk after local confirmation. The USB tool now defaults to the installer. Use the standard USB image explicitly for update testing so you keep your installation and repair payloads.

## Native installations

Fresh 0.1.33 and 0.1.34 SATA installs use the [native slot layout](SETUP.md). Keep the installer separate. A kernel package alone cannot add the new loader, volume format or boot records to an older installation. A preview package needs a matching preview trust key and a higher sequence. The stable channel is separate.

## Offline updates starting in 0.1.34

Boot from an enrolled A/B system. Keep its installer separate for recovery. On another computer, copy a newer matching signed `.tezupd` package unchanged to the root of a FAT16 or FAT32 USB drive with 512-byte logical sectors. Name the copy `TEZZOS.UPD`. Check for hidden duplicate filename extensions.

1. Attach that one additional drive after the desktop loads. Close the browser and wait for storage detection.
2. Open **Settings → Update → Check USB for TEZZOS.UPD**. The button appears when the system can update and there is no pending online offer. A successful check shows the verified version. **Cancel** discards the in-memory copy.
3. Choose **Install verified update**. Keep power and drives attached. The system rechecks the package, writes and reads back the inactive slot and schedules a trial. Wait for **Verified. Restart to try update**. Shut down normally and remove only the update drive.
4. Start the installed system, run `version` and verify your files. If a trial freezes before confirmation, restart to fall back. A confirmed release with a previous valid system can be rolled back from Update. The highest accepted sequence remains in effect.

The version 0.1.34 package has sequence 40. A system already at 40 refuses it. The 0.1.33 Settings app only supports online updates. Earlier standalone SSD installations require a separate migration. An installer disk carries setup payloads in the update slots, so updating it can destroy its recovery function.

## Install on a spare USB

1. On the Windows build machine, follow the normal SDK setup and install Python's cryptography package. From TEZZ-OS run the command below for a private preview. It builds an image, checksum and signed .tezupd under build/preview034. The matching package has the same sequence as the image and will be refused as an update to itself. Increase -FactorySequence when building the next version.
2. Check the image. Use a spare **blank** USB disk. The Windows tool lists USB disks by default and defaults to an online, writable RAW USB with no partitions, a stable device ID, 512-byte sectors and at least 52 MiB. Run the disk-selection commands in an administrator PowerShell. Check the serial number and size. Substitute the correct number for N. The last command requires typing INSTALL followed by the disk number. **Writing an image destroys data on the selected USB.** Alternatively use a raw image writer with the .img file. Never let Windows format the second partition. For automated writing, bind -ExpectedUniqueId to the checked USB identity instead of the interactive prompt. If Windows has reinitialized a blank device as GPT, also pass -EmptyGptId with the exact current disk GUID. The writer validates the raw GPT header and removes its backup on this path. Both modes refuse any disk with partitions.
3. Boot the new USB in UEFI mode. Choose normal Desktop. Press **F7** or open **F2 → Setup**. Select **Finish USB setup**. Setup requires a mounted TEZZFS volume on the boot image and a matching boot record. It syncs home, enrolls the USB and saves desktop preferences. Save a test note, restart and verify that the note is still there before relying on persistence.
4. Press **F6** to connect. Set the hardware clock to UTC. Open **F2 → Update → Check for updates**. The stable feed can report that no release has been published. An accepted release displays its signed version. Choose **Download and install**, wait until the USB verification completes, then restart normally. Keep the USB connected. Cancel is available during download. The browser shares the network client, so finish downloads before browsing.
5. Optional **Setup → Automatic updates** saves the choice on this USB. It starts off. When enabled the desktop checks once after networking is ready and then every 24 hours of uptime while the browser is closed. Eligible updates are downloaded and staged. Restart remains manual. Following an unsuccessful trial, re-enable automatic updates explicitly.

~~~powershell
.\tools\preview.ps1
.\tools\setup_usb.ps1 -Image build/preview034/tezzos-usb.img -CheckImage
.\tools\setup_usb.ps1 -Image build/preview034/tezzos-usb.img
.\tools\setup_usb.ps1 -Image build/preview034/tezzos-usb.img -DiskNumber N -WhatIf
.\tools\setup_usb.ps1 -Image build/preview034/tezzos-usb.img -DiskNumber N
~~~

The preview script creates a local P-256 key, encrypted PEM and Windows user-protected password file in %LOCALAPPDATA%\TEZZOS\preview-signing. Subsequent preview builds reuse that key. Its authority applies only to development images built with its public key. A different release key requires a new factory image. A bare build.ps1 -UsbImage with no -UpdatePublicKey rejects downloaded packages. The public channel is independent of these builds. Do not publish a development key, private key, password file or test package.

## If Setup reports session storage

Starting with 0.1.28, normal Desktop retries delayed USB discovery during boot. Run `lsblk` locally or via a paired diagnostics session to inspect USB setup and the actual /home mount. A disk in the UEFI inventory alone does not establish persistence.

- If /home uses session memory, back up important files before restarting. In **F7 → Setup**, choose **Retry USB detection**. On a matching blank factory volume, select **Finish USB setup** to save the current home. Leave the drive connected throughout.
- If Setup finds an existing saved home, back up the RAM files separately and restart to load it. Setup won't merge or overwrite saved data during a retry. If the snapshot is unreadable, preserve the disk for recovery.
- If there is no A/B handoff, start the raw USB in UEFI mode and choose normal Desktop. Do not use `mkpersist` to repair an A/B image. On 0.1.27 with missing buttons and no mounted home, use the corrected raw image on a spare USB.
- **Update → Check for updates** works before enrollment when networking is available. Downloads and installation require a verified, enrolled USB and a trusted release key. Finish any pending restart first.

## Recovery

**Update → Restore previous system → Confirm rollback** switches to the last confirmed slot at the next normal startup, or to the embedded factory system after the first upgrade. A pending trial gets one attempt. Firmware commits a disarmed boot record before executing the candidate. Startup confirms it only after the desktop presents its first frame and finds the same mounted home device. If startup hangs, power cycle with the USB attached. The next normal boot uses the previous system. Safe startup modes use the embedded system and leave pending updates alone. The high-water release sequence stays in place across manual rollback.

The factory bootloader itself is outside OTA coverage. The loader authenticates software packages with a local trust anchor. UEFI Secure Boot and physical tamper protection remain outside this preview. CRC records handle accidental corruption. A physical writer can replace the loader or revert the entire USB. Keep offline backups. A/B protects system images only and does not roll back user data. Two copies of the same raw image have the same media ID. Connect only one TEZZOS system USB at a time.

## Company releases

Use a dedicated signing environment with the matching SDK and a separate deployment identity. Supply TEZZ_SIGN_PASSWORD using a protected secret store or prompt. The keygen command creates an encrypted private PEM and a sibling .pub.pem file and refuses to overwrite an existing key. Keep a recoverable offline backup. Pin the company public key in the factory build before distributing any sticks. Use an increasing sequence number for each release. The factory sequence is the minimum accepted baseline. The example builds a factory at 30 and a release at 31. Bump the version in tezz.mod and the corresponding kernel, shell, loader and VFS version strings together.

~~~powershell
python tools/release.py keygen D:\Signing\tezzos.pem
.\build.ps1 -UsbImage -UpdatePublicKey D:\Signing\tezzos.pub.pem -FactorySequence 30
.\tools\release.ps1 -Sequence 31 -PublicKey D:\Signing\tezzos.pub.pem -PrivateKey D:\Signing\tezzos.pem
~~~

By default the pipeline builds a new USB, signs and verifies the ELF, then stages the package, immutable chunks, index, release page and stable record in build/release-stage. The complete package is also in build/releases/31. Run scratch/test_release.py and the VM checks below before promotion. To deploy from a trusted runner with Paramiko 3.2 or later, set TEZZ_SFTP_HOST, TEZZ_SFTP_PORT, TEZZ_SFTP_USER, TEZZ_SFTP_KEY and optionally TEZZ_SFTP_PASSPHRASE. Configure TEZZ_RELEASE_KEY_SHA256 independently with the lowercase SHA-256 hex digest of the authorized **65-byte uncompressed P-256 public point**. Run `python tools/release.py fingerprint D:\Signing\tezzos.pub.pem` and verify this against the key pinned in the fleet. The server ED25519 host key is pinned in tools/deploy_release.py. The host account must support atomic POSIX rename over SFTP.

Use -PublishStable on a fresh release pipeline run for automatic promotion, or promote the exact tested file separately. The second method needs only the public key and deployment identity.

~~~powershell
python tools/deploy_release.py build/releases/31/tezzos-0.1.30-31.tezupd D:\Signing\tezzos.pub.pem --publish-stable
~~~

The deployer locks the channel, uploads to download.tezzcorp.com, verifies public HTTPS readback, then replaces updates.tezzcorp.com/tezzos/v1/latest/stable.json atomically. It also updates the release page and index. A failure after the stable rename may already be visible. Inspect the live record and retry with the **same signed file**. If a runner is killed, check no publisher is running before removing a stale .release-lock. Retain prior immutable downloads. Never rewind the feed. To recover a faulty public release, sign a corrected build with a higher sequence. Beta, developer and canary remain inactive.

## Format and test coverage

The 52 MiB image has an ESP at LBA 2048 and TEZZFS at 98304. The ESP reserves 24608 sectors. Relative sectors 16 and 24 contain alternating generation records with CRC32. A and B begin at 32 and 12320 and each hold 12288 sectors. The factory kernel is embedded in the EFI file. Home occupies a separate 4 MiB partition with the existing TEZZFS snapshot limits.

A .tezupd file is a 512-byte TZUPD001 header followed by a kernel ELF of at most 6290944 bytes. The first 448 bytes cover the little-endian sequence, exact length, ABI, x86_64-stable target, version and SHA-256 payload digest. The last 64 bytes are raw P-256 ECDSA r and s over the SHA-256 of that prefix. The compact JSON header field carries the same header in lowercase hex. Only the signed fields authorize installation. The updater derives immutable paths from the signed digest and requests 768 KiB chunks, verifies the full payload in memory, writes only the inactive slot and checks every byte before scheduling. The loader repeats signature and digest verification. This format updates the compiled desktop, kernel and bundled drivers. Changing the bootloader, key, ABI or disk layout requires new media.

- scratch/test_release.py checks signature tampering, staging, monotonic publication and simulated remote failures.
- scratch/test_boot_usb.c exercises bounded waits for a late stick, device isolation and a manual retry.
- scratch/test_update.c links the real updater against in-memory media. It tests identity checks, replay refusal, damaged downloads, write, flush and readback failures.
- scratch/test_update_vm.py takes a disposable factory image, two consecutively signed packages above its factory sequence, EDK2 code and vars. It operates on a temporary copy and checks GUI Setup, a bad signature, missing home, A/B startup, automatic fallback, manual rollback and home preservation. Add --online --late-usb for a separate RAM boot, public check, USB hotplug, Setup and cold restart test with a saved note.
- scratch/test_update_https.py takes a staging root, test public key, EDK2 code, vars and log directory. It builds a temporary fixture with a local CA and routes test hostnames to a loopback HTTPS server. The fixture builds its factory one sequence below the staged release. Add --automatic to exercise the F7 opt-in. The fixture never alters product trust roots.

## Verifying the v1 service

The [discovery API](https://updates.tezzcorp.com/tezzos/v1/) has read-only HTTPS resources. No account, device serial, telemetry or client upload is required. Fetch the stable channel directly for each check. The client accepts an x86_64-stable ABI 1 package signed by its embedded key with a sequence higher than the highest confirmed release. A sequence 27 preview USB thus requires sequence 28 or later from that same key. Public release signing and preview signing are separate. Moving to a different root requires new factory media.

| Relative resource | Consumer |
| --- | --- |
| capabilities.json | SDK and monitoring tools can inspect compatible architecture, format, storage, signing and size limits, policy and download paths. |
| latest/stable.json | Settings reads this compact document. Keep it under 8192 bytes and preserve the exact header and install_enabled field encoding generated by release.py. |
| releases/stable/{sequence}.json | Immutable release details include optional plain-text notes, restart requirement, key fingerprint, package and payload digests and each chunk's zero-based payload offset, size and SHA-256. |
| history.json | The 50 most recent promotions, newest first. This index may lag the stable record during publication. |
| recovery.json | Instructions for network, storage, trust, failed trial, manual rollback and user data recovery. |

The download host serves /tezzos/v1/health.bin for a 4096-byte integrity check. For a real release, request /tezzos/v1/{payload_sha256}/{index}.bin or /tezzos/v1/{payload_sha256}/system-{sequence}.tezupd there. The package contains the header and the exact concatenated chunks. Retries by SDK clients may request individual chunks. The Settings client restarts interrupted downloads and verifies the complete signed payload before writing. Release notes and auxiliary API data are advisory. Do not use them to authorize installation, choose an arbitrary network location, replace a trusted key or override the sequence policy.

From TEZZ-OS run the following using the public key for the installed USB. This checks HTTPS responses, MIME, cache policy, all four channels and the binary probe. When a stable release exists it also compares the immutable manifest, complete package, signature and each chunk. The deployment tool verifies actual public download paths before switching stable and repeats the service check afterward.

~~~powershell
python tools/check_updates.py "$env:LOCALAPPDATA/TEZZOS/preview-signing/preview.pub.pem"
~~~

To supply UTF-8 release notes of at most 4096 bytes, use -Notes on tools/release.ps1 or --notes on the Python publish and deployment commands. Use identical notes and signed bytes when retrying a publication. Never overwrite live history or a promoted index with the empty templates from hosting.
