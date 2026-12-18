"""Exercise EFI A/B and TEZZFS3 on a disposable copy of the dedicated VM disk."""
from test_setup_vm import boot, read, write, blank, MIB, SIZE, ArgumentParser, Path, sleep
from test_tezzfs_vm import guest_command, COMMIT
from struct import pack, unpack_from, pack_into
from zlib import crc32
from tempfile import TemporaryDirectory

HOME=5633*MIB
A=513*MIB
B=2561*MIB

def record(d,generation,active,previous,pending,attempted=0):
    r=bytearray(read(d,MIB+16*512,512))
    seq=unpack_from('<Q',read(d,A,512),8)[0]
    pack_into('<Q',r,8,generation)
    pack_into('<IIIIQQQI',r,32,active,previous,pending,1,seq,seq,seq,attempted)
    pack_into('<I',r,508,crc32(r[:508]))
    write(d,MIB+(16 if generation%2 else 24)*512,r)

def check(args,folder):
    d=blank(folder/'scratch.img')
    assert args.source.stat().st_size==SIZE
    for off,n in [(0,8*MIB),(A,6*MIB),(4609*MIB,6*MIB),(HOME,262*512),(SIZE-33*512,33*512)]:
        write(d,off,read(args.source,off,n))
    # Use the factory copies so an interrupted repair test can be rerun.
    write(d,A,read(d,4609*MIB,6*MIB))
    write(d,MIB+2104*512,read(args.source.parent/'stick.img', (2080*512)+6*MIB, 4))
    if args.staged:
        # Output of test_update.c after real signed download and readback.
        data=args.staged.read_bytes()
        assert len(data)==32*512+6*MIB
        assert data[16*512+16:16*512+32]==read(d,MIB+16*512+16,16)
        write(d,MIB,data[:32*512])
        write(d,B,data[32*512:])
        assert unpack_from('<Q',read(d,B,16),8)>unpack_from('<Q',read(d,A,16),8)
    else:
        write(d,B,read(d,A,6*MIB))
        record(d,2,1,0,2)
    # Seed a binary extent over the original 15.94 MiB limit.
    payload=bytes(range(256))*(17*4096)
    index=read(d,HOME+1024,256)+pack('<HBBIHHI32sIIQ',0,1,3,len(payload),0o600,0,1000,b'big',262,crc32(payload),0)
    write(d,HOME+262*512,payload)
    write(d,HOME+1024,index)
    h=pack('<8sQIII',b'TZFSSNP3',1,3+len(payload)//512,5,crc32(index))
    write(d,HOME+512,h+pack('<I',crc32(h)))
    with boot(args,folder,[d],False) as g:
        g.until(lambda:'[Update] Slot B' in g.log(),'trial B')
        assert '[Update] Trial confirmed' in g.log()
        g.key('f1')
        sleep(.8)
        guest_command(g,'df','/home TEZZFS v3')
        g.type('cp /home/big /home/copy\n')
        sleep(1)
        guest_command(g,'sync',COMMIT)
        print('confirmed B, saved snapshot',flush=True)
    h=read(d,HOME+130*512,512)
    assert unpack_from('<I',h,16)[0]>=2*len(payload)//512,h[:32]
    idx=read(d,HOME+131*512,unpack_from('<I',h,20)[0]*64)
    offsets={idx[i+16:i+20].rstrip(bytes(1)):unpack_from('<I',idx,i+48)[0] for i in range(0,len(idx),64)}
    assert offsets[b'big']==262 and offsets[b'copy']!=262
    assert read(d,HOME+offsets[b'copy']*512,len(payload))==payload
    if args.staged:
        confirmed=read(d,MIB+24*512,512)
        assert unpack_from('<III',confirmed,32)==(2,1,0)
        assert unpack_from('<Q',confirmed,48)==unpack_from('<Q',read(d,B,16),8)
        # Select the previous signed A as a manual rollback on the next boot.
        r=bytearray(confirmed)
        pack_into('<Q',r,8,5)
        pack_into('<I',r,40,1)
        pack_into('<I',r,508,crc32(r[:508]))
        write(d,MIB+16*512,r)
        with boot(args,folder,[d],False) as g:
            g.until(lambda:'[Update] Slot A' in g.log(),'rollback A')
            assert '[Update] Trial confirmed' in g.log()
        assert read(d,MIB+16*512+48,8)==confirmed[48:56]
        print('PASS newer signed B and rollback to older A with sequence floor retained')
        return
    # Bad trial must disarm and leave B selected.
    record(d,5,2,0,1)
    write(d,A+1024,b'broken')
    with boot(args,folder,[d],False) as g:
        g.until(lambda:'[Update] Slot B' in g.log(),'fallback B')
        assert '[Update] Trial confirmed' not in g.log()
        g.key('f1')
        sleep(.8)
        guest_command(g,'df','TEZZFS v3 committed bytes 35653120')
    r=read(d,MIB+24*512,512)
    assert unpack_from('<Q',r,8)[0]==6 and unpack_from('<I',r,40)[0]==0 and r[72]==1
    record(d,7,1,2,0)
    with boot(args,folder,[d],False) as g:
        g.until(lambda:'[Update] Slot B' in g.log(),'corrupt A fallback B')
    # A trial which never reached the desktop was already disarmed in EFI.
    write(d,A,read(d,B,6*MIB))
    record(d,9,2,0,0,1)
    with boot(args,folder,[d],False) as g:
        g.until(lambda:'[Update] Slot B' in g.log(),'unconfirmed trial rolled back')
        assert '[Update] Trial confirmed' not in g.log()
    # Neither slot is valid. Signed recovery should run without promotion.
    record(d,10,2,1,0)
    write(d,A+1024,b'broken')
    write(d,B+1024,b'broken')
    before=read(d,MIB+16*512,9*512)
    with boot(args,folder,[d],False) as g:
        g.until(lambda:'[Update] SSD recovery' in g.log(),'recovery boot')
        assert '[Update] Slot' not in g.log()
    assert read(d,MIB+16*512,9*512)==before
    print('PASS signed B, failed trial, corrupt active slot, unconfirmed trial, recovery and 34 MiB cold remount')

if __name__=='__main__':
    p=ArgumentParser()
    for name in ('source','firmware','vars'):
        p.add_argument(name,type=Path)
    p.add_argument('--staged',type=Path)
    p.add_argument('--qemu',default='qemu-system-x86_64')
    with TemporaryDirectory() as tmp:
        check(p.parse_args(),Path(tmp))
