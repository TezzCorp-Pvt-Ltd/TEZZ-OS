# TEZZOS 0.1.25 USB workspace

This build is for testing on removable media. Keep the previous working stick. Write `tezzos-usb.img` only to a spare USB drive after checking its SHA-256 file. Reimaging erases the destination. No laptop installation is required. The hybrid ISO is useful for a VM or recovery.

Boot normally and use **F1** to run `version` and `lsblk`. Look for 0.1.25 and `TEZZFS USB`. A recognized TEZZFS volume on AHCI can take precedence. If you see `Session memory`, changes will disappear on reboot. Keep the mounted drive connected. A snapshot holds up to 1 MiB including metadata and has no encryption. Use non-sensitive test files.

## Desktop

- **F2 Settings** has Desktop, Date & time, Display and Devices pages. Display changes software brightness for the session. The XRGB path compares pixels in RAM and scales changed spans before writing the framebuffer. Devices opens the USB list and provides a short PC speaker tone. Some laptops have no audible PC speaker.
- **F3 Notes** starts on `/home/desktop-note.txt`. Enter splits a line. Up and Down select lines. Backspace at the start joins with the preceding line. Enlarge the window for a wrapped preview around the current line. Ctrl+S saves the active file. Files must be editable text up to 4096 bytes with lines up to 511 bytes. LF and CRLF are accepted. Mixed endings can change as lines are inserted.
- **F4 Files** opens home. Select a text file and choose **Edit** to load it in Notes. Save pending edits first. To save under a new name, open Files, navigate to the folder, type a fresh name and click **Save as**. A change on disk or by a local or remote editor can cause a save conflict. Use **Save as** to keep the local edits. **Copy** records the selected file path. **Paste** copies the current contents using the original name or the typed name. **Rename** uses the typed name. These actions operate on files and refuse existing destinations. Click **Sync** to commit home.
- **F5 Browser** renders text and links with selected CSS rules including visibility, whitespace, alignment, text and background colors. Inline attribute-free scripts can emit text with `document.write` and `document.writeln` using quoted strings joined by `+`. Unsupported scripts are skipped. There is no DOM, external script loading, general JavaScript runtime, image rendering or modern CSS layout.
- **F6 Network** connects to Wi-Fi. Use `net` to verify the lease before pairing.

## File permissions

The normal session uses UID 1000. `ls` shows mode bits. `chmod 400 /home/test.txt` makes a file owner-readable. `chmod 600 /home/test.txt` restores owner writes. Directories retain owner search permission. The VFS checks owner or other bits. Group membership, login accounts and isolated user processes are still pending. The old `super` shortcut is disabled. All built-in code still runs in a shared kernel address space. Physical possession of a drive allows access outside these checks.

## SSH file exchange

