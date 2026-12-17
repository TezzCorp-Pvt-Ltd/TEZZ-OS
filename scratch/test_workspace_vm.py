"""Cold-boot a private USB image. Use an independent FAT16 or FAT32 device for import."""
import argparse
from pathlib import Path
from shutil import copyfile
from struct import pack_into
from subprocess import PIPE, Popen
from tempfile import TemporaryDirectory
from time import sleep

from test_uefi_vm import Guest
from test_tezzfs_vm import MOUNT, guest_command


def verify(args, folder):
    disk = copyfile(args.image, folder / "test.img")
    extra = folder / "extra.img"
    if args.fat32:
        # A partitioned FAT32 volume with a fragmented binary file.
        start = 2048
        sectors = 70000
        fat = bytearray((start+sectors)*512)
        fat[510:512] = b"\x55\xaa"
        pack_into("<B3xII", fat, 450, 12, start, sectors)
        boot = start*512
        pack_into("<HBHBHHBH", fat, boot+11, 512, 1, 32, 1, 0, 0, 248, 0)
        pack_into("<II4xI", fat, boot+32, sectors, 550, 2)
        fat[boot+510:boot+512] = b"\x55\xaa"
        pack_into("<6I",fat,boot+32*512,0xffffff8,0xfffffff,0xfffffff,5,0,0xfffffff)
        root = boot+582*512
        pack_into("<11sB14xHI", fat, root, b"SAMPLE  BIN", 32, 3, 522)
        block = root+512
        content = bytes(range(256))*2
    else:
        fat = bytearray(8192*512)
        pack_into("<HBHBHHBH", fat, 11, 512, 1, 1, 1, 16, 8192, 248, 32)
        fat[510:512] = b"\x55\xaa"
        pack_into("<HHHHH", fat, 512, 0xfff8, 0xffff, 4, 0, 0xffff)
        pack_into("<11sB14xHI", fat, 33*512, b"sample  txt", 32, 2, 522)
        block = 34*512
        content = b"a"*512
    fat[block:block+512] = content
    fat[block+1024:block+1034] = b"last-block"
    extra.write_bytes(fat)
    nvram = copyfile(args.vars, folder / "vars.fd")
    serial = folder / "serial.log"
    serial.write_bytes(b"")
    command = [
        args.qemu, "-machine", "q35", "-cpu", "max", "-m", args.memory,
        "-nic", "none", "-vga", "std", "-display", "none", "-no-reboot",
        "-qmp", "stdio", "-monitor", "none", "-serial", "file:"+serial.as_posix(),
        "-drive", f"if=pflash,format=raw,readonly=on,file={args.firmware.as_posix()}",
        "-drive", f"if=pflash,format=raw,file={nvram.as_posix()}",
        "-device", "qemu-xhci,id=xhci",
        "-drive", f"if=none,format=raw,id=extra,file={extra.as_posix()}",
        "-drive", f"if=none,format=raw,id=stick,file={disk.as_posix()}",
        "-device", "usb-storage,bus=xhci.0,drive=stick,bootindex=1",
    ]
    with Popen(command, stdin=PIPE, stdout=PIPE) as vm:
        try:
            guest = Guest(vm, folder, 90)
            guest.until(lambda: "[Desktop] First frame" in guest.log(), "desktop startup")
            assert MOUNT in guest.log()
            sleep(0.6)
            guest.type("alpha\nbravo")
            guest.key("ctrl", "s")
            sleep(0.4)
            guest.key("f4")
            sleep(0.5)
            w,h,_ = guest.capture()
            def click(x,y):
                guest.move_to((w-660)//2+x, (h-44-420)//2+y, w,h)
                guest.click()
                sleep(0.2)
            click(80,50)
            guest.type("first.txt")
            click(400,128)
            if args.gui:
                click(90,165)
                click(110,128)  # Copy
                click(85,50)
                guest.type("copy.txt")
                click(177,128)  # Paste
                click(90,221)
                click(85,50)
                guest.type("moved.txt")
                click(249,128)  # Rename
                click(90,221)
                click(324,128)  # Open the renamed file in Notes
                guest.key("end")
                guest.type("x")
                guest.key("ctrl","s")
                sleep(0.5)
                guest.key("f2")
                sleep(0.5)
                ox = min(w-520,(w-584)//2+112)
                oy = min(h-394,(h-216)//2+42)
                def setting(x,y):
                    guest.move_to(ox+x,oy+y,w,h)
                    guest.click()
                    sleep(0.4)
                setting(60,155)  # Display
                base = guest.capture()[2][:300]
                for y,percent in [(155,70),(201,40),(112,100)]:
                    setting(220,y)
                    colors = guest.capture()[2][:300]
                    assert max(base)>32
                    assert colors == bytes(c*percent//100 for c in base), (percent,base[:8],colors[:8])
                print("Settings dimming and full brightness restoration passed")
            guest.key("f1")
            sleep(0.4)
            guest_command(guest,"cat /home/first.txt","alpha\nbravo")
            if args.gui:
                guest_command(guest,"cat /home/moved.txt","alphax\nbravo")
                print("Copy, paste, rename, reopen, edit and save passed")
            guest_command(guest,"chmod 400 /home/first.txt","Permissions updated")
            guest_command(guest,"write /home/first.txt bad","failed to write")
            guest_command(guest,"chmod 600 /home/first.txt","Permissions updated")
            guest_command(guest,"usb phone","Connect one unlocked phone")
            guest_command(guest,"super","Elevation disabled")
            guest_command(guest,"write /etc/hostname bad","failed to write")
            guest_command(guest,"cat /etc/hostname","tezzbox")
            guest.call("device_add",driver="usb-storage",drive="extra",bus="xhci.0",id="media")
            guest.until(lambda: guest.log().count("xHCI mass storage attached") >= 2, "extra drive")
            sleep(1.2)
            guest_command(guest,"usb import","Files imported to /home/USB: 1")
            guest_command(guest,"usb import","Files imported to /home/USB: 0")
            guest_command(guest,"sync","TEZZFS /home committed")
            assert content+b"last-block" in disk.read_bytes()
            assert extra.read_bytes()==fat
            print("Multiline Notes, Save as, user permissions and fragmented FAT import passed")
            guest.call("quit")
            vm.wait(timeout=10)
        finally:
            if vm.poll() is None:
                vm.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--firmware", type=Path, required=True)
    parser.add_argument("--vars", type=Path, required=True)
    parser.add_argument("--gui", action="store_true")
    parser.add_argument("--fat32", action="store_true")
    parser.add_argument("--memory", default="512M")
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    with TemporaryDirectory() as tmp:
        verify(parser.parse_args(), Path(tmp))
