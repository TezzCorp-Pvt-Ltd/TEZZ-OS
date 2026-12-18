"""Local Phase 3 end-to-end tests. All writable media are temporary files."""
from pathlib import Path
from argparse import ArgumentParser
from contextlib import contextmanager
from tempfile import TemporaryDirectory
from subprocess import PIPE, Popen, run
import os
from shutil import copyfile
from time import sleep
from struct import unpack_from, pack_into
from zlib import crc32
from uuid import uuid4
from test_uefi_vm import Guest
from test_tezzfs_vm import MOUNT

MIB = 1024**2
SIZE = 6144*MIB

@contextmanager
def boot(args, folder, disks, usb=True, *, expected_log=MOUNT):
    nvram = copyfile(args.vars, folder/'vars.fd')
    serial = folder/'serial.log'
    serial.write_bytes(b'')
    cmd = [args.qemu,'-machine','q35','-cpu',getattr(args,'cpu','max'),'-m','512M','-nic','none',
           '-vga','std','-display','none','-no-reboot','-qmp','stdio','-monitor','none',
           '-serial','file:'+serial.as_posix(),
           '-drive',f'if=pflash,format=raw,readonly=on,file={args.firmware.as_posix()}',
           '-drive',f'if=pflash,format=raw,file={nvram.as_posix()}',
           '-device','qemu-xhci,id=xhci']
    if usb:
        cmd += ['-drive',f'if=none,format=raw,id=stick,file={(folder/"stick.img").as_posix()}',
                '-device','usb-storage,bus=xhci.0,drive=stick,bootindex=1']
    for i,path in enumerate(disks):
        cmd += ['-blockdev',f'driver=file,node-name=original{i},filename={path.as_posix()}',
                '-blockdev',f'driver=raw,file=original{i},node-name=d{i}',
                '-device',f'ide-hd,bus=ide.{i},drive=d{i},serial=TEST{i},bootindex={i+2}']
    with Popen(cmd,stdin=PIPE,stdout=PIPE) as vm:
        guest=Guest(vm,folder,100)
        try:
            guest.until(lambda: '[Desktop] First frame' in guest.log(), 'desktop')
            sleep(.6)
            assert expected_log in guest.log(), guest.log()[-1500:]
            yield guest
        finally:
            if vm.poll() is None:
                vm.kill()

