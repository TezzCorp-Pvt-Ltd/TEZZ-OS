"""Non-destructive migration, readback and integrity tests."""
import sys
from pathlib import Path
from struct import pack, pack_into
from tempfile import TemporaryDirectory
from zlib import crc32
sys.path.insert(0, str(Path(__file__).resolve().parents[1]/'tools'))
import tezzfs_image as old
import tezzfs3 as fs


def rejected(fn, *args):
    try:
        fn(*args)
    except (OSError, ValueError):
        return
    raise AssertionError('unexpected success')


with TemporaryDirectory() as tmp:
    src, dst = (Path(tmp)/name for name in ('before.img','after.img'))
    payload = bytes(range(256))*1025
    records = old.user_homes(['user:1000'])
    for name in [b'one', b'two']:
        records.append((pack(old.RECORD, 1, 1, 3, len(payload), 0o600, 0, 1000, name), payload))
    original = old.image(records, 8192, 5, True)
    src.write_bytes(original)
    rejected(fs.convert, src, src, 65536)
    fs.convert(src, dst, 131072)
    assert src.read_bytes() == original
    rejected(fs.convert, src, dst, 65536)
    assert fs.inspect(dst) == (7, 3, 2*513*512)
    with dst.open('r+b') as f:
        f.seek(259*512)
        f.write(b'x')
    rejected(fs.inspect, dst)
    with dst.open('r+b') as f:
        f.seek(259*512)
        f.write(payload[:1])
        table = bytearray(fs.at(f, 2, 192))
        pack_into('<I', table, 128+48, 259)
        h = bytearray(fs.at(f, 1, 28))
        pack_into('<I', h, 24, crc32(table))
        f.seek(512)
        f.write(old.checked(h))
        f.seek(1024)
        f.write(table)
    rejected(fs.inspect, dst)
    print('PASS migration, overwrite refusal, payload and extent corruption')
