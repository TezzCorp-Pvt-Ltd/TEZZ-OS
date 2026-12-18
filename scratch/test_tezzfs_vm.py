"""Test TEZZFS on a real QEMU AHCI disk across cold boots and corrupt snapshots."""

import argparse
from hashlib import sha256
import json
from pathlib import Path
from shutil import copyfile
from struct import pack, unpack_from
from subprocess import PIPE, Popen
from zlib import crc32

from test_uefi_vm import Guest


SECTOR = 512
BANK_SECTORS = 2049
COMMIT = "TEZZFS /home committed."
MOUNT = "[TEZZFS] Mounted persistent /home"
LARGE_FILE = bytes(range(256)) * 300


def seed_large_file(path):
    name = b"large.bin".ljust(32, b"\0")
    record = pack("<HBBIHHI32s", 0, 1, 9, len(LARGE_FILE), 0o644, 0, 0, name)
    payload = record + LARGE_FILE
    header = pack("<8sQIII", b"TZFSSNP1", 1, len(payload), 1, crc32(payload))
    with path.open("r+b") as disk:
        disk.seek(SECTOR)
        disk.write((header + pack("<I", crc32(header))).ljust(SECTOR, b"\0"))
        disk.write(payload)


def guest_command(guest, command, result):
    before = len(guest.log())
    guest.type(command + "\n")
    guest.until(lambda: result in guest.log()[before:], result)


def use_volume(args, path, tag, scenario, *, uefi=False):
    out = args.out / tag
    out.mkdir(parents=True, exist_ok=True)
    serial = out / "serial.log"
    serial.write_bytes(b"")
    command = [
        args.qemu, "-machine", "q35" + (",smm=on" if uefi else ""),
        "-cpu", "qemu64", "-m", "512M", "-cdrom", args.iso.as_posix(), "-boot", "d",
        "-drive", f"if=none,format=raw,cache=writeback,id=tezzfs,file={path.as_posix()}",
        "-device", "ide-hd,bus=ide.4,drive=tezzfs",
        "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
        "-serial", "file:" + serial.as_posix(), "-vga", "std",
    ]
    other = getattr(args, "other_sata", None)
    if other:
        command += ["-drive", f"if=none,format=raw,id=other,file={other.as_posix()}",
                    "-device", "ide-hd,bus=ide.3,drive=other"]
    if uefi:
        nvram = out / "vars.fd"
        copyfile(args.vars, nvram)
        command += ["-drive", f"if=pflash,format=raw,readonly=on,file={args.firmware.as_posix()}",
                    "-drive", f"if=pflash,format=raw,file={nvram.as_posix()}",
                    "-global", "driver=cfi.pflash01,property=secure,value=on", "-nic", "none"]
    with (out / "qemu.log").open("wb") as log, Popen(command, stdin=PIPE, stdout=PIPE, stderr=log) as process:
        try:
            guest = Guest(process, out, args.timeout)
            guest.until(lambda: "[Desktop] First frame" in guest.log(), "desktop startup")
            guest.key("f1")
            if uefi:
                assert "UEFI Secure Boot active" in guest.log()
            scenario(guest)
            guest.call("quit")
            process.wait(timeout=10)
        finally:
            if process.poll() is None:
                process.terminate()
                process.wait(timeout=10)


def create_files(guest):
    assert MOUNT in guest.log(), guest.log()
    guest.type("mkdir /home/docs\n")
    guest_command(guest, "write /home/docs/note.txt alpha", "Wrote 5 bytes")
    guest.type("touch /home/docs/empty.txt\n")
    guest_command(guest, "sync", COMMIT)


def update_files(guest):
    assert MOUNT in guest.log(), guest.log()
    guest_command(guest, "cat /home/docs/note.txt", "alpha")
    guest_command(guest, "stat /home/docs/empty.txt", "File: empty.txt")
    guest_command(guest, "append /home/docs/note.txt beta", "Wrote 9 bytes")
    guest.type("rm /home/docs/empty.txt\n")
    guest_command(guest, "write /home/temp.txt nevercommit", "Wrote 11 bytes")
    guest.type("rm /home/temp.txt\n")
    guest_command(guest, "sync", COMMIT)
    guest_command(guest, "write /home/unsaved.txt volatile", "Wrote 8 bytes")


def verify_files(guest):
    assert MOUNT in guest.log(), guest.log()
    guest_command(guest, "cat /home/docs/note.txt", "alphabeta")
    for file in ("docs/empty.txt", "temp.txt", "unsaved.txt"):
        guest_command(guest, f"cat /home/{file}", "No such file or directory")


def verify_recovery(guest):
    assert MOUNT in guest.log(), guest.log()
    guest_command(guest, "cat /home/docs/note.txt", "alpha")
    guest_command(guest, "stat /home/docs/empty.txt", "File: empty.txt")
    guest_command(guest, "cat /home/unsaved.txt", "No such file or directory")


def recover_and_commit(guest):
    verify_recovery(guest)
    guest_command(guest, "append /home/docs/note.txt gamma", "Wrote 10 bytes")
    guest_command(guest, "sync", COMMIT)


def verify_repaired(guest):
    assert MOUNT in guest.log(), guest.log()
    guest_command(guest, "cat /home/docs/note.txt", "alphagamma")
    guest_command(guest, "stat /home/docs/empty.txt", "File: empty.txt")


