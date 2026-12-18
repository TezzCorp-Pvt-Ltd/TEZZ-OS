# Building and installing .tez apps on TEZZOS 0.1.26

This build includes a starter toolchain for small console apps. The editor, project generator, evaluator, packer, installer and launcher are in the boot image. You can try them without a separate SDK download.

## First app

1. In Terminal run `lsblk`. Check which volume backs `/home`. A RAM session loses files at reboot. On TEZZFS, use `sync` and confirm a successful commit before powering down.
2. Run `tezz new local.demo`. Open `/home/local.demo.tn` in Files, choose **Edit**, change the greeting in Notes and save with **Ctrl+S**. Keep the first line.
3. Return to Terminal and run the following commands. The default project prints a greeting and `42`.

```text
tezz run /home/local.demo.tn
tezz pack /home/local.demo.tn
tezz info /home/local.demo.tez
tezz install /home/local.demo.tez
tezz list
tezz launch local.demo
sync
```

Use `cat /doc/apps.txt` for offline help. To skip the editing step, try `tezz info /doc/hello.tez` and `tezz install /doc/hello.tez`. Its ID is `com.tezzcorp.hello`.

## Build on a development computer

The optional [host packer](../tools/tezpack.tn) uses the same manifest parser and console evaluator as the guest. From the TEZZ-OS directory in a Windows checkout with the parent TezzNative SDK, use a fresh output path for the bundle.

```powershell
$env:TEZZ_SDK_ROOT = (Resolve-Path ..).Path
& ../TEZZC/bin/tezzc.exe buildexe tools/tezpack.tn tezpack.exe
& ./tezpack.exe examples/hello.tn hello.tez
```

The packer produces the unsigned file `hello.tez` with ID `local.hello`. The Windows executable stays on your development machine. Copy the bundle to the root of a separate FAT16 or FAT32 USB drive with an 8.3 filename. Connect it to TEZZOS after boot. Click **Files → USB in**, select `HELLO.TEZ`, review the contents, then choose **Install**. The extension check accepts upper and lower case. Use the actual filename spelling in Terminal.

```text
tezz info /home/USB/HELLO.TEZ
tezz install /home/USB/HELLO.TEZ
tezz launch local.hello
tezz remove local.hello
sync
```

For the POCO, see [phone transfer](WORKSPACE_0.1.25.md#removable-media). Look in `/home/Phone`. Existing imports are skipped. Use a new short name each time you transfer an updated bundle.

## What goes in the bundle

```tn
// TEZ1 local.demo 1.0.0
fn main() -> int:
  say "Hello from TEZZOS"
  say 6*7
  ret 0
```

The TEZ1 wire format is a single ASCII text file up to 4096 bytes including its first line. Packing validates the manifest and evaluates the program with the bounded console interpreter, then copies the bytes into `/home/<id>.tez`. It refuses to replace an existing file. There are no archives, embedded executables, dependencies or installation scripts.

* Use `// TEZ1 <id> <version>` with single spaces and LF or CRLF. Omit a byte order mark.
* IDs have 3 to 27 characters with at least two dot-separated parts. Start each part with a lowercase ASCII letter. Additional letters and digits are allowed. The limit leaves space for `.tez` in a 31-byte filename.
* Use three decimal version components of one to five digits each. Zero is allowed. Omit leading zeros.
* Use one `fn main() -> int:` block with consistent indentation, up to 32 integer variables, integer expressions, literal strings, `say`, `vga.print` and a final `ret` from 0 through 255. Output is bounded. The interpreter has no imports, networking, pointers, device access or filesystem calls.

## Install, update and remove

Review the source in Files before installing. Select a `.tez` outside `/home/apps` and choose **Install**. The same action becomes **Run** inside `/home/apps`. An installed bundle is the file `/home/apps/<id>.tez`. Allow a second for the desktop to refresh. Minimize windows with Esc to see **APP** tiles, built-in tools and visible **FILE** items from the top of `/home`. Clicking an app shows its console output in Files. Clicking a file previews it. Use **Next page** if the list is long.

For an update, keep the previous working bundle somewhere outside `/home/apps`, for example in a separate backup folder. Move the old packed output out of the way before packing the revised source. Run `tezz info` on the new file and check the ID and version. Remove the installed copy, install the new file and test it before syncing. For rollback, remove the new copy and reinstall the saved bundle. Replacement is manual and non-atomic.

```text
tezz remove local.demo
tezz list
sync
```

Removal checks the installed ID and removes only the installed file. The editable source and packed copy remain. A corrupt or renamed bundle can be inspected and deleted manually in Files. Use **Sync** on persistent storage.

## Corporate and OS packaging decision

| Purpose | Format | Policy |
| --- | --- | --- |
| Editable source | `.tn` | Keep source under version control. |
| User and company console apps | `.tez` version TEZ1 | Same format and per-user installation. Use `local.demo` for local work or an organization-controlled reverse-domain ID such as `com.tezzcorp.hello`. |
| Compiled SDK, GUI apps and libraries | Future versioned package | Define a stable user ABI, resource list, target architecture, integrity hashes, permissions and publisher signatures before admitting native code. |
| Kernel, drivers and OS upgrades | Separate signed system update process, proposed | Keep system writes outside the user app installer. Require a recovery path, staged verification and rollback. |

A corporate name or extension provides no proof of origin. TEZ1 bundles are unsigned. Anyone can write a publisher ID. The current app list is a directory listing, and launch validates the file again. There is no publisher trust store or isolated native process boundary. Use trusted examples on a test machine.

For a future installable TezzNative SDK, ship compiler, linker, libraries, headers, debugger and examples as a versioned toolchain after process isolation and filesystem permissions are enforced at the syscall boundary. Test a clean install, offline build, app execution, interrupted upgrade, rollback and uninstall while preserving projects. Current [networking APIs](NETWORK_SDK.md) are available to compiled programs integrated into the OS build.
