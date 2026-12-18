"""Check and collect a local test build without accessing the signing key."""
import argparse
from hashlib import sha256
from pathlib import Path
from struct import unpack_from
from zipfile import ZipFile, ZIP_DEFLATED
from zlib import crc32

from release import ESP, ROOT, SLOT, public_bytes, require, verify


def check_media(image, package, public, sequence):
    require(len(image) == 52*1024*1024, 'Expected a 52 MiB installer')
    start = ESP + 32*512
    for sector in (16, 24):
        at = ESP + sector*512
        record = image[at:at+512]
        require(record[:8] == b'TZBOOT01' and
                crc32(record[:508]) == unpack_from('<I', record, 508)[0] and
                unpack_from('<Q', record, 48)[0] == sequence, 'Wrong boot record')
    embedded = image[start:start+len(package)]
    verify(embedded, public)
    require(embedded[:96] == package[:96] and embedded[512:] == package[512:],
            'Installer and update differ')
    magic, length, digest = unpack_from('<8sI32s', embedded, 96)
    loader = image[start+SLOT:start+SLOT+length]
    require(magic == b'TZSET001' and 0 < length <= SLOT and
            sha256(loader).digest() == digest and package[512:] in loader and
            loader in image[start+2*SLOT:], 'EFI loader mismatch')


def bundle(build, package_path, public, guide):
    package = package_path.read_bytes()
    seq, version, _ = verify(package, public)
    require(b'TZKEY:' + public_bytes(public) in package[512:], 'Wrong kernel trust key')
    entries = {f'tezzos-preview-{version}-{seq}.tezupd': package}
    for name in ('tezzos-installer.img', 'tezzos.iso'):
        data = (build/name).read_bytes()
        checksum = (build/(name+'.sha256')).read_text().split()[0]
        require(sha256(data).hexdigest() == checksum, 'Checksum mismatch for '+name)
        if name.endswith('.img'):
            check_media(data, package, public, seq)
        else:
            require(package[512:] in data, 'ISO kernel mismatch')
        entries[name] = data
        entries[name+'.sha256'] = f'{checksum}  {name}\n'.encode()
    entries['README.md'] = (guide.read_text(encoding='utf8')
                            .replace('](SETUP.md)', '](docs/SETUP.md)')
                            .replace('](USB_UPDATES.md)', '](docs/USB_UPDATES.md)').encode())
    for name in ('tools/setup_usb.ps1','docs/SETUP.md','docs/USB_UPDATES.md',
                 'vendor/intel/LICENCE.iwlwifi-firmware','vendor/intel/README.md',
                 'vendor/bearssl/LICENSE.txt','desktop/DEJAVU-LICENSE.txt'):
        entries[name] = (ROOT/name).read_bytes()
    entries['SHA256SUMS.txt'] = ''.join(
        f'{sha256(data).hexdigest()}  {name}\n' for name, data in entries.items()).encode()
    output = build/f'tezzos-dell-preview-{version}-{seq}.zip'
    with ZipFile(output, 'x', compression=ZIP_DEFLATED) as archive:
        for name, data in entries.items():
            archive.writestr(name, data)
    with ZipFile(output) as archive:
        require(set(archive.namelist()) == set(entries), 'Incorrect archive contents')
        for name, data in entries.items():
            require(archive.read(name) == data, 'Readback failed for '+name)
    digest = sha256(output.read_bytes()).hexdigest()
    output.with_suffix('.zip.sha256').write_text(f'{digest}  {output.name}\n')
    print(digest, output)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    for field in ('build', 'package', 'public', 'guide'):
        p.add_argument(field, type=Path)
    args = p.parse_args()
    bundle(args.build, args.package, args.public, args.guide)
