"""Inspect a TEZZFS3 data image or convert a legacy raw volume to a new file."""
import argparse
from pathlib import Path
from struct import pack, unpack_from
from zlib import crc32

from tezzfs_image import checked, read, require, validate


def at(handle, sector, n):
    handle.seek(sector * 512)
    data = handle.read(n)
    require(len(data) == n, 'truncated image')
    return data


def inspect_bank(handle, start, sectors, expected=None):
    header = at(handle, start, 512)
    magic, generation, used, count, digest, crc = unpack_from('<8sQIIII', header)
    require(magic == b'TZFSSNP3' and crc == crc32(header[:28]) and 0 < generation < 2**63,
            'invalid snapshot header')
    require(count <= 1024 and used <= sectors-259, 'invalid allocation count')
    table = at(handle, start+1, count*64)
    require(crc32(table) == digest, 'bad index checksum')
    dirs, names, ranges = {0}, set(), []
    if expected is not None:
        require(len(expected) == count, 'record count changed')
    for i in range(count):
        rec = table[i*64:i*64+48]
        size = validate(rec, i+1, dirs, names)
        base, checksum, reserved = unpack_from('<IIQ', table, i*64+48)
        require(not reserved and size <= 256*1024**2, 'invalid size or reserved field')
        if expected is not None:
            require(rec == expected[i][0], 'file metadata changed')
        if not size:
            require(not base and not checksum, 'unexpected extent')
            continue
        end = base+(size+511)//512
        require(259 <= base < end <= sectors, 'extent out of bounds')
        ranges.append((base, end))
        value = 0
        for offset in range(0, size, 65536):
            block = at(handle, base+offset//512, min(size-offset, 65536))
            if expected is not None:
                require(block == expected[i][1][offset:offset+len(block)], 'file data changed')
            value = crc32(block, value)
        require(value == checksum, 'bad file checksum')
    ranges.sort()
    require(all(a[1] <= b[0] for a, b in zip(ranges, ranges[1:])), 'overlapping files')
    require(sum(end-base for base, end in ranges) == used, 'inconsistent allocation')
    return generation, count, used*512


def inspect(path, expected=None):
    require(path.is_file(), 'expected a raw data partition file')
    with path.open('rb') as handle:
        marker = at(handle, 0, 512)
        magic, version, sectors, unit, crc = unpack_from('<8sIIII', marker)
        require(magic == b'TZFSVOL3' and version == 3 and unit == 512 and
                crc == crc32(marker[:20]) and 65536 <= sectors <= path.stat().st_size//512,
                'invalid volume marker')
        valid, errors = [], []
        for start in (1, 130):
            if not any(at(handle, start, 512)) and expected is None:
                continue
            try:
                result = inspect_bank(handle, start, sectors, expected)
                valid.append(result)
                print(f'Bank {start} generation {result[0]}, {result[1]} entries, {result[2]} bytes')
            except ValueError as exc:
                errors.append(f'bank {start} {exc}')
        require(not errors, ', '.join(errors))
        require(valid, 'no usable generation')
        return max(valid)


def convert(source, target, sectors):
    require(source.is_file() and 65536 <= sectors < 2**32, 'invalid source or sector count')
    version, generation, records, damaged = read(source)
    require(version in (1, 2) and not damaged, 'repair the legacy volume first')
    require(generation < 2**63-2, 'generation overflow')
    cursor, index = 259, bytearray()
    for record, data in records:
        index.extend(record + pack('<IIQ', cursor if data else 0, crc32(data), 0))
        cursor += (len(data)+511)//512
    require(cursor <= sectors, 'target too small')
    # New ordinary file only. Publish the marker last.
    target = target.resolve()
    require(not target.exists() and target.parent.is_dir(), 'choose an unused output file')
    with target.open('xb') as out:
        out.truncate(sectors*512)
        out.seek(259*512)
        for _, data in records:
            out.write(data)
            out.write(bytes(-len(data) % 512))
        for slot in (0, 1):
            out.seek((1+slot*129)*512)
            out.write(checked(pack('<8sQIII', b'TZFSSNP3', generation+slot, cursor-259,
                                   len(records), crc32(index))))
            out.seek((2+slot*129)*512)
            out.write(index)
        out.seek(0)
        out.write(checked(pack('<8sIII', b'TZFSVOL3', 3, sectors, 512)))
    require(inspect(target, records)[0] == generation+1, 'readback mismatch')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--convert-to', type=Path, metavar='NEW_DATA_IMAGE')
    parser.add_argument('--sectors', type=int, help='size of the target data partition in 512-byte sectors')
    args = parser.parse_args()
    if (args.convert_to is None) != (args.sectors is None):
        parser.error('specify both --convert-to and --sectors to convert')
    try:
        if args.convert_to is None:
            inspect(args.image)
        else:
            convert(args.image, args.convert_to, args.sectors)
    except (OSError, ValueError) as error:
        parser.exit(1, f'TEZZFS3 image error: {error}\n')
