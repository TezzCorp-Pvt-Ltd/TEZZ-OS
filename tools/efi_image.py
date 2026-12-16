"""Build the fixed-layout FAT16 El Torito volume used by the x64 UEFI loader."""

import argparse
from pathlib import Path
from struct import pack_into, unpack_from, iter_unpack


SECTOR = 512
SECTORS = 32768
FAT_SECTORS = 128
ROOT_ENTRIES = 512
ROOT_START = (1 + 2 * FAT_SECTORS) * SECTOR
DATA_START = ROOT_START + ROOT_ENTRIES * 32
CLUSTERS = (SECTORS * SECTOR - DATA_START) // SECTOR


def directory_entry(name: bytes, cluster: int, size: int = 0, directory: bool = False) -> bytes:
    entry = bytearray(32)
    entry[:11] = name
    entry[11] = 0x10 if directory else 0x20
    date = (2026 - 1980) << 9 | 1 << 5 | 1
    pack_into("<H", entry, 16, date)
    pack_into("<H", entry, 18, date)
    pack_into("<HHI", entry, 24, date, cluster, size)
    return bytes(entry)


def build_image(loader: bytes, kernel: bytes | None) -> bytearray:
    image = bytearray(SECTORS * SECTOR)
    fat = bytearray(FAT_SECTORS * SECTOR)
    image[:11] = b"\xeb\x3c\x90TEZZOS  "
    pack_into("<HBHBHHBHHHII", image, 11, SECTOR, 1, 1, 2, ROOT_ENTRIES,
              SECTORS, 0xF8, FAT_SECTORS, 32, 64, 0, 0)
    pack_into("<BBBI11s8s", image, 36, 0x80, 0, 0x29, 0x545A4F53, b"TEZZOS     ", b"FAT16   ")
    image[510:512] = b"\x55\xaa"
    pack_into("<HH", fat, 0, 0xFFF8, 0xFFFF)

    def cluster_offset(cluster: int) -> int:
        return DATA_START + (cluster - 2) * SECTOR

    def write_chain(first: int, contents: bytes) -> int:
        count = (len(contents) + SECTOR - 1) // SECTOR
        if not count or first - 2 + count > CLUSTERS:
            raise ValueError("EFI payload is empty or too large for the FAT16 image")
        for cluster in range(first, first + count):
            link = cluster + 1 if cluster < first + count - 1 else 0xFFFF
            pack_into("<H", fat, cluster * 2, link)
        offset = cluster_offset(first)
        image[offset:offset + len(contents)] = contents
        return first + count

    efi, boot, loader_cluster = 2, 3, 4
    kernel_cluster = write_chain(loader_cluster, loader)
    if kernel is not None:
        write_chain(kernel_cluster, kernel)
    write_chain(efi, b"".join((
        directory_entry(b".          ", efi, directory=True),
        directory_entry(b"..         ", 0, directory=True),
        directory_entry(b"BOOT       ", boot, directory=True),
    )))
    write_chain(boot, b"".join((
        directory_entry(b".          ", boot, directory=True),
        directory_entry(b"..         ", efi, directory=True),
        directory_entry(b"BOOTX64 EFI", loader_cluster, len(loader)),
    )))
    root = directory_entry(b"EFI        ", efi, directory=True)
    if kernel is not None:
        root += directory_entry(b"KERNAL  ELF", kernel_cluster, len(kernel))
    image[ROOT_START:ROOT_START + len(root)] = root
    for start in (SECTOR, SECTOR + len(fat)):
        image[start:start + len(fat)] = fat
    return image