def wizard(g,repair=False,second=False,cancel=False,swap=False,erase=False,blocked=False):
    g.key('f7')
    sleep(.6)
    w,h,_=g.capture()
    x=min(w-520,(w-584)//2+112)
    y=min(h-418,(h-216)//2+42)
    previous=None
    def click(i):
        nonlocal previous
        if previous is None:
            g.move_to(x+245,y+54+44*i+18,w,h)
        elif i!=previous:
            g.move(0,44*(i-previous))
        previous=i
        g.click()
        sleep(.32)
    g.capture('setup')
    click(5)
    g.capture('welcome')
    click(4 if repair else 3)
    if not repair:
        click(3)
    click(3)
    if not repair:
        click(2)
        g.type('alex')
        click(3)
    if second:
        click(3)
        click(3)
        g.capture('small')
        assert 'Need at least' in g.log(),g.log()[-500:]
        click(5)
        click(4)
    click(3)
    if not repair:
        g.capture('method')
        if erase:
            click(3)
            g.until(lambda:'Read-only or ambiguous disk' in g.log(),'no implicit erase')
            click(4)
            if blocked:
                g.capture('invalid')
                g.until(lambda:g.log().count('Read-only or ambiguous disk')>=2,'invalid GPT rejected')
                return
        else:
            click(3)
    g.capture('target')
    click(3)
    click(3)
    g.capture('warning')
    click(3)
    click(2)
    if erase:
        g.type('erase2')
        click(3)
        assert '[Setup] Authenticating installer' not in g.log()
        click(4)
        click(3)
        click(2)
        g.type('erase1')
    else:
        g.type('repair' if repair else 'install')
    g.capture('confirm')
    if cancel:
        click(5)
        assert '[Setup] Authenticating installer' not in g.log()
    elif swap:
        # Change the target under the guest after selecting and previewing it.
        g.call('blockdev-add',driver='file',filename=swap.as_posix(),**{'node-name':'replacement'})
        g.call('blockdev-reopen',options=[{'driver':'raw','node-name':'d0','file':'replacement'}])
        click(3)
        g.until(lambda:'Disk or USB changed' in g.log(),'changed target rejected')
    else:
        click(3)
        g.until(lambda:'[Setup] Authenticating installer' in g.log(),'installer started')
        g.capture('progress')

def blank(path,size=SIZE):
    path.touch(exist_ok=False)
    if os.name=='nt':
        run(['fsutil','sparse','setflag',str(path)],check=True)
    with path.open('r+b') as f:
        f.seek(size-1)
        f.write(b'\0')
    return path


def read(path,offset,n):
    with path.open('rb') as f:
        f.seek(offset)
        return f.read(n)

def write(path,offset,payload):
    with path.open('r+b') as f:
        f.seek(offset)
        f.write(payload)

def existing(path,dell=False):
    # An existing ESP and an unrelated partition, deliberately out of order.
    total=path.stat().st_size//512
    mbr=bytearray(512)
    mbr[450]=0xee
    pack_into('<II',mbr,454,1,0xffffffff if dell else total-1)
    mbr[510:]=b'\x55\xaa'
    write(path,0,mbr)
    entries=bytearray(16384)
    pack_into('<16s16sQQ',entries,0,uuid4().bytes_le,uuid4().bytes_le,total-4096,total-2049)
    pack_into('<16s16sQQ',entries,97*128,bytes.fromhex('28732ac11ff8d211ba4b00a0c93ec93b'),
              uuid4().bytes_le,2048,8191)
    if dell:
        entries=bytearray(16384)
        for i,(start,count) in enumerate([(2048,204800),(206848,32768),
                                         (239616,498790065),(499030016,1085440)]):
            pack_into('<16s16sQQ',entries,128*i,uuid4().bytes_le,uuid4().bytes_le,start,start+count-1)
    guid=uuid4().bytes_le
    for here,other,table in [(1,total-1,2),(total-1,1,total-33)]:
        h=bytearray(512)
        pack_into('<8sIIIIQQQQ16sQIII',h,0,b'EFI PART',65536,92,0,0,here,other,34,total-34,
                  guid,table,128,128,crc32(entries))
        pack_into('<I',h,16,crc32(h[:92]))
        write(path,512*here,h)
        write(path,512*table,entries)
    write(path,MIB,b'preserve-efi')
    write(path,SIZE-2*MIB,b'preserve-existing')
    return mbr,entries,guid

def verify_disk(target,stick,old=None):
    total=target.stat().st_size//512
    m=read(target,0,512)
    assert m[510:]==b'\x55\xaa' and m[450]==0xee
    assert unpack_from('<II',m,454)==(1,min(total-1,0xffffffff))
    tables=[]
    for sector in [1,total-1]:
        h=bytearray(read(target,sector*512,92))
        assert h[:8]==b'EFI PART'
        crc=unpack_from('<I',h,16)[0]
        pack_into('<I',h,16,0)
        assert crc32(h)==crc
        table=read(target,unpack_from('<Q',h,72)[0]*512,16384)
        assert crc32(table)==unpack_from('<I',h,88)[0]
        tables.append(table)
    assert tables[0]==tables[1]
    if old:
        mbr,entries,guid=old
        assert read(target,0,512)==mbr and h[56:72]==guid
        for i in [0,97]:
            assert table[i*128:i*128+128]==entries[i*128:i*128+128]
        assert read(target,MIB,12)==b'preserve-efi'
        assert read(target,SIZE-2*MIB,17)==b'preserve-existing'
    first=(4 if old else 1)*MIB
    parts=[]
    for i in range(128):
        e=table[i*128:i*128+128]
        if e[56:68]=='TEZZOS'.encode('utf-16-le'):
            parts.append(unpack_from('<QQ',e,32))
    assert len(parts)==5
    if not old:
        assert not any(table[5*128:])
        assert parts[-1][1]+1==(total-33)//2048*2048
    assert [s*512-first for s,_ in parts]==[v*MIB for v in (0,512,2560,4608,5632)]
    assert all(parts[i][1]+1==parts[i+1][0] for i in range(4))
    base=2080*512
    package=read(stick,base,512+unpack_from('<I',read(stick,base+16,4))[0])
    length=unpack_from('<I',package,104)[0]
    assert read(target,first+2104*512,length)==read(stick,base+6*MIB,length)
    for slot in [512,4608]:
        assert read(target,first+slot*MIB,len(package))==package
    marker=read(target,first+5632*MIB,24)
    assert marker[:8]==b'TZFSVOL3'
    assert unpack_from('<III',marker,8)==(3,parts[-1][1]-parts[-1][0]+1,512)
    assert unpack_from('<I',marker,20)[0]==crc32(marker[:20])

def dedicated(args,folder,stick):
    print(folder,flush=True)
    target=blank(folder/'target.img')
    small=blank(folder/'small.img',8*MIB)
    with boot(args,folder,[small,target]) as g:
        wizard(g,second=True)
        g.until(lambda:'Installation verified' in g.log(),'verified install')
        print('Installed',flush=True)
    verify_disk(target,stick)
    assert small.read_bytes()==bytes(8*MIB)
    with boot(args,folder,[target],False) as g:
        g.key('f1')
        sleep(.7)
        g.type('whoami\n')
        g.until(lambda:'alex (UID 1000' in g.log(),'installed profile')
        print('Booted without USB',flush=True)

    # A changed automatic update preference is a valid newer record.
    record=bytearray(read(target,MIB+16*512,512))
    pack_into('<Q',record,8,2)
    pack_into('<I',record,76,1)
    pack_into('<I',record,508,crc32(record[:508]))
    write(target,MIB+24*512,record)
    before=read(target,5633*MIB,32*MIB)
    write(target,513*MIB,b'bad!')
    write(target,MIB+2104*512,b'bad!')
    with boot(args,folder,[target]) as g:
        wizard(g,repair=True)
        g.until(lambda:'System A restored and verified' in g.log(),'repair')
    verify_disk(target,stick)
    assert before==read(target,5633*MIB,32*MIB)
    assert read(target,MIB+24*512,512)==record
    print('Repaired A with unchanged home and boot preference')

def coexist(args,folder,stick):
    target=blank(folder/'coexist.img')
    old=existing(target)
    maps=read(target,0,34*512),read(target,SIZE-33*512,33*512)
    with boot(args,folder,[target]) as g:
        wizard(g,cancel=True)
        assert not any(read(target,4*MIB,512))
        assert not any(read(target,4612*MIB,512))
        print('Cancelled')
        wizard(g)
        g.until(lambda:'Writing System A' in g.log(),'in progress')
        g.call('stop')
    assert maps==(read(target,0,34*512),read(target,SIZE-33*512,33*512))
    assert read(target,4612*MIB,8)==b'TZUPD001'
    print('Power cut before publication, original GPT intact')
    with boot(args,folder,[target]) as g:
        wizard(g)
        g.until(lambda:'Installation verified' in g.log(),'coexistence')
    verify_disk(target,stick,old)
    print('Coexistence verified')

def rejected(args,folder,stick):
    target=blank(folder/'change.img')
    replacement=blank(folder/'replacement.img')
    existing(replacement)
    before=read(replacement,0,34*512)
    with boot(args,folder,[target]) as g:
        wizard(g,swap=replacement)
    assert read(target,0,34*512)==bytes(34*512)
    assert read(replacement,0,34*512)==before and read(replacement,MIB,12)==b'preserve-efi'
    assert not any(read(replacement,4609*MIB,512))
    print('Same capacity disk swap blocked')
    target=blank(folder/'tamper.img')
    write(stick,2080*512+448,b'\0'*64)
    with boot(args,folder,[target]) as g:
        wizard(g)
        g.until(lambda:'Invalid installer signature' in g.log(),'signature failure')
    assert not any(read(target,0,34*512)) and not any(read(target,4609*MIB,512))
    print('Tampered installer blocked')

def replace(args,folder,stick):
    # Exact sector count, four extents and saturated protective length from
    # the Dell. Use a sparse disposable file, never a physical disk.
    size=500118192*512
    target=blank(folder/'geonix.img',size)
    old=existing(target,dell=True)
    def snapshot():
        return (read(target,0,34*512),read(target,size-33*512,33*512),
                read(target,MIB,512),read(target,4609*MIB,512))
    original=snapshot()
    other=blank(folder/'other.img')
    existing(other)
    untouched=(read(other,0,34*512),read(other,MIB,512),read(other,SIZE-33*512,33*512))
    with boot(args,folder,[target,other]) as g:
        wizard(g,erase=True,cancel=True)
        assert snapshot()==original
        print('Free-space mode, wrong erase word and cancellation protected the disk',flush=True)
        wizard(g,erase=True)
        g.until(lambda:'Installation verified' in g.log(),'whole-disk installation')
        g.capture('replaced')
    assert untouched==(read(other,0,34*512),read(other,MIB,512),read(other,SIZE-33*512,33*512))
    verify_disk(target,stick)
    assert read(target,512+56,16)!=old[2]
    print('Replaced full GPT with correct protective length and five new partitions',flush=True)
    with boot(args,folder,[target],False) as g:
        g.key('f1')
        sleep(.7)
        g.type('whoami\nlsblk\n')
        g.until(lambda:'alex (UID 1000' in g.log() and 'GPT verified' in g.log(),'new SSD home')
        assert 'protective size mismatch' not in g.log()
        print('Replaced disk booted without USB',flush=True)

def invalid(args,folder,stick):
    # A saturated protective entry is never a reason to skip either GPT CRC.
    size=500118192*512
    target=blank(folder/'corrupt.img',size)
    existing(target,dell=True)
    # OVMF reconstructs one damaged header from its valid peer before
    # starting TEZZOS. Damage both to exercise the kernel rejection path.
    write(target,512+16,b'BAD!')
    write(target,size-512+16,b'BAD!')
    before=read(target,0,34*512),read(target,size-33*512,33*512)
    with boot(args,folder,[target]) as g:
        wizard(g,erase=True,blocked=True)
        assert '[Setup] Authenticating installer' not in g.log()
    assert before==(read(target,0,34*512),read(target,size-33*512,33*512))
    assert read(target,MIB,12)==b'preserve-efi'
    assert not any(read(target,4609*MIB,512))
    print('Corrupt GPT headers blocked in erase mode')

def main(args,folder):
    for test in (replace,invalid,dedicated,coexist,rejected):
        if args.case and args.case!=test.__name__:
            continue
        stick=copyfile(args.image,folder/'stick.img')
        test(args,folder,stick)
        if test!=rejected:
            assert args.image.read_bytes()==stick.read_bytes()

if __name__=='__main__':
    parser=ArgumentParser()
    parser.add_argument('image',type=Path)
    parser.add_argument('firmware',type=Path)
    parser.add_argument('vars',type=Path)
    parser.add_argument('--qemu',default='qemu-system-x86_64')
    parser.add_argument('--out',type=Path)
    parser.add_argument('--case',choices=['replace','invalid','dedicated','coexist','rejected'])
    args=parser.parse_args()
    if args.out:
        args.out.mkdir(parents=True)
        main(args,args.out.resolve())
    else:
        with TemporaryDirectory() as temp:
            main(args,Path(temp))