1. On the laptop run `ssh on`. On another computer on the same trusted LAN, run `python tools/tezz_ssh.py 192.168.1.18` from the project directory, replacing the example IP with the current one from `net`. Leave out `report` to keep the interactive prompt open.
2. Follow the [fingerprint checks](tezz_desktop.md#ssh-diagnostics) for both host and pending client. Use `ssh allow` locally only after an exact match. Pairing starts with diagnostics.
3. Inspect `/home/share` before enabling access. Run `ssh share` locally to create the directory if necessary and let the paired client read and change supported files in it. Existing files in that directory become available immediately subject to file permissions.
4. In the remote prompt try `put example.txt Hello`, `get example.txt` and `replace example.txt Edited`. Verify the result locally with `cat /home/share/example.txt`. Use `ssh unshare` locally to return to diagnostics or `ssh off` to end access. A new pairing window starts with file access disabled.
5. Use `sync` on the laptop to persist changes. Other actions that sync home, such as saving Notes, may also commit shared files. Revoking access does not remove files or undo edits.

SSH is off at boot. Only one paired key can connect during the 15-minute window. The service accepts simple names up to 31 ASCII characters using letters, digits, underscore, hyphen and non-leading dots. New files are capped at 16 directory entries. Transfers support printable ASCII, tabs and CR/LF up to 4096 bytes per file through SSH exec. Interactive commands are single lines up to 512 bytes including the command and name. Keep input chunks under 256 bytes. The helper uses a disposable key. SFTP, arbitrary remote commands and remote program execution are unavailable. Keep port 2222 private. The kernel SSH implementation still needs independent review.

## Removable media

Use **Files → Devices** to refresh device information. Connect one source directly after desktop startup. Transfers can briefly block input. Both importers skip existing destinations, support individual files up to 64 KiB and copy at most 16 files or 128 KiB per action. Import is one-way. If interrupted, check for already completed files before retrying. Use **Sync** after review.

- **USB in** or `usb import` copies supported regular files from the root of an additional FAT16 or FAT32 drive to `/home/USB`. Use 512-byte sectors, a bare FAT volume or a primary MBR partition. Use simple 8.3 names. Long names may appear as short aliases. Subfolders, exFAT and NTFS are unsupported.
- **Phone** or `usb phone` requests an MTP session on an unlocked USB phone in File Transfer mode. Create `TEZZOS` at the top of the first phone storage with a few small files inside. Import checks the first 96 entries of each directory, accepts simple ASCII names and copies into `/home/Phone`. Reconnect after a timeout. The implementation uses a standard still-image USB interface with bulk IN and OUT endpoints. Charging, ADB and tethering interfaces cannot supply files. The protocol has simulated tests only. Confirm compatibility on the POCO F7.
- Bluetooth USB interface detection is informational. Pairing, profiles and audio streaming remain unavailable.

## Local TezzNative console

Create `demo.tn` through Notes and Files. In Terminal run `tezz run /home/demo.tn`. Expect `14` and exit code zero.

```tn
fn main() -> int:
  a:int = 2+3*4
  say a
  ret 0
```

The bounded interpreter supports one `main`, integer variables, assignment, basic arithmetic, `say`, `vga.print`, line comments and a final exit code from 0 to 255. It limits source and output to 4096 bytes each and variables to 32. Unsupported statements fail with a line number. The complete SDK compiler, modules, user-defined functions, native execution and system calls are outside this interpreter.

## Verification and remaining work

Build from the TEZZ-OS root. Supply local OVMF paths in the two environment variables.

```powershell
powershell -ExecutionPolicy Bypass -File build.ps1 -Iso -UsbImage
python scratch/test_workspace_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS
python scratch/test_workspace_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS --fat32 --gui
python scratch/test_usb_home_vm.py build/tezzos-usb.img --firmware $env:OVMF_CODE --vars $env:OVMF_VARS --memory 5G
python scratch/test_ssh_vm.py build/tezzos.iso --out build/ssh
python scratch/test_https_vm.py build/tezzos.iso --out build/web
tezzc run scratch/test_browser.tn --bc
tezzc run scratch/test_runner.tn --bc
clang -std=c11 -O2 scratch/test_mtp.c -o build/test-mtp.exe
.\build\test-mtp.exe
```

### Test record

- QEMU passed BIOS and UEFI startup, USB on the 1366x768 panel, recovery desktop, Ethernet, USB tethering and OpenSSH key approval, file access and revocation. Both SSH sessions with a PTY and sessions using pipes passed with normal OpenSSH logging. Earlier verbose PTY runs timed out.
- The GUI fixture verified multiline Save as, copy, paste, rename, opening the renamed file, editing and saving back to it. It compared framebuffer bytes at 70%, 40% and restored 100%. The FAT16 text and FAT32 binary import fixtures verified exact contents and unchanged source media. A 5 GiB guest retained permissions across cold boots and recovered a previous snapshot with the boot partition unchanged.
- The mock MTP reader passed binary data, duplicate name, invalid path, transaction mismatch, timeout and refusal cases. The xHCI tests checked bulk endpoint selection separately. Wi-Fi station, encrypted DHCP, browser parser and interpreter fixtures passed.
- Live HTTPS requests succeeded for example.com. Separate responses produced hostname and expiration errors as expected. The full sequence timed out on some requests, including the self-signed certificate case. This leaves the live certificate suite incomplete.
- Physical Dell, Android, USB, sound, display and Wi-Fi behavior for this revision remains unverified.

Before daily use, verify actual hardware transfers and disconnects, memory isolation and the remote service, then add authenticated accounts, full compiler support, a sandboxed web runtime, bidirectional storage, Bluetooth profiles, HD Audio, native panel backlight and accelerated graphics. Retain the software fallback during GPU development.
