"""Record the desktop flow in QEMU and check saved Notes text via Terminal."""
from argparse import ArgumentParser
from pathlib import Path
from shutil import copyfile
from subprocess import run
import sys
from time import sleep

from PIL import Image
from test_setup_vm import boot, MOUNT


def panel_image(build, folder):
    """Reuse preview objects, substituting only a test EFI display adapter."""
    root = Path(__file__).resolve().parents[1]
    runtime = root.parent / "runtime"
    if not (runtime / "uefi/gui_firmware.h").exists():
        runtime = root.parent / "TEZZC/runtime"
    obj = folder / "panel.obj"
    efi = folder / "panel.efi"
    run(["clang", "--target=x86_64-pc-windows-msvc", "-std=c11", "-O2", "-flto",
         "-ffreestanding", "-mno-stack-arg-probe", "-fno-stack-protector",
         "-fno-unwind-tables", "-I", runtime, "-fno-builtin", "-c",
         root / "scratch/dell_panel_vm.c", "-o", obj], check=True)
    run(["lld-link", "/nodefaultlib", "/subsystem:efi_application", "/entry:tezz_efi_entry",
         "/machine:x64", "/opt:ref", f"/out:{efi}", build / "uefi-core.obj",
         obj, build / "uefi-entry.obj"], check=True)
    run([sys.executable, root / "tools/efi_image.py", efi, build / "tezz-kernal.elf",
         folder / "stick.img"], check=True)


def main():
    parser = ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--vars", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    parser.add_argument("--dell-panel", action="store_true",
                        help="Use the kernel and EFI objects beside the image for a 1366x768 test")
    parser.add_argument("--check-workers", action="store_true")
    args = parser.parse_args()
    folder = args.out.resolve()
    folder.mkdir(parents=True)
    expected = MOUNT
    if args.dell_panel:
        panel_image(args.image.resolve().parent, folder)
        expected = "FB width: 0x0000000000000556  height: 0x0000000000000300"
    else:
        copyfile(args.image, folder / "stick.img")
    with boot(args, folder, [], expected_log=expected) as g:
        def show(name):
            sleep(.6)
            w,h,_=g.capture(name)
            if args.dell_panel:
                assert w >= 1366 and h >= 768
                w, h = 1366, 768
            print(name,w,h,flush=True)
            with Image.open(folder/(name+'.ppm')) as img:
                img.crop((0, 0, w, h)).save(folder/(name+'.png'))
            return w,h
        w,h=show('first')
        g.type('daily notes\nsecond line')
        g.key('ctrl','s')
        show('saved')
        g.key('ctrl','f')
        g.type('daily\n')
        show('found')
        g.key('f1')
        g.type('touch /home/quarterly-report-2026.txt\n')
        g.type('touch /home/wwwwwwwwwwwwwwwwwwwwwwwwwww.tez\n')
        sleep(1.2)
        g.key('alt','d')
        show('desktop')
        # White caption ink must appear on both lines of the long test names.
        with Image.open(folder/'desktop.png') as img:
            for y in (64, 154, 169, 246, 261):
                ink = img.crop((110,y,266,y+13)).convert('L').point(lambda c: 255 if c>225 else 0).getbbox()
                assert ink and 1 < ink[0] < ink[2] < 155, (y, ink)
        g.move_to(w-242,h-36,w,h)
        g.click()
        show('network')
        with Image.open(folder/'network.png') as img:
            assert img.getpixel((w-330,h-390)) == (30,51,79), 'Network pill did not open the popup'
        g.key('esc')
        g.move_to(w-65,h-36,w,h)
        g.click()
        sleep(.5)
        sx = min(w-520,(w-584)//2+112)
        sy = min(h-418,(h-216)//2+42)
        g.move_to(sx+60,sy+115,w,h)
        g.click()
        sleep(.3)
        g.move_to(sx+230,sy+94,w,h)
        g.click()
        show('clock')
        # 12-hour mode pushes the network icon left by 22 pixels. The
        # opaque center should move intact on the very first partial redraw.
        with Image.open(folder/'desktop.png') as old, Image.open(folder/'clock.png') as new:
            a = old.crop((w-293,h-45,w-277,h-29))
            b = new.crop((w-315,h-45,w-299,h-29))
            assert a.tobytes() == b.tobytes(), 'Network icon clipped after clock change'
        g.key('alt','d')
        g.move_to(58,36,w,h)
        g.button(True)
        g.move(330,150)
        g.button(False)
        show('drag')
        g.move_to(40,h-34,w,h)
        g.click()
        show('start')
        g.key('esc')
        g.key('f2')
        show('settings')
        g.key('f3')
        sleep(.5)
        g.key('alt','left')
        show('tile')
        g.key('f5')
        show('browser')
        g.key('f1')
        g.type('cat /home/desktop-note.txt\n')
        show('terminal')
        if args.check_workers:
            assert "Ring 3 preemption and fault isolation passed" in g.log(), "Worker self-test failed"
        print(g.log()[-600:])
        assert 'daily notes\nsecond line' in g.log().replace('\r','')


if __name__ == "__main__":
    main()
