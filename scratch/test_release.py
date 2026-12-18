"""Local release and simulated SFTP tests. Never contacts a host."""
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import patch
from cryptography.exceptions import InvalidSignature

sys.path.insert(0,str(Path(__file__).resolve().parents[1]/'tools'))
import deploy_release as deploy
import release
import check_updates


class Site:
    def __init__(self,root):
        self.root=root
        self.changes=[]
    def stat(self,p): return (self.root/p).stat()
    def mkdir(self,p): (self.root/p).mkdir()
    def rmdir(self,p): (self.root/p).rmdir()
    def open(self,p,mode): return (self.root/p).open('xb' if mode=='wx' else mode)
    def chmod(self,p,mode): (self.root/p).chmod(mode)
    def remove(self,p): (self.root/p).unlink()
    def rename(self,p,dest):
        self.changes.append(dest)
        (self.root/p).replace(self.root/dest)
    posix_rename=rename


class TestRelease(unittest.TestCase):
    def test_publish(self):
        with TemporaryDirectory() as d, patch.dict('os.environ',TEZZ_SIGN_PASSWORD='temporary-fixture-only'):
            folder=Path(d)
            key=folder/'sign.pem'
            pub=folder/'sign.pub.pem'
            release.generate(key)
            with self.assertRaises(ValueError):
                release.generate(key)
            kernel=folder/'test.elf'
            kernel.write_bytes(b'\x7fELF\2\1\1'+bytes(9)+b'\2\0\76\0TZKEY:'+
                release.public_bytes(pub)+b'TEZZ KERNAL v0.1.27\n'+bytes(900000))
            pkg=folder/'update.tezupd'
            release.sign(kernel,key,pub,100,'0.1.27',pkg)
            data=pkg.read_bytes()
            for off in (0,8,16,24,40,64,448,512,-1):
                bad=bytearray(data)
                bad[off]^=1
                with self.assertRaises((ValueError,InvalidSignature)):
                    release.verify(bytes(bad),pub)
            stage=folder/'stage'
            release.publish(data,pub,stage,'Improvements to USB boot')
            def staged(path,limit):
                if path==check_updates.BASE:
                    path+='index.json'
                p=stage/path
                if not p.exists():
                    p=check_updates.HOSTING/path
                content=p.read_bytes()
                self.assertLessEqual(len(content),limit)
                return content
            check_updates.check(pub,staged)
            def broken(path,limit):
                content=staged(path,limit)
                return content[:-1] if path.endswith('/1.bin') else content
            with self.assertRaisesRegex(ValueError,'Bad chunk'):
                check_updates.check(pub,broken)
            with self.assertRaises(ValueError):
                release.publish(data,pub,stage)
            site=Site(folder/'site')
            live=site.root/deploy.LATEST
            live.parent.mkdir(parents=True)
            live.write_bytes((release.ROOT/'hosting'/deploy.LATEST).read_bytes())
            (site.root/deploy.DOWNLOAD).mkdir()
            with patch.object(deploy,'https_check',side_effect=OSError):
                with self.assertRaises(OSError):
                    deploy.deploy(site,stage)
            self.assertEqual(json.loads(live.read_bytes())['state'],'no_release')
            def check(path,expected):
                self.assertEqual((site.root/path).read_bytes(),expected)
            with patch.object(deploy,'https_check',side_effect=check):
                deploy.deploy(site,stage)
                self.assertEqual(live.read_bytes(),(stage/deploy.LATEST).read_bytes())
                deploy.deploy(site,stage)
                history=site.root/deploy.FEED/'history.json'
                self.assertEqual(len(json.loads(history.read_bytes())['releases']),1)
                pkg2=folder/'update2.tezupd'
                release.sign(kernel,key,pub,101,'0.1.27',pkg2)
                stage2=folder/'stage2'
                release.publish(pkg2.read_bytes(),pub,stage2)
                deploy.deploy(site,stage2)
                self.assertEqual([e['sequence'] for e in json.loads(history.read_bytes())['releases']],[101,100])
                stale=json.loads(live.read_bytes())
                stale['sequence']+=1
                live.write_text(json.dumps(stale))
                with self.assertRaises(ValueError):
                    deploy.deploy(site,stage)
            self.assertLess(next(i for i,p in enumerate(site.changes) if p.endswith('.tezupd')),
                            site.changes.index(deploy.LATEST))


if __name__=='__main__':
    unittest.main()
