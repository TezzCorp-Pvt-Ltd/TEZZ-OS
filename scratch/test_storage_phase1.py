"""Use only temporary file-backed disks. Exercise GPT on AHCI and A/B USB isolation."""
from argparse import ArgumentParser
from pathlib import Path
from shutil import copyfile
from struct import pack_into
from tempfile import TemporaryDirectory
from uuid import UUID, uuid4
from zlib import crc32

from test_tezzfs_vm import use_volume, guest_command, COMMIT, MOUNT, verify_unrecognized
from test_update_vm import boot, record, HOME
from test_tezzfs2_vm import fs, manifest

TYPE = UUID("a13bc902-b24c-45cb-9858-de7ab5273fa9").bytes_le
SIZE = 16384
START = 4096
END = START + 8192


def gpt(volume, kind=TYPE):
    assert len(volume) == 8192*512
    data = bytearray(SIZE*512)
    data[450] = 0xee
    pack_into("<II", data, 454, 1, SIZE-1)
    data[510:512] = b"\x55\xaa"
    entries = bytearray(128*128)
    pack_into("<16s16sQQ", entries, 0, uuid4().bytes_le, uuid4().bytes_le, 2048, START-1)
    pack_into("<16s16sQQ", entries, 97*128, kind, uuid4().bytes_le, START, END-1)
    guid = uuid4().bytes_le
    for here, other, table in [(1, SIZE-1, 2), (SIZE-1, 1, SIZE-33)]:
        data[table*512:(table+32)*512] = entries
        pos = here*512
        pack_into("<8sIIIIQQQQ16sQIII", data, pos, b"EFI PART", 65536, 92, 0, 0,
                  here, other, 34, SIZE-34, guid, table, 128, 128, crc32(entries))
        pack_into("<I", data, pos+16, crc32(data[pos:pos+92]))
    data[START*512:END*512] = volume
    return data


def create(guest):
    assert MOUNT in guest.log()
    guest_command(guest, "lsblk", "partition 98  LBA 4096  sectors 8192")
    assert "GPT verified  selected for /home" in guest.log()
    guest_command(guest, "write /home/probe.txt saved", "Wrote 5 bytes")
    guest_command(guest, "sync", COMMIT)


def test(args, work):
    usb = copyfile(args.usb, work/"usb.img")
    blank = usb.read_bytes()[HOME:HOME+8192*512]
    assert blank.startswith(b"TZFSVOL2")
    disk = work/"sata.img"
    before = gpt(blank)
    disk.write_bytes(before)
    args.readonly_home = True
    args.check_storage = False
    boot(args,work,"protected","Factory USB")
    assert usb.read_bytes() == args.usb.read_bytes() and disk.read_bytes() == before
    args.readonly_home = False
    for fault in ("always","once"):
        args.flush_fault = fault
        boot(args,work,"setup","Factory USB",True)
        result = usb.read_bytes()
        assert disk.read_bytes() == before
        assert record(result)[44] == int(fault=="once")
        version, generation, files, bad = fs.read(usb)
        assert version==2 and not bad and generation==(2 if fault=="once" else 1)
        if fault=="always":
            assert not files and result[:HOME] == args.usb.read_bytes()[:HOME]
        else:
            assert manifest(files)["/.tezz-settings"][-1].startswith(b"TZ2")
        print("PASS USB flush injection",fault,flush=True)
        copyfile(args.usb,usb)
    args.flush_fault = None
    args.check_storage = True
    boot(args,work,"setup","Factory USB",True)
    assert record(usb.read_bytes())[44] == 1
    version, generation, files, bad = fs.read(usb)
    assert (version,generation)==(2,2) and not bad
    assert manifest(files)["/.tezz-settings"][-1].startswith(b"TZ2")
    assert disk.read_bytes() == before
    print("PASS UEFI GUI Setup wrote only to boot USB", flush=True)
    # Another disk carries a valid TEZZFS marker under an unrelated partition type.
    args.other_sata = work/"unrelated.img"
    unrelated = gpt(blank,uuid4().bytes_le)
    args.other_sata.write_bytes(unrelated)
    use_volume(args,disk,"gpt",create)
    after = disk.read_bytes()
    assert before != after
    assert before[:(START+4096)*512] == after[:(START+4096)*512]
    assert before[(START+8191)*512:] == after[(START+8191)*512:]
    use_volume(args,disk,"cold",lambda g: guest_command(g,"cat /home/probe.txt","saved"))
    assert args.other_sata.read_bytes() == unrelated
    print("PASS GPT partition 98, cold boot and unrelated disk protection", flush=True)
    args.other_sata.write_bytes(after)
    use_volume(args,disk,"ambiguous",verify_unrecognized)
    assert args.other_sata.read_bytes() == after and disk.read_bytes() == after
    args.other_sata = None
    def inventory_only(guest):
        verify_unrecognized(guest)
        guest_command(guest, "lsblk", "partition 98  LBA 4096  sectors 8192")
        assert "protective size mismatch, read-only  inventory only" in guest.log()
        assert "Protective MBR start 1  sectors 4294967295  expected 1 / 16383" in guest.log()
    saturated = bytearray(after)
    pack_into("<I", saturated, 458, 0xffffffff)
    disk.write_bytes(saturated)
    use_volume(args,disk,"protective-size",inventory_only)
    assert disk.read_bytes() == saturated
    print("PASS protective size mismatch, GPT inventory only", flush=True)
    broken = bytearray(after)
    broken[-512+16] ^= 1
    disk.write_bytes(broken)
    use_volume(args,disk,"bad-backup",verify_unrecognized)
    assert disk.read_bytes() == broken
    print("PASS duplicate homes and corrupt backup refused without writes")


if __name__ == "__main__":
    parser = ArgumentParser()
    for field in ("iso", "usb", "firmware", "vars"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--qemu",default="qemu-system-x86_64")
    parser.set_defaults(check_storage=True, online=False, timeout=90)
    args = parser.parse_args()
    if not __debug__:
        parser.error("assertions required")
    with TemporaryDirectory() as directory:
        args.out = Path(directory)
        test(args,args.out)
