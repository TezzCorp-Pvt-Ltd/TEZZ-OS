"""Offline TEZZFS creation, checking and recovery. Outputs always use new files."""
import argparse
import re
from pathlib import Path
from struct import pack, unpack_from
from zlib import crc32

USB = 98304 * 512
RECORD = "<HBBIHHI32s"


def checked(data):
    return data + pack("<I", crc32(data))


def require(condition, message):
    if not condition:
        raise ValueError(message)


def validate(record, index, dirs, names):
    parent, kind, length, size, mode, ro, uid, field = unpack_from(RECORD, record)
    name = field[:length]
    require(parent in dirs and kind in (1, 2) and (kind == 1 or not size), "invalid tree")
    require(mode <= 511 and ro <= 1 and uid < 2**31, "invalid permissions")
    require(0 < length < 32 and not field[length] and b"\0" not in name
            and b"/" not in name and name not in (b".", b".."), "invalid name")
    require((parent, name) not in names, "duplicate name")
    names.add((parent, name))
    if kind == 2:
        dirs.add(index)
    return size


def bank(data, pos, version, span):
    magic, generation, used, count, digest, crc = unpack_from("<8sQIIII", data, pos)
    require(magic == (b"TZFSSNP2" if version == 2 else b"TZFSSNP1")
            and 0 < generation < 2**63 and crc32(data[pos:pos+28]) == crc, "invalid header")
    if version == 2:
        require(count <= 1024 and used <= (span-129)*512, "invalid capacity")
        size = count * 64
    else:
        require(count <= 127 and used <= 1048576, "invalid v1 size")
        size = used
    table = data[pos+512:pos+512+size]
    require(crc32(table) == digest, "index CRC mismatch")
    offset = allocated = 0
    records, dirs, names = [], {0}, set()
    for i in range(1, count+1):
        require(offset+48 <= size, "truncated record")
        record = table[offset:offset+48]
        n = validate(record, i, dirs, names)
        if version == 2:
            start, checksum, reserved = unpack_from("<IIQ", table, offset+48)
            require(not reserved and start == (129+allocated//512 if n else 0), "invalid extent")
            allocated += (n+511)//512*512
            require(allocated <= used, "extent exceeds arena")
            payload = data[pos+start*512:pos+start*512+n]
            require(crc32(payload) == checksum, "file CRC mismatch")
            offset += 64
        else:
            payload = table[offset+48:offset+48+n]
            offset += 48+n
        require(len(payload) == n, "truncated data")
        records.append((record, payload))
    require(offset == size and (version == 1 or allocated == used), "inconsistent allocation")
    return generation, records


def read(path, verbose=True):
    with path.open("rb") as source:
        first = source.read(512)
        base = 0
        if (first[440:444] == pack("<I", 0x545a1401) and first[510:] == b"\x55\xaa"
                and first[466] == 0x83 and unpack_from("<II", first, 470) == (98304,8192)):
            base = USB
        source.seek(base)
        data = source.read(4194304 if base else 33554432)
    require(len(data) >= 512, "short marker")
    magic, version, span, sector, crc = unpack_from("<8sIIII", data)
    require(((version == 1 and magic == b"TZFSVOL1" and span == 2049) or
             (version == 2 and magic == b"TZFSVOL2" and 2049 <= span <= 32767))
            and sector == 512 and crc32(data[:20]) == crc and len(data) >= (1+2*span)*512,
            "invalid volume marker or length")
    valid, bad = [], False
    for slot in range(2):
        pos = (1+slot*span)*512
        if not any(data[pos:pos+512]):
            continue
        try:
            generation, records = bank(data, pos, version, span)
            valid.append((generation, records))
            if verbose:
                print(f"TEZZFS v{version} bank {slot} generation {generation}, {len(records)} records OK")
        except ValueError as error:
            bad = True
            if verbose:
                print("Damaged bank", slot, error)
    require(valid, "no recoverable generation")
    generation, records = max(valid, key=lambda item: item[0])
    return version, generation, records, bad


def image(records=(), sectors=8192, generation=1, redundant=False):
    require(4099 <= sectors <= 65536 and len(records) <= 1024, "unsupported volume size or record count")
    span = (sectors-1)//2
    data = bytearray(sectors*512)
    data[:24] = checked(pack("<8sIII", b"TZFSVOL2", 2, span, 512))
    table, payload = bytearray(), bytearray()
    dirs, names = {0}, set()
    for i, (record, content) in enumerate(records, 1):
        require(len(record) == 48 and validate(record, i, dirs, names) == len(content), "bad record")
        start = 129+len(payload)//512 if content else 0
        table.extend(record + pack("<IIQ", start, crc32(content), 0))
        payload.extend(content)
        payload.extend(bytes(-len(payload) % 512))
        require(len(payload) <= (span-129)*512, "volume full")
    for slot in range(1+int(redundant)):
        pos = (1+slot*span)*512
        gen = generation + slot
        require(0 < gen < 2**63, "generation overflow")
        data[pos:pos+32] = checked(pack("<8sQIII", b"TZFSSNP2", gen, len(payload), len(records), crc32(table)))
        data[pos+512:pos+512+len(table)] = table
        data[pos+129*512:pos+129*512+len(payload)] = payload
    return data


def user_homes(specs):
    uids = set()
    records = []
    for spec in specs:
        name, _, value = spec.partition(":")
        require(re.fullmatch(r"[a-z][a-z0-9_-]{0,30}", name) and
                name not in ("root", "apps", "config", "var", "share") and
                re.fullmatch(r"[0-9]{1,10}", value), "expected home NAME:UID")
        uid = int(value)
        require(1000 <= uid < 2**31 and uid not in uids, "invalid or duplicate user ID")
        require((name == "user") == (uid == 1000), "user:1000 is the desktop identity")
        uids.add(uid)
        records.append((pack(RECORD, 0, 2, len(name), 0, 0o700, 0, uid, name.encode()), b""))
    return records


def create(path, sectors=8192, legacy=False, homes=()):
    if legacy:
        require(sectors == 8192, "legacy test volumes are 4 MiB")
        data = bytearray(4194304)
        data[:24] = checked(pack("<8sIII", b"TZFSVOL1", 1, 2049, 512))
        data[512:544] = checked(pack("<8sQIII", b"TZFSSNP1", 1, 0, 0, 0))
    else:
        data = image(user_homes(homes), sectors=sectors)
    with path.open("xb") as out:
        out.write(data)


def recover(source, target, migrate, sectors=None):
    version, generation, records, bad = read(source)
    require(not migrate or version == 1, "migration requires v1")
    require(not migrate or not bad, "damaged source, use --repair to recover the newest valid bank")
    if sectors is None:
        sectors = min(65536, source.stat().st_size//512)
        if source.stat().st_size >= USB:
            sectors = 8192
    data = image(records, sectors, generation, redundant=True)
    with target.open("xb") as out:
        out.write(data)
    require(read(target) == (2, generation+1, records, False), "readback mismatch")
    print("Verified metadata and file contents against source")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--legacy", action="store_true", help="create v1 test volume")
    action.add_argument("--inspect", "--check", action="store_true")
    action.add_argument("--repair", type=Path, metavar="NEW_RAW_IMAGE")
    action.add_argument("--migrate", type=Path, metavar="NEW_RAW_IMAGE")
    parser.add_argument("--mib", type=int, choices=range(4, 33))
    parser.add_argument("--home", action="append", default=[], metavar="NAME:UID",
                        help="provision a private user directory on a new v2 volume, repeatable")
    args = parser.parse_args()
    if args.home and (args.legacy or args.inspect or args.repair or args.migrate):
        parser.error("--home applies only to creation of new v2 volumes")
    sectors = args.mib * 2048 if args.mib else None
    try:
        if args.inspect:
            require(not read(args.image)[3], "repair recommended")
        elif args.repair or args.migrate:
            recover(args.image, args.repair or args.migrate, bool(args.migrate), sectors)
        else:
            create(args.image, sectors or 8192, args.legacy, args.home)
    except (OSError, ValueError) as error:
        parser.exit(1, f"TEZZFS image error: {error}\n")


if __name__ == "__main__":
    main()
