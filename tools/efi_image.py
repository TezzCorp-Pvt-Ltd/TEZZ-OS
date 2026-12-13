"""Build the fixed-layout FAT16 El Torito volume used by the x64 UEFI loader."""

import argparse
from pathlib import Path
from struct import pack_into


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


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("loader", type=Path)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--embedded", action="store_true", help="Package a loader with an embedded kernel")
    args = parser.parse_args()
    kernel = None if args.embedded else args.kernel.read_bytes()
    args.output.write_bytes(build_image(args.loader.read_bytes(), kernel))


if __name__ == "__main__":
    main()
