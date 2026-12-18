"""Deploy a verified stable release, keeping the signing key off Hostinger."""
import argparse
import base64
import hashlib
import json
import os
from pathlib import Path
import secrets
import tempfile
import time
from urllib.request import build_opener

import release
import check_updates

HOST_PIN = 'SHA256:R6Nc2P5M7XrIcS07shFyRmjqNnw4chYy6J0qQLYukk0'
UPDATES = 'updates.tezzcorp.com'
DOWNLOAD = 'download.tezzcorp.com'
FEED = UPDATES + '/tezzos/v1'
LATEST = FEED + '/latest/stable.json'


def https_check(relative, data):
    for attempt in range(4):
        try:
            url = 'https://' + relative + '?verify=' + secrets.token_hex(8)
            with build_opener(check_updates.DirectOnly).open(url, timeout=30) as r:
                if r.geturl() == url and r.status == 200 and r.read(len(data)+1)==data:
                    return
        except OSError:
            if attempt==3:
                raise
        time.sleep(2**attempt)
    raise RuntimeError('HTTPS content mismatch at '+relative)


def put(sftp, relative, data, immutable=False):
    if immutable:
        try:
            with sftp.open(relative,'rb') as f:
                release.require(f.read(len(data)+1)==data, 'Immutable path conflict')
                return
        except FileNotFoundError:
            pass
    tmp = relative + '.' + secrets.token_hex(10) + '.part'
    with sftp.open(tmp, 'wx') as f:
        f.write(data)
    try:
        sftp.chmod(tmp,0o644)
        with sftp.open(tmp,'rb') as f:
            release.require(f.read(len(data)+1)==data, 'Upload mismatch')
        if immutable:
            sftp.rename(tmp,relative)
        else:
            sftp.posix_rename(tmp,relative)
    finally:
        try:
            sftp.remove(tmp)
        except FileNotFoundError:
            pass


def deploy(sftp, stage, public=None):
    lock = FEED+'/.release-lock'
    sftp.mkdir(lock)
    try:
        with sftp.open(LATEST,'rb') as f:
            current=json.loads(f.read(8192))
        latest=(stage/LATEST).read_bytes()
        info=json.loads(latest)
        release.require(current.get('product')=='tezzos' and current.get('channel')=='stable' and
                        current.get('architecture')=='x86_64' and current.get('schema')==1,
                        'Unexpected stable channel')
        if current.get('state')!='no_release':
            release.require(info['sequence']>current['sequence'] or current==info,
                            'Cannot replace or downgrade a release')
        for path in sorted((stage/DOWNLOAD).rglob('*')):
            remote=path.relative_to(stage).as_posix()
            if path.is_dir():
                try:
                    sftp.stat(remote)
                except FileNotFoundError:
                    sftp.mkdir(remote)
            else:
                data=path.read_bytes()
                put(sftp,remote,data,True)
                https_check(remote,data)
        for directory in (FEED+'/releases',FEED+'/releases/stable'):
            try:
                sftp.stat(directory)
            except FileNotFoundError:
                sftp.mkdir(directory)
        manifest=FEED+f"/releases/stable/{info['sequence']}.json"
        detail=(stage/manifest).read_bytes()
        put(sftp,manifest,detail,True)
        https_check(manifest,detail)
        history=FEED+'/history.json'
        try:
            with sftp.open(history,'rb') as f:
                previous=f.read(65536)
        except FileNotFoundError:
            previous=None
        merged=release.history_record(info,previous)
        # Only make the release discoverable once all files are retrievable.
        if public is not None:
            check_updates.verify_available(latest,public,check_updates.fetch)
        put(sftp,LATEST,latest)
        https_check(LATEST,latest)
        put(sftp,history,merged)
        https_check(history,merged)
        for remote in (FEED+'/index.json',UPDATES+'/index.html'):
            data=(stage/remote).read_bytes()
            put(sftp,remote,data)
            https_check(remote,data)
    finally:
        sftp.rmdir(lock)


def main():
    import paramiko
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('package',type=Path)
    parser.add_argument('public',type=Path)
    parser.add_argument('--publish-stable',action='store_true',required=True)
    parser.add_argument('--notes',type=Path)
    args=parser.parse_args()
    pin=hashlib.sha256(release.public_bytes(args.public)).hexdigest()
    release.require(pin==os.environ['TEZZ_RELEASE_KEY_SHA256'], 'Unexpected release signing key')
    with tempfile.TemporaryDirectory() as tmp:
        stage=Path(tmp)
        release.publish(args.package.read_bytes(),args.public,stage,args.notes.read_text(encoding='utf8') if args.notes else '')
        with paramiko.Transport((os.environ['TEZZ_SFTP_HOST'],int(os.environ['TEZZ_SFTP_PORT']))) as t:
            t.start_client(timeout=15)
            host=t.get_remote_server_key()
            fp=base64.b64encode(hashlib.sha256(host.asbytes()).digest()).decode().rstrip('=')
            release.require(host.get_name()=='ssh-ed25519' and 'SHA256:'+fp==HOST_PIN, 'Host key mismatch')
            t.auth_publickey(os.environ['TEZZ_SFTP_USER'],paramiko.PKey.from_path(
                os.environ['TEZZ_SFTP_KEY'],passphrase=os.getenv('TEZZ_SFTP_PASSPHRASE','').encode() or None))
            with paramiko.SFTPClient.from_transport(t) as sftp:
                sftp.chdir('domains/tezzcorp.com/public_html')
                deploy(sftp,stage,args.public)
    check_updates.check(args.public)
    print('Stable channel verified over HTTPS')


if __name__=='__main__':
    main()
