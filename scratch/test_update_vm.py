"""Exercise Setup, signed boots, automatic fallback and rollback on a copy."""
import argparse
import shutil
import struct
import tempfile
import zlib
from pathlib import Path
from subprocess import PIPE, Popen
from time import sleep
from test_uefi_vm import Guest
from test_tezzfs_vm import MOUNT

ESP = 2048*512
HOME = 98304*512


def record(image):
    records = [image[ESP+i*512:ESP+(i+1)*512] for i in (16,24)]
    return max((r for r in records if zlib.crc32(r[:508]) == int.from_bytes(r[508:],'little')),
               key=lambda r: int.from_bytes(r[8:16],'little'))


def package_disk(path, data):
    # FAT16 superfloppy with one short-name file.
    assert 0 < len(data) <= 6*1024*1024
    image=bytearray(64000*512)
    struct.pack_into('<HBHBHHBH',image,11,512,8,1,1,16,64000,248,32)
    image[510:512]=bytes([85,170])
    struct.pack_into('<HH',image,512,65528,65535)
    last=1+(len(data)+4095)//4096
    for c in range(2,last+1):
        struct.pack_into('<H',image,512+2*c,c+1 if c<last else 65535)
    root=33*512
    image[root:root+11]=b'TEZZOS  UPD'
    struct.pack_into('<HI',image,root+26,2,len(data))
    image[root+512:root+512+len(data)]=data
    path.write_bytes(image)


