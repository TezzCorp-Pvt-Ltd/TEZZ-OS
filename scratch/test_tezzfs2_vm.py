"""Exercise TEZZFS2 against disposable AHCI images, including real cold starts."""
import argparse
from pathlib import Path
from struct import pack, unpack_from
import sys
from tempfile import TemporaryDirectory
from zlib import crc32

from test_tezzfs_vm import COMMIT, guest_command, use_volume, MOUNT
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import tezzfs_image as fs

APP = (Path(__file__).resolve().parents[1] / "examples/hello.tn").read_bytes()
LARGE = bytes(range(256)) * 6101 + b"end"


def entry(name, data=None, parent=0, uid=1000, mode=None):
    mode = mode or (0o700 if data is None else 0o600)
    return (pack(fs.RECORD, parent, 2 if data is None else 1, len(name), len(data or b""),
                 mode, 0, uid, name.encode()), data or b"")


def manifest(records):
    paths = [""]
    result = {}
    for record, content in records:
        parent, kind, length, size, mode, ro, uid, field = unpack_from(fs.RECORD, record)
        path = paths[parent] + "/" + field[:length].decode()
        paths.append(path)
        result[path] = kind, uid, mode, ro, content
    return result


def verify(guest):
    assert MOUNT in guest.log()
    guest_command(guest, "df", "/home TEZZFS v2")
    guest_command(guest, "cat /users/ada/value", "persisted")
    guest_command(guest, "cat /users/bob/private", "No such file or directory")
    guest_command(guest, "tezz launch local.hello", "Hello from a TEZ1 bundle")
    guest_command(guest, "cat /home/.tezz-settings", "savedprefs")


def edit(guest):
    verify(guest)
    guest_command(guest, "write /config/color blue", "Wrote 4 bytes")
    guest_command(guest, "write /var/log saved", "Wrote 5 bytes")
    guest_command(guest, "write /tmp/test volatile", "Wrote 8 bytes")
    guest_command(guest, "write /system/version bad", "failed to write")
    guest.type("cp /home/big /home/dup\n")
    guest_command(guest, "sync", "Home volume full")
    guest.type("rm /home/dup\n")
    guest_command(guest, "sync", COMMIT)


def cold(guest):
    verify(guest)
    guest_command(guest, "cat /config/color", "blue")
    guest_command(guest, "cat /home/var/log", "saved")
    guest_command(guest, "cat /tmp/test", "No such file or directory")


def run(args):
    disk = args.out / "home.img"
    records = [entry("ada"), entry("value", b"persisted", 1), entry("bob", uid=1001),
               entry("private", b"other-user", 3, 1001), entry("apps"),
               entry("local.hello.tez", APP, 5), entry(".tezz-settings", b"savedprefs")]
    with TemporaryDirectory() as tmp:
        legacy = Path(tmp) / "v1.img"
        fs.create(legacy, legacy=True)
        payload = b"".join(record + data for record, data in records)
        with legacy.open("r+b") as out:
            out.seek(512)
            out.write(fs.checked(pack("<8sQIII", b"TZFSSNP1", 9, len(payload), len(records), crc32(payload))))
            out.seek(1024)
            out.write(payload)
        original = legacy.read_bytes()
        migrated = Path(tmp) / "v2.img"
        fs.recover(legacy, migrated, True)
        assert legacy.read_bytes() == original
        use_volume(args, migrated, "migration", verify)
        assert fs.read(migrated)[2] == records
    records += [entry("big", LARGE)] + [entry(f"item{i}", b"") for i in range(140)]
    before = fs.image(records)
    disk.write_bytes(before)
    use_volume(args, disk, "edit", edit)
    committed = disk.read_bytes()
    version, generation, saved, bad = fs.read(disk)
    assert version == 2 and generation == 2 and not bad
    assert manifest(records).items() <= manifest(saved).items()
    assert "/dup" not in manifest(saved)
    use_volume(args, disk, "cold", cold)
    pos = 4096*512
    assert committed[:pos] == before[:pos]
    for name, cut in (("partial", 129*512+512), ("unpublished", len(before)-pos), ("torn", len(before)-pos)):
        data = bytearray(before)
        data[pos+512:pos+cut] = committed[pos+512:pos+cut]
        if name == "torn":
            data[pos:pos+28] = committed[pos:pos+28]
        disk.write_bytes(data)
        assert fs.read(disk)[1:3] == (1, records)
        use_volume(args, disk, name, verify)
    data = bytearray(committed)
    data[pos+129*512+1] ^= 1
    disk.write_bytes(data)
    assert fs.read(disk)[3]
    use_volume(args, disk, "corrupt", verify)
    with TemporaryDirectory() as tmp:
        repaired = Path(tmp) / "repaired.img"
        fs.recover(disk, repaired, False)
        assert fs.read(repaired)[2] == records and disk.read_bytes() == data
        use_volume(args, repaired, "repaired", verify)
    print("PASS migration, app launch, user isolation, settings, large binary, ENOSPC, rollback, repair")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("iso", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--timeout", type=float, default=75)
    opts = parser.parse_args()
    opts.out.mkdir(parents=True, exist_ok=True)
    run(opts)
