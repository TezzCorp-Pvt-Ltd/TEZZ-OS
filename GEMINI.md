# Working on TEZZOS with Gemini

Gemini can work on this repository as a low-level engineering assistant. Use the checked-out source, toolchain and repeatable tests to measure accuracy. A model's explanation alone does not establish correctness on hardware.

## Start here

Run from the TEZZ-OS repository root. Read `README.md`, `docs/IMPLEMENTATION_PLAN.md` and the Dell guide for the version in `tezz.mod`. Check `git status --short --branch` and preserve existing work. Keep patches focused. Record the exact command, expected behavior and observed result for each change.

This is a freestanding x86-64 OS. Prefer TezzNative for desktop and system logic, C for low-level platform code, and assembly for processor entry and context switching. Keep new dependencies out of the kernel unless they work without a hosted runtime. Generated C, assembly and images under `build/` are disposable outputs.

| Area | Where to trace behavior |
| --- | --- |
| Startup | `boot/uefi.tn`, `boot/uefi_platform.c`, `boot/bios.s`, `boot/boot.s`, `kernel/main.tn` |
| Memory and isolation | `lib/pmem.tn`, `lib/vmem.tn`, `boot/interrupts.s`, `boot/tasks.s.inc`, `kernel/tasks.c`, `kernel/worker.c`, `tools/worker.ld` |
| Desktop and reader | `desktop/main.tn`, `desktop/lib/compositor.tn`, `desktop/lib/browser.tn`, `desktop/web.h` |
| Devices | `drivers/`, `desktop/platform.c`, `lib/hw.tn`. Match PCI or USB identity and revision before applying register definitions. |
| Persistent storage | `drivers/storage.c`, `drivers/ahci.c`, `drivers/install.c`, `lib/tezzfs.tn`, `lib/vfs.tn` |
| Updates | `boot/update.h`, `boot/uefi_update.h`, `drivers/update.c`, `tools/release.py`, `docs/USB_UPDATES.md` |

## Reproduce the baseline

For 0.1.37 the tested parent is [TezzNative 6f114ea6](https://github.com/TezzCorp-Pvt-Ltd/TezzNative/commit/6f114ea6497e85c6e31248aee2f92f019e5a4262) with its TEZZC submodule at `bf2ac5ff`. In a fresh workspace initialize that submodule from the parent with `git submodule update --init TEZZC`. Use a compatible compiler for the host. The expected layout has `../TEZZ/lib`, `../TEZZC/runtime` and `../TEZZC/bin/tezzc.exe`. The parent SDK and OS have separate Git histories.

On Windows use PowerShell with Clang, LLD, xorriso, Python 3 and the Python cryptography package. Use a fresh output directory. The following checks never write to a physical disk device.

```powershell
$env:TEZZ_SDK_ROOT = (Resolve-Path ..).Path
$out = "build/gemini-" + [guid]::NewGuid().ToString("N")
New-Item -ItemType Directory -Path $out | Out-Null
foreach ($test in "web","skl","classic") {
    clang -std=c11 -O2 "scratch/test_$test.c" -o "$out/$test.exe"
    if ($LASTEXITCODE) { throw "Compile failed for $test" }
    & "./$out/$test.exe"
    if ($LASTEXITCODE) { throw "Test failed for $test" }
}
foreach ($test in "native_network","http_methods","network_channels","browser") {
    & ../TEZZC/bin/tezzc.exe run "scratch/test_$test.tn" --bc
    if ($LASTEXITCODE) { throw "Test failed for $test" }
}
python scratch/test_release.py
if ($LASTEXITCODE) { throw "Release fixture failed" }
powershell -NoProfile -ExecutionPolicy Bypass -File ./build.ps1 -OutputDir "$out/guest" -SdkRoot .. -TezzC ../TEZZC/bin/tezzc.exe -UsbImage
if ($LASTEXITCODE) { throw "Guest build failed" }
```

This development image without a configured update key rejects downloaded updates. For VM checks use QEMU x86-64 and matching EDK2 code and variable images. Set the two environment variables below to those local paths. The worker test boots disposable copies twice, once with NX enabled and once without. The display fixture also needs Pillow.

```powershell
$image = "$out/guest/tezzos-usb.img"
python scratch/test_workers_vm.py $image $env:OVMF_CODE $env:OVMF_VARS
if ($LASTEXITCODE) { throw "Worker VM test failed" }
python scratch/test_desktop035_vm.py $image --firmware $env:OVMF_CODE --vars $env:OVMF_VARS --out "$out/panel" --dell-panel --check-workers
if ($LASTEXITCODE) { throw "Desktop VM test failed" }
```

Inspect `browser.png` in the panel output. The worker self-test alone cannot prove text reached the page. On 0.1.37 the Dell owner reported a missing script-generated line while QEMU displayed it. See [physical results](docs/DELL_037.md#physical-dell-results-on-0137).

## Low-level review

- Trace the caller, ABI and error return before editing. Check SysV versus Microsoft x64 calling conventions, shadow space, stack alignment and register preservation at each assembly boundary. Match frame offsets with static assertions.
- Distinguish CPU virtual, physical and DMA addresses. Check overflow before offset or sector arithmetic. Use bounded waits, preserve MMIO ordering and undo partial setup on failure. A mock can confirm register sequences. Real hardware must confirm scanout, pairing and audible playback.
- Keep the worker isolation checks intact. Failure of NX, timer delivery or the boot self-test must leave scripting disabled. Keep untrusted scripts out of kernel execution. Other desktop apps still share privileged execution.
- Use disposable VM disks for installation and rollback. Preserve target identity, flush and readback checks, signature validation and sequence checks. Treat physical writes, remote access and release publication as separate operations requiring explicit scope from the owner.
- Keep credentials, private keys, machine-specific configuration, user data and generated packages outside Git. Never publish a preview as stable or replace live release history with templates. See `hosting/README.md`.

## A reproducible Gemini evaluation

Start with this task in a clean, disposable checkout. Ask Gemini to explain why the Dell cursor probe can report insufficient memory for two different conditions. Request a test-only patch to `scratch/test_skl.c` that covers a seven-block reservation, an eight-block reservation and an end index of 896. Keep the watermark enabled and the other prerequisites valid so the test isolates the allocation check.

Review the result against `drivers/skl_cursor.h`. Require correct inclusive bounds, no GGTT writes or flush on rejection, the existing success and cleanup path, and a passing native test. Reject a patch that relaxes the guard, changes production code for this exercise, or claims physical acceleration based on the mock. Have Gemini show the diff and test output and identify any remaining uncertainty. Repeat from the same commit to compare models.
