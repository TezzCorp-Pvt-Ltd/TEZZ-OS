"""TEZZOS stable x86_64 release tools. Private keys stay on the signing host."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import secrets
import struct
import tempfile
import zlib

ESP = 2048 * 512
SLOT = 12288 * 512
CHUNK = 768 * 1024
FORMAT = '<8sQII16s24s32s352x'
TARGET = b'x86_64-stable'
ROOT = Path(__file__).resolve().parents[1]


def require(test, message):
    if not test:
        raise ValueError(message)


def key(path, private=False):
    from cryptography.hazmat.primitives import serialization as ser
    from cryptography.hazmat.primitives.asymmetric import ec
    data = Path(path).read_bytes()
    if private:
        password = os.environ.get('TEZZ_SIGN_PASSWORD', '').encode() or None
        k = ser.load_pem_private_key(data, password)
    else:
        k = ser.load_pem_public_key(data)
    require(isinstance(k.curve, ec.SECP256R1), 'P-256 key required')
    return k


def generate(path):
    from cryptography.hazmat.primitives import serialization as ser
    from cryptography.hazmat.primitives.asymmetric import ec
    path = Path(path).resolve()
    require(ROOT.parent not in path.parents, 'Keep signing keys outside the source tree')
    password = os.environ['TEZZ_SIGN_PASSWORD'].encode()
    require(len(password) >= 16, 'Set TEZZ_SIGN_PASSWORD to at least 16 characters')
    k = ec.generate_private_key(ec.SECP256R1())
    pub = path.with_suffix('.pub.pem')
    require(not pub.exists() and pub != path, 'Choose a new key name')
    with os.fdopen(os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600), 'wb') as f:
        f.write(k.private_bytes(ser.Encoding.PEM, ser.PrivateFormat.PKCS8,
                                ser.BestAvailableEncryption(password)))
    with pub.open('xb') as f:
        f.write(k.public_key().public_bytes(ser.Encoding.PEM, ser.PublicFormat.SubjectPublicKeyInfo))
    print('Public key', pub)


def public_bytes(pub):
    from cryptography.hazmat.primitives import serialization as ser
    return key(pub).public_bytes(ser.Encoding.X962, ser.PublicFormat.UncompressedPoint)


def prepare(image, floor):
    require(0 < floor < 2**63, 'Invalid factory sequence')
    with Path(image).open('r+b') as f:
        require(f.seek(0, 2) == 106496*512, 'Unexpected image length')
        f.seek(ESP)
        b = f.read(512)
        require(b[3:11] == b'TEZZOS  ' and struct.unpack_from('<H', b, 14)[0] == 24608,
                'Expected a new A/B USB image')
        require(f.read(31*512)[7*512:] == bytes(24*512), 'Already provisioned')
        media_id = secrets.token_bytes(16)
        for gen, sector in [(1, 16), (2, 24)]:
            body = struct.pack('<8sQ16s16xQ452x', b'TZBOOT01', gen, media_id, floor)
            f.seek(ESP + sector*512)
            f.write(body + struct.pack('<I', zlib.crc32(body)))
        f.flush()
        os.fsync(f.fileno())


def verify(package, pub):
    from cryptography.hazmat.primitives.asymmetric import ec, utils
    from cryptography.hazmat.primitives import hashes
    require(576 <= len(package) <= SLOT, 'Invalid package size')
    h, sig, payload = package[:448], package[448:512], package[512:]
    key(pub).verify(utils.encode_dss_signature(*(int.from_bytes(x, 'big') for x in (sig[:32], sig[32:]))),
                    h, ec.ECDSA(hashes.SHA256()))
    magic, seq, n, abi, target, version, digest = struct.unpack(FORMAT, h)
    version = version.rstrip(b'\0').decode('ascii')
    require(magic == b'TZUPD001' and abi == 1 and target.rstrip(b'\0') == TARGET and
            0 < seq < 2**63 and re.fullmatch(r'\d+\.\d+\.\d+', version) and len(version) < 24,
            'Wrong update target or version')
    require(n == len(payload) and hashlib.sha256(payload).digest() == digest,
            'Damaged payload')
    require(payload[:7] == b'\x7fELF\x02\x01\x01' and payload[16:20] == b'\x02\x00\x3e\x00',
            'Expected x86_64 kernel ELF')
    return seq, version, digest.hex()


def sign(kernel, private, pub, seq, version, output):
    from cryptography.hazmat.primitives.asymmetric import ec, utils
    from cryptography.hazmat.primitives import hashes
    payload = Path(kernel).read_bytes()
    require(len(version) < 24 and len(payload) <= SLOT-512, 'Version or kernel too large')
    require(b'TZKEY:' + public_bytes(pub) in payload, 'Kernel trust key mismatch')
    require(b'TEZZ KERNAL v' + version.encode('ascii') + b'\n' in payload, 'Kernel version mismatch')
    h = struct.pack(FORMAT, b'TZUPD001', seq, len(payload), 1, TARGET,
                    version.encode('ascii'), hashlib.sha256(payload).digest())
    r, s = utils.decode_dss_signature(key(private, True).sign(h, ec.ECDSA(hashes.SHA256())))
    package = h + r.to_bytes(32,'big') + s.to_bytes(32,'big') + payload
    verify(package, pub)
    with Path(output).open('xb') as f:
        f.write(package)


def installer(a):
    """Bind the standalone EFI image to this signed factory kernel."""
    from cryptography.hazmat.primitives.asymmetric import ec, utils
    from cryptography.hazmat.primitives import hashes
    package = Path(a.package).read_bytes()
    seq, _, _ = verify(package, a.public)
    loader = Path(a.loader).read_bytes()
    require(loader[:2] == b'MZ' and package[512:] in loader and len(loader) <= SLOT,
            'Expected standalone EFI containing this kernel')
    image = bytearray(Path(a.image).read_bytes())
    require(hashlib.sha256(image).hexdigest() == Path(a.image+'.sha256').read_text().split()[0],
            'USB checksum mismatch')
    for block in (16, 24):
        offset = ESP + block*512
        record = image[offset:offset+512]
        require(record[:8] == b'TZBOOT01' and struct.unpack_from('<Q', record, 48)[0] == seq and
                zlib.crc32(record[:508]) == int.from_bytes(record[508:], 'little'),
                'Wrong installer factory sequence or boot record')
    require(loader in image, 'USB boot file does not match installer')
    base = ESP+32*512
    require(len(image) >= base+2*SLOT and not any(image[base:base+2*SLOT]), 'Expected empty factory slots')
    h = bytearray(package[:448])
    struct.pack_into('<8sI32s', h, 96, b'TZSET001', len(loader), hashlib.sha256(loader).digest())
    r, s = utils.decode_dss_signature(key(a.private, True).sign(bytes(h), ec.ECDSA(hashes.SHA256())))
    payload = bytes(h)+r.to_bytes(32,'big')+s.to_bytes(32,'big')+package[512:]
    verify(payload, a.public)
    image[base:base+len(payload)] = payload
    image[base+SLOT:base+SLOT+len(loader)] = loader
    target = Path(a.output)
    require(target.resolve() != Path(a.image).resolve(), 'Use a separate installer image')
    atomic(target, image)
    atomic(Path(a.output+'.sha256'), (hashlib.sha256(image).hexdigest()+'  '+target.name+'\n').encode())
    print('Installer', seq, target)


def atomic(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(dir=path.parent)
    try:
        with os.fdopen(fd,'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.chmod(tmp, 0o644)
        os.replace(tmp, path)
    finally:
        Path(tmp).unlink(missing_ok=True)


def history_record(info, previous):
    history = json.loads((ROOT/'hosting/updates.tezzcorp.com/tezzos/v1/history.json').read_bytes())
    if previous:
        old = json.loads(previous)
        require(all(old.get(k)==history[k] for k in ('schema','product','channel')) and
                isinstance(old.get('releases'),list), 'Wrong release history')
        history['releases'] = [entry for entry in old['releases'] if entry['sequence']<info['sequence']][:49]
    history['releases'].insert(0,{k:info[k] for k in ('sequence','version','manifest','sha256','package_bytes')})
    return json.dumps(history,indent=2).encode()+b'\n'


def publish(package, pub, root, notes=''):
    seq, version, digest = verify(package, pub)
    require(len(notes.encode('utf8'))<=4096, 'Release notes exceed 4096 bytes')
    root = Path(root)
    feed = root/'updates.tezzcorp.com/tezzos/v1'
    latest = feed/'latest/stable.json'
    dest = root/'download.tezzcorp.com/tezzos/v1'/digest
    feed.mkdir(parents=True, exist_ok=True)
    lock = feed/'.publish'
    lock.mkdir()
    try:
        if latest.exists():
            old = json.loads(latest.read_bytes())
            if old.get('state') != 'no_release':
                require(seq > old['sequence'], 'Release must advance stable')
        filename = f'system-{seq}.tezupd'
        artifacts = {filename:package}
        chunks = []
        for i, at in enumerate(range(512,len(package),CHUNK)):
            part = package[at:at+CHUNK]
            artifacts[str(i)+'.bin'] = part
            chunks.append(dict(index=i,offset=at-512,bytes=len(part),sha256=hashlib.sha256(part).hexdigest()))
        for name, data in artifacts.items():
            path = dest/name
            if not path.exists():
                atomic(path, data)
            require(path.read_bytes() == data, 'Immutable artifact conflict')
        info = dict(schema=1, product='tezzos', channel='stable', architecture='x86_64',
                    state='available', install_enabled=True, sequence=seq, version=version,
                    release='https://download.tezzcorp.com/tezzos/v1/'+digest+'/'+filename,
                    sha256=hashlib.sha256(package).hexdigest(), header=package[:512].hex(),
                    manifest=f'releases/stable/{seq}.json',package_bytes=len(package),
                    payload_bytes=len(package)-512,payload_sha256=digest,chunk_bytes=CHUNK,
                    chunk_count=len(chunks),key_sha256=hashlib.sha256(public_bytes(pub)).hexdigest(),
                    abi=1,format='TZUPD001',restart_required=True)
        detail = dict(info, chunks=chunks, release_notes=notes)
        manifest = feed/info['manifest']
        raw = json.dumps(detail,indent=2).encode()+b'\n'
        require(not manifest.exists() or manifest.read_bytes()==raw,'Immutable manifest conflict')
        atomic(manifest,raw)
        history = feed/'history.json'
        atomic(history,history_record(info,history.read_bytes() if history.exists() else None))
        index = json.loads((ROOT/'hosting/updates.tezzcorp.com/tezzos/v1/index.json').read_bytes())
        index.update(state='available',install_enabled=True)
        html = (ROOT/'hosting/updates.tezzcorp.com/index.html').read_text(encoding='utf8')
        html = html.replace('TEZZOS is in hardware testing. No public update is available yet. Automatic installation is disabled.',
                            'A signed stable update is available for compatible TEZZOS USB installations.')
        html = html.replace('No release',version,1).replace('This preview feed contains no installable packages.',
                            'Open Settings and select Update on your TEZZOS USB.')
        atomic(root/'updates.tezzcorp.com/index.html',html.encode())
        atomic(feed/'index.json', json.dumps(index, indent=2).encode()+b'\n')
        atomic(latest, json.dumps(info, separators=(',',':')).encode()+b'\n')
    finally:
        lock.rmdir()
    print(latest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subs = parser.add_subparsers(dest='cmd', required=True)
    for name, args in [('keygen','private'), ('fingerprint','public'), ('header','public output'), ('prepare','image sequence'),
                       ('installer','package loader private public image output'),
                       ('sign','kernel private public sequence version output'),
                       ('verify','package public'), ('publish','package public root')]:
        sub = subs.add_parser(name)
        for arg in args.split():
            sub.add_argument(arg, type=int if arg == 'sequence' else str)
        if name == 'publish':
            sub.add_argument('--notes',type=Path)
    a = parser.parse_args()
    if a.cmd == 'keygen':
        generate(a.private)
    elif a.cmd == 'fingerprint':
        print(hashlib.sha256(public_bytes(a.public)).hexdigest())
    elif a.cmd == 'header':
        data = b'TZKEY:' + public_bytes(a.public)
        Path(a.output).write_text('static unsigned char key_blob[]={' +
            ','.join(map(str,data))+'};\n#define update_key (key_blob+6)\n',encoding='ascii')
    elif a.cmd == 'prepare':
        prepare(a.image, a.sequence)
    elif a.cmd == 'installer':
        installer(a)
    elif a.cmd == 'sign':
        sign(a.kernel, a.private, a.public, a.sequence, a.version, a.output)
    elif a.cmd == 'verify':
        print(verify(Path(a.package).read_bytes(), a.public))
    elif a.cmd == 'publish':
        publish(Path(a.package).read_bytes(), a.public, a.root, a.notes.read_text(encoding='utf8') if a.notes else '')


if __name__ == '__main__':
    main()
