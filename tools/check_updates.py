"""Read-only verification of TEZZOS v1, including the files a USB will request."""
import argparse
import hashlib
import json
from pathlib import Path
from urllib.request import build_opener, HTTPRedirectHandler, Request

import release
from release import require

BASE = 'updates.tezzcorp.com/tezzos/v1/'
FILES = 'download.tezzcorp.com/tezzos/v1/'
HOSTING = release.ROOT/'hosting'


class DirectOnly(HTTPRedirectHandler):
    def redirect_request(self, *args):
        return None


def fetch(path, limit):
    request = Request('https://'+path, headers={'Accept-Encoding':'identity'})
    with build_opener(DirectOnly).open(request,timeout=30) as response:
        mime = 'application/json' if path.startswith(BASE) else 'application/octet-stream'
        require(response.status==200 and response.headers.get_content_type()==mime, 'Wrong response for '+path)
        if mime=='application/json':
            require('no-store' in response.headers.get('Cache-Control',''), 'Cacheable feed '+path)
        data = response.read(limit+1)
        require(0<len(data)<=limit, 'Wrong body length '+path)
        return data


def sha(data):
    return hashlib.sha256(data).hexdigest()


def verify_available(raw, pub, read):
    info=json.loads(raw)
    require(raw==json.dumps(info,separators=(',',':')).encode()+b'\n' and len(raw)<=8192,
            'Expected compact v1 feed')
    seq=info['sequence']
    require(type(seq) is int and 0<seq<2**63 and info['install_enabled'] is True and
            info['state']=='available' and info['key_sha256']==sha(release.public_bytes(pub)),
            'Unavailable or mismatched signing key')
    path=f'releases/stable/{seq}.json'
    require(info['manifest']==path,'Bad manifest path')
    detail=json.loads(read(BASE+path,32768))
    require(all(detail[k]==v for k,v in info.items()), 'Manifest mismatch')
    header=bytes.fromhex(info['header'])
    require(len(header)==512 and header.hex()==info['header'], 'Bad package header encoding')
    digest=header[64:96].hex()
    base=FILES+digest+'/'
    package_path=base+f'system-{seq}.tezupd'
    require(info['release']=='https://'+package_path, 'Unexpected download location')
    package=read(package_path,release.SLOT)
    actual=release.verify(package,pub)
    require(actual==(seq,info['version'],digest) and header==package[:512] and
            info['payload_sha256']==digest and info['sha256']==sha(package) and
            info['package_bytes']==len(package) and info['payload_bytes']==len(package)-512 and
            info['abi']==1 and info['format']=='TZUPD001' and info['chunk_bytes']==release.CHUNK,
            'Package metadata mismatch')
    chunks=detail['chunks']
    require(len(chunks)==info['chunk_count']==(len(package)-513)//release.CHUNK+1,'Wrong chunk count')
    for i,chunk in enumerate(chunks):
        offset=i*release.CHUNK
        data=read(base+str(i)+'.bin',release.CHUNK)
        require(data==package[512+offset:512+offset+release.CHUNK] and
                chunk==dict(index=i,offset=offset,bytes=len(data),sha256=sha(data)),
                f'Bad chunk {i}')
    print('Verified signed package and',len(chunks),'chunks at sequence',seq)


def check(pub,read=fetch):
    index=json.loads(read(BASE+'index.json',8192))
    require(index==json.loads(read(BASE,8192)), 'Index alias mismatch')
    require(index.get('product')=='tezzos' and index.get('schema')==1 and
            index['default_channel']=='stable','Wrong service')
    for key in ('capabilities','recovery','history'):
        require(index[key]==key+'.json','Unexpected discovery path')
        obj=json.loads(read(BASE+index[key],65536))
        if key=='history':
            require(obj.get('schema')==1 and obj.get('product')=='tezzos' and
                    obj.get('channel')=='stable','Unexpected history')
            entries=obj['releases']
            require(len(entries)<=50 and all(a['sequence']>b['sequence'] for a,b in zip(entries,entries[1:])),
                    'History out of order')
        else:
            require(obj==json.loads((HOSTING/BASE/index[key]).read_bytes()), 'Unexpected '+key)
    probe=read(FILES+'health.bin',4096)
    require(probe==(HOSTING/FILES/'health.bin').read_bytes(),'Download probe mismatch')
    for channel in ('beta','developer','canary','stable'):
        path='latest/'+channel+'.json'
        require(index['channels'][channel]==path, 'Unexpected channel URL')
        raw=read(BASE+path,8192)
        item=json.loads(raw)
        require(item['product']=='tezzos' and item['channel']==channel and
                item['architecture']=='x86_64' and item['schema']==1,'Wrong target')
        if item['state']=='no_release':
            require(item['install_enabled'] is False and item['release'] is None and 'header' not in item,
                    'Inconsistent empty channel')
            if channel=='stable':
                require(not entries and index['install_enabled'] is False,'Inconsistent index')
        else:
            require(channel=='stable' and index['install_enabled'] is True and entries and
                    entries[0]['sequence']==item['sequence'] and entries[0]['sha256']==item['sha256'],
                    'Inconsistent promotion')
            verify_available(raw,pub,read)
        print(channel,item['state'])
    print('Passed discovery, capabilities, history, recovery and binary delivery probe')


if __name__=='__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('public',type=Path,help='local trusted USB signing public key')
    args=parser.parse_args()
    print('Expected signing key',sha(release.public_bytes(args.public)))
    check(args.public)
