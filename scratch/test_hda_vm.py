"""Check Intel HDA PCM output, including frequency, without host speakers."""
from test_uefi_vm import Guest, Popen, PIPE, sleep, Path, argparse
from array import array
import wave
import struct
import io

def audio_disk(path):
    buf=io.BytesIO()
    with wave.open(buf,'wb') as f:
        f.setparams((1,2,24000,0,'NONE',''))
        f.writeframes(struct.pack('<24h',*([-4000]*12+[4000]*12))*7000)
    data=buf.getvalue()
    disk=bytearray(16384*512)
    struct.pack_into('<HBHBHHBH',disk,11,512,1,1,1,16,16384,248,64)
    disk[510:512]=bytes([85,170])
    struct.pack_into('<HH',disk,512,65528,65535)
    last=1+(len(data)+511)//512
    for c in range(2,last+1):
        struct.pack_into('<H',disk,512+2*c,c+1 if c<last else 65535)
    root=65*512
    disk[root:root+11]=b'tone    wav'
    struct.pack_into('<HI',disk,root+26,2,len(data))
    disk[root+512:root+512+len(data)]=data
    path.write_bytes(disk)


def run(iso,folder):
    folder.mkdir(exist_ok=True,parents=True)
    serial=folder/'serial.log'
    serial.write_bytes(b'')
    wav=folder/'audio.wav'
    media=folder/'mix.img'
    audio_disk(media)
    cmd=['qemu-system-x86_64','-machine','q35','-cpu','max','-m','512M','-nic','none',
         '-qmp','stdio','-monitor','none','-display','none','-serial','file:'+serial.as_posix(),
         '-vga','std','-cdrom',iso,'-audiodev','wav,id=snd,out.frequency=48000,path='+wav.as_posix(),
         '-device','qemu-xhci,id=xhci','-drive','file='+media.as_posix()+',format=raw,if=none,id=wavdisk',
         '-device','intel-hda' ,'-device','hda-output,audiodev=snd']
    with Popen(cmd,stdin=PIPE,stdout=PIPE) as vm:
        try:
            g=Guest(vm,folder,70)
            g.until(lambda:'[Desktop] First frame' in g.log(),'first frame')
            sleep(.8)
            g.call('device_add',driver='usb-storage',drive='wavdisk',bus='xhci.0',port='1')
            sleep(2)
            g.key('f1')
            sleep(.8)
            g.type('sound test\n')
            sleep(2)
            g.type('usb import\n')
            sleep(2)
            g.type('sound play /home/')
            for key in 'usb': g.key('shift',key)
            g.type('/tone.wav\n')
            sleep(8)
            print(g.log()[-550:])
            assert 'Playing WAV' in g.log()
            assert 'HDA stereo DMA completed' in g.log()
        finally:
            if vm.poll() is None:
                vm.stdin.write(b'{"execute":"quit"}\n')
                vm.stdin.flush()
                vm.wait(timeout=8)
    with wave.open(str(wav),'rb') as f:
        assert f.getnchannels()==2 and f.getsampwidth()==2 and f.getframerate()==48000
        samples=array('h',f.readframes(f.getnframes()))
    left=samples[::2]
    assert left==samples[1::2] and max(left)>100 and min(left)<-100
    crossings=[i for i in range(1,len(left)) if left[i-1]<0<=left[i]]
    assert sum(y-x==64 for x,y in zip(crossings,crossings[1:]))>120,len(crossings)
    cycles=sum(y-x==48 for x,y in zip(crossings,crossings[1:]))
    assert 6100<cycles<7100, cycles
    print('PASS stereo 750 Hz tone and 7 s resampled 1 kHz file, cycles',cycles)

if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('iso',type=Path)
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    run(args.iso,args.out)