def interrupted_updates(args, previous, committed):
    """Replay the write order using two actual disk states from the guest."""
    banks = (SECTOR, (BANK_SECTORS + 1) * SECTOR)
    offset = max(banks, key=lambda start: unpack_from("<Q", committed, start + 8)[0])
    active = next(start for start in banks if start != offset)
    assert previous[active:active + BANK_SECTORS * SECTOR] == committed[active:active + BANK_SECTORS * SECTOR]
    generation, size = unpack_from("<QI", committed, offset + 8)
    assert generation == unpack_from("<Q", previous, active + 8)[0] + 1
    start = offset + SECTOR
    end = start + ((size + SECTOR - 1) // SECTOR) * SECTOR
    assert start + SECTOR < end <= offset + BANK_SECTORS * SECTOR
    # A partial payload, a fully flushed payload with the old header, then
    # a torn header. No case may expose the newer directory or file data.
    for tag, header_bytes, stop in (("partial-data", 0, start + SECTOR),
                                    ("before-header", 0, end), ("torn-header", 28, end)):
        disk = bytearray(previous)
        disk[start:stop] = committed[start:stop]
        disk[offset:offset + header_bytes] = committed[offset:offset + header_bytes]
        assert disk != previous and disk != committed, tag
        path = args.out / (tag + ".img")
        path.write_bytes(disk)
        if tag == "torn-header":
            use_volume(args, path, tag, recover_and_commit)
            use_volume(args, path, "repaired", verify_repaired, uefi=bool(args.firmware))
        else:
            use_volume(args, path, tag, verify_recovery)
            assert path.read_bytes() == disk, "read-only recovery changed the volume"


def verify_corrupt(guest):
    assert "[TEZZFS] Volume could not be mounted" in guest.log(), guest.log()
    assert MOUNT not in guest.log()
    guest_command(guest, "sync", "Could not commit /home")


def verify_unrecognized(guest):
    assert MOUNT not in guest.log()
    guest_command(guest, "sync", "No TEZZFS volume is mounted")


def corrupt(path, *, latest_only):
    start = (SECTOR, (BANK_SECTORS + 1) * SECTOR)
    with path.open("r+b") as disk:
        if latest_only:
            generations = []
            for offset in start:
                disk.seek(offset)
                generations.append(unpack_from("<Q", disk.read(16), 8)[0])
            disk.seek(start[generations.index(max(generations))] + SECTOR)
            data = disk.read(1)
            disk.seek(-1, 1)
            disk.write(bytes([data[0] ^ 128]))
        else:
            for offset in start:
                disk.seek(offset)
                disk.write(bytes(32))


def main():
    if not __debug__:
        raise RuntimeError("This verifier requires Python assertions")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("blank_volume", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--firmware", type=Path)
    parser.add_argument("--vars", type=Path)
    parser.add_argument("--desktop-volume", type=Path, help="Cold-boot the volume saved by test_uefi_vm.py")
    parser.add_argument("--timeout", type=float, default=75)
    args = parser.parse_args()
    if bool(args.firmware) != bool(args.vars):
        parser.error("--firmware and --vars must be used together for Secure Boot")
    args.iso = args.iso.resolve(strict=True)
    args.out = args.out.resolve()
    args.out.mkdir(parents=True, exist_ok=True)
    disk = args.out / "volume.img"
    copyfile(args.blank_volume, disk)
    seed_large_file(disk)
    use_volume(args, disk, "01-create", create_files)
    previous = disk.read_bytes()
    use_volume(args, disk, "02-update", update_files, uefi=bool(args.firmware))
    use_volume(args, disk, "03-read", verify_files)
    assert disk.read_bytes().count(LARGE_FILE) == 2
    interrupted_updates(args, previous, disk.read_bytes())
    corrupt(disk, latest_only=True)
    use_volume(args, disk, "04-recover", verify_recovery)
    corrupt(disk, latest_only=False)
    before = sha256(disk.read_bytes()).hexdigest()
    use_volume(args, disk, "05-corrupt", verify_corrupt)
    assert sha256(disk.read_bytes()).hexdigest() == before
    unrecognized = args.out / "unrecognized.img"
    unrecognized.write_bytes(bytes(args.blank_volume.stat().st_size))
    before = sha256(unrecognized.read_bytes()).hexdigest()
    use_volume(args, unrecognized, "06-unrecognized", verify_unrecognized)
    assert sha256(unrecognized.read_bytes()).hexdigest() == before
    if args.desktop_volume:
        desktop = args.out / "desktop-copy.img"
        copyfile(args.desktop_volume, desktop)
        def verify_desktop(guest):
            assert MOUNT in guest.log(), guest.log()
            guest_command(guest, "cat /home/desktop-note.txt", "tezz42")
        use_volume(args, desktop, "07-desktop-cold-read", verify_desktop, uefi=bool(args.firmware))
    print(json.dumps({"status": "pass", "image_sha256": sha256(args.iso.read_bytes()).hexdigest(),
                      "backend": "Q35 SATA/AHCI", "secure_boot_storage": bool(args.firmware),
                      "checks": ["nested files", "empty file", "multi-command DMA", "append", "delete", "cold boots",
                                 "uncommitted changes", "partial payload", "interrupted header publication",
                                 "torn header", "recommit after recovery", "corrupt snapshot rollback", "refuse corrupt volume",
                                 "leave unrecognized disk byte-identical"] +
                                (["desktop note after cold boot"] if args.desktop_volume else [])}, indent=2))


if __name__ == "__main__":
    main()
