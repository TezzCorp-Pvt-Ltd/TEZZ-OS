"""Create a new raw TEZZFS v1 volume for a dedicated SATA virtual disk."""

import argparse
from pathlib import Path
from struct import pack
from zlib import crc32


SECTOR_BYTES = 512
BANK_SECTORS = 2049
DISK_SECTORS = 8192


def create(path: Path) -> None:
    marker = pack("<8sIII", b"TZFSVOL1", 1, BANK_SECTORS, SECTOR_BYTES)
    bank = pack("<8sQIII", b"TZFSSNP1", 1, 0, 0, 0)
    with path.open("xb") as disk:
        disk.write(marker + pack("<I", crc32(marker)))
        disk.seek(SECTOR_BYTES)
        disk.write(bank + pack("<I", crc32(bank)))
        disk.truncate(DISK_SECTORS * SECTOR_BYTES)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    try:
        create(args.image)
    except OSError as error:
        parser.exit(1, f"Could not create TEZZFS image: {error}\n")


if __name__ == "__main__":
    main()
