"""Check an offline Settings upgrade on a disposable native installation."""
from pathlib import Path
from argparse import ArgumentParser
from tempfile import TemporaryDirectory
from time import sleep
from test_setup_vm import boot, blank, MIB, SIZE, read, write
from test_update_vm import package_disk

def check(args, folder):
    assert args.source.stat().st_size == SIZE
    disk = blank(folder/'system.img')
    home = 5633*MIB
    for start,length in [(0,8*MIB),(513*MIB,6*MIB),(4609*MIB,6*MIB),
                         (home,32*MIB),(SIZE-33*512,33*512)]:
        write(disk,start,read(args.source,start,length))
    data = args.package.read_bytes()
    media = folder/'package.img'
    package_disk(media,data)
    with boot(args,folder,[disk],False) as g:
        g.key('f2')
        sleep(.6)
        w,h,_ = g.capture()
        x = min(w-520,(w-584)//2+112)
        y = min(h-418,(h-216)//2+42)
        def click(dx,row):
            g.move_to(x+dx,y+54+44*row+18,w,h)
            g.click()
            sleep(.6)
        click(60,5)
        g.call('blockdev-add',driver='raw',file={'driver':'file','filename':media.as_posix()},
               **{'node-name':'update'})
        g.call('device_add',driver='usb-storage',bus='xhci.0',drive='update',id='update-usb')
        sleep(3)
        click(245,4)
        g.until(lambda:'USB package verified for review' in g.log(),'review')
        assert 'Trial scheduled' not in g.log()
        click(245,4)
        g.until(lambda:'[Update] Trial scheduled' in g.log(),'stage B')
    assert read(disk,2561*MIB,len(data)) == data
    with boot(args,folder,[disk],False) as g:
        g.until(lambda:'[Update] Slot B' in g.log(),'native B')
        assert '[Update] Trial confirmed' in g.log()
    assert read(args.source,home,32*MIB) == read(disk,home,32*MIB)
    print('PASS SSD Settings verified package, staged B, confirmed on boot and preserved home')

if __name__=='__main__':
    p=ArgumentParser()
    for name in ('source','package','firmware','vars'):
        p.add_argument(name,type=Path)
    p.add_argument('--qemu',default='qemu-system-x86_64')
    with TemporaryDirectory() as tmp:
        check(p.parse_args(),Path(tmp))
