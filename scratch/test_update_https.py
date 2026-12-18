"""End-to-end HTTPS update test. All trust and routing fixtures live in a temp copy."""
from contextlib import ExitStack
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import argparse
import json
from datetime import datetime, timezone, timedelta
from pathlib import Path
import shutil
import ssl
import subprocess
import sys
import tempfile
from threading import Thread

from cryptography import x509
from cryptography.hazmat.primitives import serialization, hashes
from cryptography.hazmat.primitives.asymmetric import ec
from test_update_vm import boot, record, HOME

root=Path(__file__).resolve().parents[1]
sys.path.insert(0,str(root/'tools'))
from tls_anchors import generate


def tls(folder):
    now=datetime.now(timezone.utc)
    ca=ec.generate_private_key(ec.SECP256R1())
    server=ec.generate_private_key(ec.SECP256R1())
    def name(cn):
        return x509.Name([x509.NameAttribute(x509.NameOID.COMMON_NAME,cn)])
    def cert(key,cn,is_ca):
        builder=x509.CertificateBuilder().subject_name(name(cn)).issuer_name(name('Fixture CA'))
        builder=builder.public_key(key.public_key()).serial_number(x509.random_serial_number())
        builder=builder.not_valid_before(now-timedelta(days=3)).not_valid_after(now+timedelta(days=3))
        builder=builder.add_extension(x509.BasicConstraints(ca=is_ca,path_length=None),critical=True)
        if not is_ca:
            builder=builder.add_extension(x509.SubjectAlternativeName(
                [x509.DNSName('updates.test'),x509.DNSName('download.test')]),critical=False)
        return builder.sign(ca,hashes.SHA256()).public_bytes(serialization.Encoding.PEM)
    chain=folder/'chain.pem'
    chain.write_bytes(server.private_bytes(serialization.Encoding.PEM,serialization.PrivateFormat.PKCS8,
                                          serialization.NoEncryption())+cert(server,'updates.test',False))
    ctx=ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(chain)
    return ctx,generate(cert(ca,'Fixture CA',True))


def test(args, folder):
    retried=[]
    class Handler(SimpleHTTPRequestHandler):
        def do_GET(self):
            host=self.headers['Host'].split(':')[0]
            if host not in ('updates.test','download.test'):
                return self.send_error(400)
            if host=='download.test' and len(retried)<2:
                retried.append(self.path)
                if len(retried)==1:
                    return self.send_error(503)
            self.directory=str(args.stage/host.replace('.test','.tezzcorp.com'))
            super().do_GET()
    context,anchors=tls(folder)
    with ThreadingHTTPServer(('127.0.0.1',0),Handler) as server, ExitStack() as cleanup:
        server.socket=context.wrap_socket(server.socket,server_side=True)
        Thread(target=server.serve_forever,daemon=True).start()
        cleanup.callback(server.shutdown)
        osdir=folder/'TEZZ-OS'
        for name in ('boot','desktop','drivers','kernel','lib','tools','vendor','fs','shell'):
            shutil.copytree(root/name,osdir/name)
        for name in ('build.ps1','tezz.mod'):
            shutil.copyfile(root/name,osdir/name)
        for name in ('TEZZ/lib','TEZZC/runtime'):
            shutil.copytree(root.parent/name,folder/name)
        for p in (osdir/'desktop/main.tn',osdir/'drivers/update.c'):
            p.write_text(p.read_text(encoding='utf8').replace('.tezzcorp.com/','.test/'),encoding='utf8')
        (osdir/'vendor/roots.h').write_text(anchors,encoding='ascii')
        net=folder/'TEZZ/lib/bare_net.tn'
        net.write_text(net.read_text(encoding='utf8').replace('if start(host,n,0,port,bytes,count,now)',
            f'if start(host,n,0x0a000202,{server.server_port},bytes,count,now)'),encoding='utf8')
        feed = args.stage/'updates.tezzcorp.com/tezzos/v1/latest/stable.json'
        floor = int(json.loads(feed.read_bytes())['sequence']) - 1
        with (args.logs/'build.log').open('w') as out:
            subprocess.run(['powershell','-NoProfile','-ExecutionPolicy','Bypass','-File','build.ps1',
                '-UsbImage','-FactorySequence',str(floor),'-UpdatePublicKey',args.public.resolve(),'-SdkRoot',folder,
                '-TezzC',root.parent/'TEZZC/bin/tezzc.exe'],cwd=osdir,stdout=out,stderr=subprocess.STDOUT,check=True)
        disk=shutil.copyfile(osdir/'build/tezzos-usb.img',folder/'usb.img')
        args.fixture=True
        args.online=False
        boot(args,folder,'setup','Factory USB',True)
        first=disk.read_bytes()
        assert len(retried)==2 and retried[0]==retried[1],retried
        assert record(first)[40]==1
        boot(args,folder,'installed','Trial confirmed')
        last=disk.read_bytes()
        assert record(last)[32]==1 and last[HOME:]==first[HOME:]
        print('HTTPS check, signed download, USB staging, reboot and confirmation passed')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    for name in ('stage','public','firmware','vars','logs'):
        parser.add_argument(name,type=Path)
    parser.add_argument('--automatic',action='store_true')
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    args=parser.parse_args()
    args.logs.mkdir(exist_ok=True,parents=True)
    with tempfile.TemporaryDirectory() as tmp:
        try:
            test(args,Path(tmp))
        finally:
            for pattern in ('*.ppm','*.log'):
                for path in Path(tmp).glob(pattern):
                    shutil.copyfile(path,args.logs/path.name)
