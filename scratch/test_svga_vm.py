"""Exercise legacy SVGA fill acceleration and the framebuffer fallback."""
from test_uefi_vm import Guest, Popen, PIPE, sleep, Path, argparse
import re

def run(iso,folder,model):
    folder.mkdir(exist_ok=True,parents=True)
    serial=folder/'serial.log'
    serial.write_bytes(b'')
    cmd=['qemu-system-x86_64','-machine','q35','-cpu','max','-m','512M','-nic','none',
         '-qmp','stdio','-monitor','none','-display','none','-serial','file:'+serial.as_posix(),
         '-vga',model,'-cdrom',iso]
    with Popen(cmd,stdin=PIPE,stdout=PIPE) as vm:
        try:
            g=Guest(vm,folder,40)
            if model=='vmware':
                g.until(lambda:'Checking SVGA II' in g.log(),'start SVGA')
                g.capture('initial-mode')
            g.until(lambda:'[Desktop] First frame'  in g.log(),'first frame')
            sleep(.8)
            desktop=g.capture('desktop')
            g.key('f1')
            sleep(.8)
            g.type('gpuinfo\n')
            g.until(lambda:'Rendering:' in g.log(),'GPU statistics')
            sleep(.5)
            print(g.log()[-320:])
            assert desktop[2]!=g.capture('terminal')[2]
            if model=='vmware':
                assert re.search(r'SVGA II 2D fills [1-9]',g.log())
                assert 'FIFO stalled' not in g.log()
            else:
                assert 'software framebuffer' in g.log()
        finally:
            if vm.poll() is None:
                vm.stdin.write(b'{"execute":"quit"}\n')
                vm.stdin.flush()
                vm.wait(timeout=8)

if __name__=='__main__':
    p=argparse.ArgumentParser()
    p.add_argument('iso',type=Path)
    p.add_argument('--out',type=Path,required=True)
    args=p.parse_args()
    for card in ['vmware','std']:
        run(args.iso,args.out/card,card)
    # The clock on the taskbar can differ between boots.
    images=[(args.out/card/'desktop.ppm').read_bytes().split(b'\n',3) for card in ('vmware','std')]
    assert images[0][:3]==images[1][:3]
    width,height=map(int,images[0][1].split())
    top=width*(height-64)*3
    assert images[0][-1][:top]==images[1][-1][:top]
    print("PASS desktop pixel comparison")