def build_bios(loader: bytes, elf: bytes) -> bytes:
    """Pack this linker's PT_LOADs at their kernel-relative physical offsets."""
    base = 0xffffffff80000000
    if len(loader) != 4096 or loader[72:80] != b'TEZZBIOS' or loader[510:512] != b'\x55\xaa':
        raise ValueError("invalid TEZZOS BIOS stage")
    if (len(elf) < 64 or elf[:7] != b'\x7fELF\x02\x01\x01' or
            unpack_from('<HHIQ', elf, 16) != (2, 62, 1, base)):
        raise ValueError("invalid x64 kernel or entry point")
    ph, = unpack_from('<Q', elf, 32)
    stride, count = unpack_from('<HH', elf, 54)
    if stride != 56 or not 1 <= count <= 32 or ph + stride*count > len(elf):
        raise ValueError("invalid program headers")
    payload = bytearray()
    end = 0
    for i in range(count):
        kind, flags, offset, va, pa, size, memory, _ = unpack_from('<II6Q', elf, ph+i*stride)
        if kind != 1:
            continue
        if (va != base+pa or pa < end or size > memory or pa+memory > 14*1024*1024 or
                offset+size > len(elf) or (not end and (pa or not size or not flags & 1))):
            raise ValueError("invalid kernel segment")
        end = pa+memory
        if size:
            payload.extend(bytes(pa-len(payload)))
            payload.extend(elf[offset:offset+size])
    payload.extend(bytes(-len(payload) % 32768))
    if not 0 < len(payload) <= 8*1024*1024:
        raise ValueError("invalid BIOS kernel size")
    header = bytearray(loader)
    checksum = sum(v for v, in iter_unpack('<I', payload)) & 0xffffffff
    pack_into('<HI', header, 66, len(payload)//32768, checksum)
    return header + payload


def install_mbr(image: Path, boot: Path) -> None:
    """Reuse the El Torito stage in raw disk mode. Preserve GPT and MBR entries."""
    if not image.is_file() or image.is_symlink():
        raise ValueError("hybrid output must be a regular ISO file")
    expected = boot.read_bytes()
    if (len(expected) < 4096 or expected[64] != 0 or expected[72:80] != b'TEZZBIOS' or
            len(expected) != 4096 + 32768 * unpack_from('<H',expected,66)[0]):
        raise ValueError("invalid packed BIOS image")
    with image.open('r+b') as out:
        out.seek(17*2048)
        record = out.read(2048)
        if record[:7] != b'\x00CD001\x01' or not record[7:].startswith(b'EL TORITO SPECIFICATION'):
            raise ValueError("missing El Torito boot record")
        catalog, = unpack_from('<I', record, 71)
        out.seek(catalog*2048)
        entry = out.read(64)
        if entry[30:34] != b'\x55\xaa\x88\0' or entry[38:40] != b'\x08\0':
            raise ValueError("unexpected BIOS boot catalog")
        block, = unpack_from('<I', entry, 40)
        out.seek(block*2048)
        stage = bytearray(out.read(len(expected)))
        if (block < 18 or stage[:8] != expected[:8] or stage[64:] != expected[64:] or
                unpack_from('<II', stage, 12) != (block, len(expected))):
            raise ValueError("BIOS payload mismatch")
        out.seek(510)
        if out.read(2) != b'\x55\xaa':
            raise ValueError("missing protective MBR")
        stage[64] = 1
        out.seek(0)
        out.write(stage[:440])


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--embedded", action="store_true", help="Package a loader with an embedded kernel")
    parser.add_argument("--bios", type=Path, help="Also package the native BIOS boot stage")
    parser.add_argument("--hybrid", type=Path, help="Install the BIOS boot program into the completed ISO")
    args = parser.parse_args()
    if args.hybrid:
        install_mbr(args.hybrid, args.output.with_name('bios.img'))
        return
    if args.bios:
        args.output.with_name('bios.img').write_bytes(build_bios(args.bios.read_bytes(), args.kernel.read_bytes()))
    kernel = None if args.embedded else args.kernel.read_bytes()
    args.output.write_bytes(build_image(args.loader.read_bytes(), kernel))


if __name__ == "__main__":
    main()
