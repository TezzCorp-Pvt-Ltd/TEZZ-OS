"""Verify persistent home across cold boots of a private UEFI USB image copy."""
import argparse
import re
from hashlib import sha256
from pathlib import Path
from shutil import copyfile
from struct import unpack_from
from subprocess import PIPE, Popen
from tempfile import TemporaryDirectory
from time import sleep
from zlib import crc32

from test_uefi_vm import Guest
from test_tezzfs_vm import MOUNT, guest_command


def boot(args, folder, disk, generation, text, update):
    nvram = copyfile(args.vars, folder / "vars.fd")
    serial = folder / "serial.log"
    serial.write_bytes(b"")
    command = [
        args.qemu, "-machine", "q35", "-cpu", "max", "-m", args.memory,
        "-nic", "none", "-vga", "std", "-display", "none", "-no-reboot",
        "-qmp", "stdio", "-monitor", "none", "-serial", "file:"+serial.as_posix(),
        "-drive", f"if=pflash,format=raw,readonly=on,file={args.firmware.as_posix()}",
        "-drive", f"if=pflash,format=raw,file={nvram.as_posix()}",
        "-device", "qemu-xhci,id=xhci",
        "-drive", f"if=none,format=raw,id=stick,file={disk.as_posix()}",
        "-device", "usb-storage,bus=xhci.0,drive=stick,bootindex=1",
    ]
    with Popen(command, stdin=PIPE, stdout=PIPE) as vm:
        try:
            guest = Guest(vm, folder, 90)
            guest.until(lambda: "[Desktop] First frame" in guest.log(), "desktop startup")
            assert MOUNT in guest.log(), guest.log()
            if generation == 1:
                sleep(0.5)
                guest.type(update)
                guest.key("ctrl", "s")
                sleep(0.5)
                generation += 1
            guest.key("f1")
            sleep(0.5)
            guest_command(guest, "lsblk", f"Snapshot {generation} ")
            assert "TEZZFS USB" in guest.log(), guest.log()
            guest_command(guest, "free", "(4 KiB each)")
            counts = re.search(r"Pages managed (\d+)\s+allocated (\d+)\s+free (\d+)", guest.log())
            assert counts, guest.log()
            managed, used, free = map(int, counts.groups())
            assert managed == used + free and used > 0 and free > 0
            if args.memory == "5G":
                assert managed > 1048576, managed
            guest_command(guest, "cat /home/desktop-note.txt", "\n"+(text or update)+"\n")
            if generation == 3:
                guest_command(guest, "write /home/desktop-note.txt bad", "failed to write")
                guest_command(guest, "cat /home/desktop-note.txt", "\nbravo\n")
            if text and update:
                guest_command(guest, "chmod 400 /home/desktop-note.txt", "Permissions updated")
                guest_command(guest, "write /home/desktop-note.txt bad", "failed to write")
                guest_command(guest, "chmod 600 /home/desktop-note.txt", "Permissions updated")
                guest_command(guest, "write /home/desktop-note.txt "+update, f"Wrote {len(update)} bytes")
                guest_command(guest, "chmod 400 /home/desktop-note.txt", "Permissions updated")
                guest_command(guest, "sync", "TEZZFS /home committed.")
            print(f"Generation {generation} read {text!r} wrote {update!r}", flush=True)
            print(guest.log().split("TEZZFS USB")[-1][-900:], flush=True)
            guest.call("quit")
            vm.wait(timeout=10)
        finally:
            if vm.poll() is None:
                vm.kill()


def verify(args, folder):
    disk = copyfile(args.image, folder / "test.img")
    data = disk.read_bytes()
    fat, count = unpack_from("<II", data, 454)
    start, size = unpack_from("<II", data, 470)
    assert data[510:512] == b"\x55\xaa" and fat+count == start
    assert unpack_from("<I", data, fat*512+32)[0] == count
    assert size >= 4099 and len(data) == (start+size)*512
    home = start*512
    for offset, magic, length in [(home, b"TZFSVOL1", 20), (home+512, b"TZFSSNP1", 28)]:
        assert data[offset:offset+8] == magic
        assert crc32(data[offset:offset+length]) == unpack_from("<I", data, offset+length)[0]
    before = sha256(data[:home]).digest()
    boot(args, folder, disk, 1, "", "alpha")
    boot(args, folder, disk, 2, "alpha", "bravo")
    boot(args, folder, disk, 3, "bravo", "")
    # Generation three occupies slot zero. Corrupt its payload in this copy only.
    with disk.open("r+b") as stream:
        stream.seek(home+1024)
        stream.write(b"\xff")
    boot(args, folder, disk, 2, "alpha", "")
    assert sha256(disk.read_bytes()[:home]).digest() == before
    print("Cold boots, snapshot fallback and unchanged boot partition passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--vars", type=Path, required=True)
    parser.add_argument("--memory", default="512M")
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    with TemporaryDirectory() as tmp:
        verify(parser.parse_args(), Path(tmp))