def boot(args, folder, label, expected, gui=False):
    disk = folder/'usb.img'
    nvram = shutil.copyfile(args.vars,folder/'vars.fd')
    serial = folder/'serial.log'
    serial.write_bytes(b'')
    command = [args.qemu,'-machine','q35','-cpu','max','-m','512M','-nic','none',
               '-vga','std','-display','none','-no-reboot','-qmp','stdio','-monitor','none',
               '-serial','file:'+serial.as_posix(),
               '-drive',f'if=pflash,format=raw,readonly=on,file={args.firmware.as_posix()}',
               '-drive',f'if=pflash,format=raw,file={nvram.as_posix()}',
               '-device','qemu-xhci,id=xhci',
               '-drive',f'if=none,format=raw,id=stick,file={disk.as_posix()}',
               '-device','usb-storage,bus=xhci.0,drive=stick,bootindex=1']
    fault = getattr(args,'flush_fault',None)
    if fault:
        # blkdebug only touches the private USB image. Let all writes
        # complete, then fail the first flush or every flush with EIO.
        assert fault in ('once','always') and label=='setup'
        idx = command.index('-device') + 2
        assert 'id=stick,' in command[idx+1]
        command[idx:idx+2] = ['-blockdev',
            'driver=blkdebug,node-name=stick,image.driver=file,image.filename='
            +disk.as_posix()+',inject-error.0.event=none,inject-error.0.iotype=flush,'
            +'inject-error.0.errno=5,inject-error.0.once='+('on' if fault=='once' else 'off')]
    if getattr(args,'readonly_home',False):
        idx = command.index('-device') + 3
        assert 'id=stick,' in command[idx]
        command[idx] += ',readonly=on'
    if getattr(args,'check_storage',False):
        command += ['-drive',f'if=none,format=raw,id=sata,file={(folder/"sata.img").as_posix()}',
                    '-device','ide-hd,bus=ide.4,drive=sata']
    late = getattr(args,'late_usb',False) and label=='setup'
    if late:
        good = shutil.copyfile(args.image,folder/'late.img')
        command += ['-drive',f'if=none,format=raw,id=late,file={good.as_posix()}']
    if args.online or getattr(args,'fixture',False):
        start=command.index('-nic')
        command[start:start+2]=['-netdev','user,id=net','-device','e1000,netdev=net']
    offline = getattr(args,'offline',False) and label=='setup'
    if offline:
        package_disk(folder/'update.img',args.first.read_bytes())
        command += ['-drive',f'if=none,format=raw,id=update,file={(folder/"update.img").as_posix()}']
    with Popen(command, stdin=PIPE, stdout=PIPE) as vm:
        try:
            guest=Guest(vm,folder,180)
            guest.until(lambda: '[Desktop] First frame' in guest.log(), 'desktop')
            assert (MOUNT in guest.log()) == (expected is not None), guest.log()[-1500:]
            sleep(0.7)
            print(label,[l for l in guest.log().splitlines() if 'Update' in l],flush=True)
            if expected is None:
                assert 'Trial confirmed' not in guest.log()
            else:
                assert '[Update] '+expected in guest.log(), guest.log()[-1200:]
            if label=='cold home':
                guest.key('f1')
                sleep(0.6)
                guest.type('cat /home/desktop-note.txt\n')
                guest.until(lambda: '\nlate28\n' in guest.log().replace('\r',''), 'persisted RAM note')
            if late:
                w,h,_=guest.capture()
                guest.type('late28')
                guest.move_to(w//2-110,(h-216)//2+156,w,h)
                guest.click()
                sleep(0.6)
                guest.capture('ram-note')
            if gui:
                guest.key('f2')
                sleep(0.6)
                w,h,_=guest.capture()
                x=min(w-520,(w-584)//2+112)
                y=min(h-394,(h-216)//2+42)
                def click(dx,dy):
                    guest.move_to(x+dx,y+dy,w,h)
                    guest.click()
                    sleep(0.5)
                click(60,54+44*(4 if label=='setup' else 5)+18)
                guest.capture(label)
                if late:
                    click(60,54+44*5+18)
                    click(245,54+44*3+18)
                    sleep(12)
                    guest.capture('ram-update')
                    click(245,54+44*4+18)
                    guest.capture('ram-setup')
                    guest.call('device_add',driver='usb-storage',bus='xhci.0',drive='late',id='late-usb')
                    sleep(3)
                    click(245,54+44*3+18)
                    guest.capture('retry')
                    assert 'Attached blank boot USB' in guest.log(), guest.log()[-900:]
                if label=='setup':
                    click(245,54+44*3+18)
                    guest.capture('update')
                    if fault:
                        guest.key('f1')
                        sleep(0.6)
                        guest.type('lsblk\n')
                        guest.until(lambda: '  Snapshot ' in guest.log(), 'flush report')
                        if fault=='always':
                            assert '[Update] Setup complete' not in guest.log()
                            assert 'USB command aborted  attempts 2  initial sense 0x0B' in guest.log()
                            assert 'Last sync failure: Home data flush failed' in guest.log()
                            assert 'Snapshot 1 ' in guest.log()
                        else:
                            assert '[Update] Setup complete' in guest.log()
                            assert 'Snapshot 2 ' in guest.log()
                    else:
                        assert '[Update] Setup complete' in guest.log()
                    if offline:
                        guest.call('device_add',driver='usb-storage',bus='xhci.0',drive='update',id='update-usb')
                        sleep(3)
                        for attempt in (1,2):
                            click(245,54+44*4+18)
                            guest.until(lambda: guest.log().count('USB package verified for review')==attempt,'verify USB')
                            guest.capture('review')
                            assert 'Trial scheduled' not in guest.log()
                            if attempt==1:
                                click(245,54+44*3+18)
                                assert 'Trial scheduled' not in guest.log()
                        click(245,54+44*4+18)
                        guest.until(lambda: '[Update] Trial scheduled' in guest.log(),'offline update')
                        guest.capture('scheduled')
                    elif getattr(args,'fixture',False):
                        if args.automatic:
                            guest.key('f7')
                            sleep(0.5)
                            click(245,54+44*4+18)
                        else:
                            click(245,54+44*3+18)
                            sleep(2)
                            guest.capture('available')
                            click(245,54+44*4+18)
                        guest.until(lambda: '[Update] Trial scheduled' in guest.log(), 'signed download')
                        guest.capture('scheduled')
                    elif args.online:
                        click(245,54+44*3+18)
                        sleep(15)
                        guest.capture('checked')
                else:
                    for _ in range(2):
                        click(250,54+44*5+18)
            if getattr(args,'readonly_home',False):
                guest.key('f1')
                sleep(0.6)
                guest.type('sync\n')
                guest.until(lambda: 'Could not commit /home' in guest.log(), 'write failure')
                guest.type('lsblk\n')
                guest.until(lambda: 'Last sync failure: Home ' in guest.log(), 'failure reported')
                assert 'USB write protected' in guest.log(), guest.log()[-950:]
                print('PASS write-protected USB reported to sync and lsblk', flush=True)
            if getattr(args,'check_storage',False):
                guest.key('f1')
                sleep(0.6)
                guest.type('lsblk\n')
                guest.until(lambda: 'GPT verified  inventory only' in guest.log(), 'native SATA inventory')
                guest.until(lambda: 'TEZZFS USB' in guest.log(), 'mounted boot USB')
                assert 'logical bytes 512' in guest.log()
                assert 'USB flush  SYNCHRONIZE CACHE(10)  attempts 1' in guest.log(), guest.log()[-1400:]
            guest.call('quit')
            vm.wait(timeout=10)
        except Exception:
            if vm.poll() is None:
                guest.deadline += 5
                guest.capture('error')
            raise
        finally:
            if vm.poll() is None:
                vm.kill()


def stage(disk, package, slot, corrupt=False):
    image=bytearray(disk.read_bytes())
    rec=bytearray(record(image))
    seq=struct.unpack_from('<Q',package,8)[0]
    assert seq>struct.unpack_from('<Q',rec,48)[0]
    gen=struct.unpack_from('<Q',rec,8)[0]+1
    struct.pack_into('<Q',rec,8,gen)
    struct.pack_into('<II',rec,36,0,slot)
    struct.pack_into('<Q',rec,56+8*(slot-1),seq)
    struct.pack_into('<I',rec,508,zlib.crc32(rec[:508]))
    offset=ESP+(16 if gen%2 else 24)*512
    image[offset:offset+512]=rec
    start=ESP+(32+12288*(slot-1))*512
    image[start:start+len(package)]=package
    if corrupt:
        image[start+456]^=1
    disk.write_bytes(image)


def test(args,folder):
    disk=shutil.copyfile(args.image,folder/'usb.img')
    if args.late_usb:
        # Simulate an absent home partition on a disposable boot disk.
        with disk.open('r+b') as f:
            f.seek(466)
            f.write(b'\x00')
        before = disk.read_bytes()
        boot(args,folder,'setup',None,True)
        assert disk.read_bytes()==before
        assert record((folder/'late.img').read_bytes())[44]==1
        shutil.copyfile(folder/'late.img',disk)
        boot(args,folder,'cold home','Factory USB')
        print('Passed late USB recovery, isolation, enrollment and cold read of RAM note')
        return
    boot(args,folder,'setup','Factory USB',True)
    if args.online: return
    base=disk.read_bytes()
    assert record(base)[44]==1
    if args.offline:
        assert record(base)[40]==1
        boot(args,folder,'updated','Slot A')
        result=disk.read_bytes()
        assert record(result)[32]==1 and record(result)[40]==0
        assert record(result)[48:56]==args.first.read_bytes()[8:16]
        assert result[HOME:]==base[HOME:]
        print('PASS Settings USB review, cancellation, install, trial and confirmation')
        return
    stage(disk,args.first.read_bytes(),1,True)
    boot(args,folder,'bad signature','Factory USB')
    assert record(disk.read_bytes())[40]==0
    stage(disk,args.first.read_bytes(),1)
    boot(args,folder,'trial A','Slot A')
    a=disk.read_bytes()
    assert record(a)[32]==1 and record(a)[40]==0
    stage(disk,args.second.read_bytes(),2)
    # Simulate loss of the required home volume during a valid signed trial.
    with disk.open('r+b') as f:
        f.seek(HOME)
        f.write(bytes(512))
    boot(args,folder,'no home',None)
    failed=record(disk.read_bytes())
    assert failed[32]==1 and failed[40]==0 and failed[72]==1
    with disk.open('r+b') as f:
        f.seek(HOME)
        f.write(a[HOME:HOME+512])
    boot(args,folder,'automatic rollback','Slot A')
    stage(disk,args.second.read_bytes(),2)
    boot(args,folder,'trial B','Slot B',True)
    assert record(disk.read_bytes())[40]==1
    boot(args,folder,'rollback','Slot A')
    last=disk.read_bytes()
    assert record(last)[32]==1 and record(last)[36]==2
    assert record(last)[48:56]==args.second.read_bytes()[8:16]
    assert last[HOME:]==base[HOME:]
    print('Passed GUI setup, rejection, A/B trials, rollback, preserved home')


if __name__=='__main__':
    parser=argparse.ArgumentParser()
    for name in ('image','first','second','firmware','vars'):
        parser.add_argument(name,type=Path)
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    parser.add_argument('--online',action='store_true',help='only check public stable feed in the GUI')
    parser.add_argument('--late-usb',action='store_true',help='test RAM boot and hotplug recovery with --online')
    parser.add_argument('--logs',type=Path)
    parser.add_argument('--offline',action='store_true',help='review and install first from FAT16, ignoring second')
    args=parser.parse_args()
    if args.offline and args.online: parser.error('Choose one update source')
    if args.late_usb and not args.online: parser.error('--late-usb requires --online')
    with tempfile.TemporaryDirectory() as tmp:
        directory=Path(tmp)
        try:
            test(args,directory)
        finally:
            if args.logs:
                args.logs.mkdir(exist_ok=True,parents=True)
                for pattern in ('*.ppm','*.log'):
                    for path in directory.glob(pattern):
                        shutil.copyfile(path,args.logs/path.name)
