"""Boot the TEZZOS ISO and exercise its desktop with guest input."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
from queue import Empty, Queue
from shutil import copyfile
from subprocess import PIPE, Popen
from threading import Thread
from time import monotonic, sleep


class Guest:
    def __init__(self, process, directory, timeout):
        self.process = process
        self.directory = directory
        self.serial = directory / "serial.log"
        self.deadline = monotonic() + timeout
        self.responses = Queue()
        Thread(target=self.read_responses, daemon=True).start()
        if "QMP" not in self.receive():
            raise RuntimeError("QEMU did not open QMP")
        self.call("qmp_capabilities")

    def read_responses(self):
        for line in self.process.stdout:
            self.responses.put(json.loads(line))
        self.responses.put(None)

    def receive(self):
        try:
            response = self.responses.get(timeout=max(0.0, self.deadline - monotonic()))
        except Empty as error:
            raise RuntimeError("QEMU response timed out") from error
        if response is None:
            raise RuntimeError("QEMU exited")
        return response

    def call(self, name, /, **arguments):
        message = json.dumps({"execute": name, "arguments": arguments}).encode()
        self.process.stdin.write(message + b"\n")
        self.process.stdin.flush()
        while True:
            response = self.receive()
            if "error" in response:
                raise RuntimeError(f"QEMU {name} failed: {response['error']}")
            if "return" in response:
                return response["return"]

    def until(self, predicate, name):
        while monotonic() < self.deadline and self.process.poll() is None:
            if predicate():
                return
            sleep(0.05)
        raise RuntimeError(f"Missing {name}\n{self.serial.read_text(errors='replace')[-2400:]}")

    def log(self):
        return self.serial.read_text(encoding="utf-8", errors="replace")

    def key(self, *keys):
        self.call("send-key", keys=[{"type": "qcode", "data": key} for key in keys], **{"hold-time": 35})
        sleep(0.09)

    def hold_key(self, key):
        self.call("input-send-event", events=[
            {"type": "key", "data": {"key": {"type": "qcode", "data": key}, "down": True}},
        ])
        sleep(0.1)

    def reconnect(self, device, port):
        kind = device.removeprefix("tezz-")
        previous = self.log()
        self.call("device_del", id=device)
        self.until(lambda: self.log().count("xHCI boot input detached") >
                   previous.count("xHCI boot input detached"), kind + " removal")
        self.call("device_add", driver="usb-kbd" if kind == "keyboard" else "usb-mouse",
                  id=device, bus="xhci.0", port=str(port))
        attached = f"xHCI boot {kind} attached"
        self.until(lambda: self.log().count(attached) > previous.count(attached), kind + " reattachment")

    def type(self, text):
        names = {"\n": "ret", " ": "spc", "/": "slash", ".": "dot", "-": "minus"}
        for character in text:
            self.key(names.get(character, character))

    def capture(self, name="current"):
        path = self.directory / (name + ".ppm")
        self.call("screendump", filename=path.as_posix())
        fmt, geometry, depth, pixels = path.read_bytes().split(b"\n", 3)
        width, height = map(int, geometry.split())
        assert fmt == b"P6" and depth == b"255" and len(pixels) == width * height * 3
        return width, height, pixels

    def move(self, dx, dy):
        self.call("input-send-event", events=[
            {"type": "rel", "data": {"axis": "x", "value": dx}},
            {"type": "rel", "data": {"axis": "y", "value": dy}},
        ])
        sleep(0.09)

    def move_to(self, x, y, width, height):
        for _ in range(max(width, height) // 180 + 1):
            self.move(-180, -180)
        while x or y:
            dx, dy = min(x, 180), min(y, 180)
            self.move(dx, dy)
            x -= dx
            y -= dy

    def button(self, down):
        self.call("input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": down}},
        ])
        sleep(0.10)

    def click(self):
        self.button(True)
        self.button(False)


def region(frame, x, y, width, height):
    stride = frame[0] * 3
    return b"".join(frame[2][row * stride + x * 3:row * stride + (x + width) * 3]
                    for row in range(y, y + height))


def verify(guest, usb, empty_usb, loader):
    guest.until(lambda: "[Desktop] First frame" in guest.log(), "GUI boot")
    assert "[TEZZ KERNAL] Boot sequence started" in guest.log()
    assert f"[Boot] {loader}" in guest.log(), guest.log()
    assert "PIT timer delivery verified" in guest.log(), "TEZZOS did not receive a hardware timer IRQ"
    if usb:
        if empty_usb:
            assert "xHCI boot keyboard attached" not in guest.log(), guest.log()
            guest.call("device_add", driver="usb-kbd", id="tezz-keyboard", bus="xhci.0", port="1")
            guest.call("device_add", driver="usb-mouse", id="tezz-mouse", bus="xhci.0", port="2")
            guest.until(lambda: "xHCI boot mouse attached" in guest.log(), "mouse on initially empty controller")
        assert "xHCI boot keyboard attached" in guest.log(), guest.log()
        assert "xHCI boot mouse attached" in guest.log(), guest.log()
    width, height, _ = guest.capture()
    panel_width = min(width - 24, 560)
    left = (width - panel_width) // 2 + 16
    top = (height - 216) // 2
    content = panel_width - 32
    half = (content - 10) // 2
    status_area = (left, top + 184, 70, 20)
    def timer_painted():
        band = region(guest.capture(), *status_area)
        return any(band[i:i+3] == bytes.fromhex("8ce6cd") for i in range(0, len(band), 3))
    guest.until(timer_painted, "scheduled ready color in the desktop")
    initial = guest.capture("desktop-ready")
    assert region(initial,52,height-39,24,1) == bytes.fromhex("63caff")*24, "active tab border"
    assert region(initial,width-84,height-39,30,1) == bytes.fromhex("426689")*30, "clock border"
    field = (left + 10, top + 86, 120, 32)
    if usb:
        guest.hold_key("shift")
        guest.reconnect("tezz-keyboard", 1)
        guest.reconnect("tezz-keyboard", 1)
    guest.type("tezz42x")
    guest.key("backspace")
    typed = guest.capture("desktop-note")
    assert region(typed, *field) != region(initial, *field), "Typed text did not change the editor"
    notes_width = min(width, 584)
    notes_right = (width + notes_width) // 2
    notes_bottom = top + 216
    inside_extension = (left + 70, notes_bottom + 12, 12, 4)
    guest.move_to(notes_right - 8, notes_bottom - 7, width, height)
    guest.button(True)
    guest.move(64, 28)
    outline = (left + 70, notes_bottom + 26, 12, 2)
    guest.until(lambda: region(guest.capture(), *outline) == bytes.fromhex("97e7d2") * 24, "resize outline")
    assert region(guest.capture(), *inside_extension) == region(typed, *inside_extension), "Resize allocated a surface before release"
    guest.key("esc")
    guest.button(False)
    guest.until(lambda: region(guest.capture(), *outline) == region(typed, *outline), "resize cancellation")
    guest.move(-64, -28)
    guest.button(True)
    guest.move(64, 28)
    guest.button(False)
    guest.until(lambda: region(guest.capture(), *inside_extension) == bytes.fromhex("172635") * 48, "new Notes bounds")
    assert region(guest.capture("desktop-resized"), *field) != region(initial, *field), "Resize returned to an empty editor"
    guest.button(True)
    guest.move(-64, -28)
    guest.button(False)
    guest.until(lambda: region(guest.capture(), *inside_extension) == region(typed, *inside_extension), "restored Notes bounds")
    guest.key("alt", "f10")
    guest.until(lambda: region(guest.capture(), 0, 0, 4, 4) == bytes.fromhex("263f62") * 16, "maximized Notes title bar")
    maximized = (28 + 10, 28 + 86, 120, 32)
    assert bytes.fromhex("eaf3fc") in region(guest.capture("desktop-maximized"), *maximized), "Maximize lost editor text"
    guest.key("alt", "f9")
    guest.until(lambda: region(guest.capture(), 0, 0, 4, 4) == region(initial, 0, 0, 4, 4), "minimized Notes")
    guest.key("f2")
    guest.key("alt", "f9")
    task_mark = (60, height - 33, 14, 2)
    guest.until(lambda: region(guest.capture(), *task_mark) == bytes.fromhex("182a40") * 28, "both views minimized")
    guest.move_to(90, height - 15, width, height)
    guest.click()
    guest.until(lambda: region(guest.capture(), 0, 0, 4, 4) == bytes.fromhex("263f62") * 16, "taskbar restores maximized Notes")
    guest.key("alt", "f10")
    guest.until(lambda: region(guest.capture(), 0, 0, 4, 4) == region(initial, 0, 0, 4, 4), "restore previous Notes bounds")
    typed = guest.capture("desktop-restored-size")
    view_left = (width - min(width, 584)) // 2
    system_x = min(width - min(width, 520), view_left + 112)
    system_y = min(max(28, height - 394), top + 42)
    sample = (system_x + 3, system_y + 4, 8, 6)
    system_color = bytes.fromhex("1b2d3f") * 48
    guest.key("f2")
    guest.until(lambda: region(guest.capture(), *sample) == system_color, "System overlaps Notes")
    guest.type("ignored")
    guest.key("alt", "tab")
    guest.until(lambda: region(guest.capture(), *sample) == region(typed, *sample), "Alt+Tab raises Notes")
    assert region(guest.capture(), *field) == region(typed, *field), "Keyboard input leaked to the background editor"
    guest.move_to(210, height - 15, width, height)
    guest.click()
    guest.until(lambda: region(guest.capture(), *sample) == system_color, "taskbar raises System")
    guest.move_to(system_x + 50, system_y - 14, width, height)
    if usb:
        guest.button(True)
        guest.reconnect("tezz-mouse", 2)
        guest.move(10, 0)
        assert region(guest.capture(), *sample) == system_color, "Detached mouse left a captured drag"
        guest.move(-10, 0)
    guest.button(True)
    guest.move(100, -60)
    guest.button(False)
    moved = (sample[0] + 100, sample[1] - 60, sample[2], sample[3])
    guest.until(lambda: region(guest.capture(), *moved) == system_color, "title-bar drag follows the pointer")
    assert region(guest.capture("desktop-overlap"), *sample) == region(typed, *sample), "Old window area was not recomposited"
    guest.button(True)
    guest.move(-90, 70)
    guest.key("esc")
    guest.button(False)
    guest.until(lambda: region(guest.capture(), *moved) == system_color, "Escape restores the in-progress drag")
    guest.key("esc")
    guest.until(lambda: region(guest.capture(), *moved) == region(typed, *moved), "close reveals Notes")
    guest.move_to(left + half // 2, top + 156, width, height)
    before_save = guest.capture()
    guest.click()
    guest.until(lambda: region(guest.capture(), *status_area) != region(before_save, *status_area), "mouse save")
    saved = guest.capture("desktop-saved")
    guest.move(half + 10 if half + 10 < 180 else 180, 0)
    if half + 10 >= 180:
        guest.move(half + 10 - 180, 0)
    guest.click()
    guest.until(lambda: region(guest.capture(), *field) != region(saved, *field), "mouse opens Terminal")
    guest.type("cat /home/desktop-note.txt\n")
    guest.until(lambda: "\ntezz42\n" in guest.log().replace("\r", ""), "saved VFS note")
    guest.type("desktop\n")
    guest.until(lambda: region(guest.capture(), *field) == region(saved, *field), "return to Notes")
    guest.capture("desktop-reopened")
    guest.key("f1")
    guest.type("cd /home\n")
    guest.until(lambda: "tezz:/home$" in guest.log(), "changed prompt")
    prompts = guest.log().count("tezz:/home$")
    guest.type("clear\n")
    guest.until(lambda: guest.log().count("tezz:/home$") > prompts, "clear prompt")
    cleared = guest.capture("terminal-clear")
    assert guest.log().count("tezz:/home$") == prompts + 1, "duplicate prompt"
    guest.type("clear\n")
    guest.until(lambda: guest.log().count("tezz:/home$") > prompts + 1, "second clear")
    assert guest.log().count("tezz:/home$") == prompts + 2
    content = (0, 0, width, height - 44)
    def wait_frame(frame, area, label):
        expected = region(frame, *area)
        guest.until(lambda: region(guest.capture(), *area) == expected, label)
    wait_frame(cleared, content, "clear restores the same frame")
    # Detect two phases without assuming the guest clock runs at host speed.
    baseline = region(cleared, *content)
    alternate = baseline
    def changed_frame():
        nonlocal alternate
        alternate = region(guest.capture("terminal-blink"), *content)
        return alternate != baseline
    guest.until(changed_frame, "idle Terminal caret toggles")
    changed = [i//3 for i, (a,b) in enumerate(zip(baseline, alternate)) if a != b]
    assert changed, "no visible blink"
    x, y = changed[0] % width, changed[0] // width
    scale = 2 if len(set(changed)) == 96 else 1
    assert set(changed) == {(y+j)*width + x+i for j in range(3*scale) for i in range(8*scale)}, "blink damaged neighboring pixels"
    wait_frame(cleared, content, "idle caret returns")
    guest.type("g")
    moved_caret = (x+8*scale, y, 8*scale, 3*scale)
    guest.until(lambda: region(guest.capture(), *moved_caret) != region(cleared, *moved_caret),
                "caret follows typed glyph on padded row")
    guest.key("backspace")
    wait_frame(cleared, content, "backspace restores caret and descender")
    assert "Returned to shell" not in guest.log() and "Session failed" not in guest.log()
    guest.type("echo desktop-ok\n")
    guest.until(lambda: "\ndesktop-ok\n" in guest.log().replace("\r", ""), "responsive restored shell")
    guest.capture("shell-restored")
    guest.type("help\n")
    guest.until(lambda: "Ctrl+D" in guest.log(), "terminal history")
    sleep(0.4)
    live = guest.capture("live")
    text_rect = (width//2 - 240, height//2 - 140, 480, 280)
    def wheel(button):
        guest.call("input-send-event", events=[
            {"type": "btn", "data": {"button": button, "down": pressed}}
            for pressed in (True, False)])
        sleep(0.65)
    if not usb:
        wheel("wheel-up")
        assert region(guest.capture("scroll-up"), *text_rect) != region(live, *text_rect), "PS/2 wheel up"
        wheel("wheel-down")
        wait_frame(live, text_rect, "PS/2 wheel return")
        guest.capture("scroll-down")
    guest.key("pgup")
    sleep(0.25)
    assert region(guest.capture(), *text_rect) != region(live, *text_rect), "Page Up"
    guest.key("pgdn")
    sleep(0.25)
    wait_frame(live, text_rect, "Page Down")
    guest.type("version\n")
    guest.until(lambda: "TezzNative v1.0.0" in guest.log(), "current compiler version")
    guest.until(lambda: "Kernel       : TEZZ KERNAL v0.1.32" in guest.log(), "kernel name")
    guest.type("cat /boot/kernel.info\n")
    guest.until(lambda: "Image        : /boot/tezz-kernal.elf" in guest.log(), "kernel image path")
    guest.until(lambda: f"Bootloader   : {loader}" in guest.log(), "boot metadata")
    guest.type("cat /etc/os-release\n")
    guest.until(lambda: 'NAME="TEZZOS"' in guest.log(), "TEZZOS name")
    guest.type("gpuinfo\n")
    guest.until(lambda: f"{width}x{height} at 32 bpp" in guest.log(), "reported framebuffer geometry")
    before = len(guest.log())
    guest.type("tezz install example\n")
    guest.until(lambda: "Expected a .tez bundle" in guest.log()[before:], "reject non-bundle install")


def verify_recovery(guest, choice, usb):
    guest.until(lambda: "Choose a startup mode" in guest.log(), "menu")
    guest.capture("menu")
    guest.key(str(choice))
    if choice in (3, 4):
        guest.until(lambda: "Recovery Terminal ready" in guest.log(), "recovery terminal")
        sleep(0.4)
        guest.type("version\n")
        guest.until(lambda: "TEZZOS version 0.1.32" in guest.log(), "version")
        before = guest.capture("shell")
        if choice == 4:
            assert "Minimal keyboard recovery" in guest.log() and "[USB]" not in guest.log()
            return ["minimal terminal", "keyboard version command"]
        w, h = before[:2]
        guest.move(64, 48)
        guest.until(lambda: region(guest.capture(), w//2+64, h//2+48, 12, 16) !=
                    region(before, w//2+64, h//2+48, 12, 16), "shell pointer movement")
        guest.type("desktop\n")
    guest.until(lambda: "[Desktop] First frame" in guest.log(), "safe desktop")
    if choice == 5:
        assert "Laptop desktop, USB takeover skipped" in guest.log() and "[USB]" not in guest.log()
        assert "PIT timer delivery verified" in guest.log()
    else:
        assert "Recovery input ready" in guest.log() and "mass storage attached" not in guest.log()
    assert "DHCP lease" not in guest.log() and "Mounted persistent" not in guest.log()
    if usb:
        assert "xHCI boot mouse attached" in guest.log()
        guest.reconnect("tezz-mouse", 2)
    else:
        assert "PS/2 pointer ready" in guest.log()
    w, h, _ = guest.capture("recovery")
    guest.move_to(22, h-22, w, h)
    before = region(guest.capture(), 24, h-200, 120, 96)
    guest.click()
    guest.until(lambda: region(guest.capture(), 24, h-200, 120, 96) != before, "Start click")
    guest.click()
    guest.until(lambda: region(guest.capture(), 24, h-200, 120, 96) == before, "Start dismissal")
    guest.key("f1")
    sleep(0.5)
    guest.type("gpuinfo\n")
    guest.until(lambda: "Rendering:" in guest.log(), "F1 Terminal and gpuinfo")
    guest.capture("running")
    return (["recovery terminal pointer", "version", "desktop"] if choice == 3 else []) + [
        "laptop desktop" if choice == 5 else "safe desktop", "no storage attachment", "Start click", "F1 Terminal", "gpuinfo"
    ] + (["xHCI mouse reconnect"] if usb else [])


def main():
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument("image", type=Path)
    args.add_argument("--out", type=Path, required=True)
    args.add_argument("--qemu", default="qemu-system-x86_64")
    args.add_argument("--panel-1366", action="store_true",
                      help="Offer a 1366x768 GOP mode and check the selected framebuffer against scanout")
    args.add_argument("--firmware", type=Path)
    args.add_argument("--vars", type=Path)
    args.add_argument("--recovery", type=int, choices=(2, 3, 4, 5), help="Test a UEFI recovery menu choice")
    args.add_argument("--intel-usb", action="store_true", help="Add an Intel USB controller to exercise mixed controller discovery")
    args.add_argument("--secure-boot", action="store_true", help="Run with OVMF SMM Secure Boot and enrolled UEFI variables")
    args.add_argument("--expect-secure-rejection", choices=("firmware", "external-kernel"))
    args.add_argument("--ethernet", action="store_true", help="Exercise 82540EM DHCP and link recovery")
    args.add_argument("--menu-restart", action="store_true", help="Check the two-click restart command")
    args.add_argument("--inventory", action="store_true", help="Report an unbound 82574L without enabling its driver")
    args.add_argument("--restart", action="store_true", help="Require a second guest desktop after reboot")
    args.add_argument("--storage", type=Path, help="Attach a writable raw SATA TEZZFS image")
    media = args.add_mutually_exclusive_group()
    media.add_argument("--disk", action="store_true")
    media.add_argument("--usb-storage", action="store_true",
                       help="Boot the raw hybrid image from a virtual xHCI USB stick")
    args.add_argument("--usb", action="store_true", help="Disable PS/2 and use an xHCI keyboard and mouse")
    args.add_argument("--empty-usb", action="store_true", help="Attach the xHCI devices after the shell starts")
    args.add_argument("--expect-uefi-error", choices=("invalid-kernel", "missing-kernel"))
    args.add_argument("--timeout", type=float, default=85)
    settings = args.parse_args()
    if settings.recovery and (not settings.firmware or settings.empty_usb or settings.storage or
                              settings.ethernet or settings.inventory or settings.restart or settings.menu_restart or
                              settings.expect_uefi_error or settings.secure_boot or (settings.usb and settings.recovery in (4, 5))):
        args.error("--recovery requires UEFI, ordinary input and no normal-mode tests")
    if bool(settings.firmware) != bool(settings.vars):
        args.error("--firmware and --vars are required together")
    if settings.secure_boot and not settings.firmware:
        args.error("--secure-boot requires UEFI firmware")
    if settings.expect_secure_rejection and not settings.secure_boot:
        args.error("--expect-secure-rejection requires --secure-boot")
    if settings.empty_usb and not settings.usb:
        args.error("--empty-usb requires --usb")
    if settings.expect_uefi_error and not settings.firmware:
        args.error("--expect-uefi-error requires UEFI firmware")
    image = settings.image.resolve(strict=True)
    destination = settings.out.resolve()
    destination.mkdir(parents=True, exist_ok=True)
    serial = destination / "serial.log"
    serial.write_bytes(b"")
    machine = "q35" + (",i8042=off" if settings.usb else "") + (",smm=on" if settings.secure_boot else "")
    command = [
        settings.qemu, "-machine", machine, "-cpu", "qemu64", "-m", "512M",
        "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
        "-serial", "file:" + serial.as_posix(), "-vga", "std",
    ]
    if settings.panel_1366:
        if not settings.firmware:
            args.error("--panel-1366 requires UEFI firmware")
        command[-1] = "none"
        command += ["-device", "VGA,xres=1366,yres=768"]
    if settings.restart or settings.menu_restart:
        command.remove("-no-reboot")
    if settings.inventory:
        if settings.ethernet or settings.secure_boot:
            args.error("--inventory requires a single unbound adapter")
        command += ["-netdev","user,id=net0,restrict=on","-device","e1000e,netdev=net0"]
    if settings.ethernet:
        if settings.secure_boot:
            args.error("Secure Boot test runs offline")
        command += ["-netdev", "user,id=switch0,restrict=on", "-device", "e1000,netdev=switch0,id=wired"]
    if settings.intel_usb:
        command += ["-device", "ich9-usb-ehci1"]
    if settings.usb or settings.usb_storage:
        command += ["-device", "qemu-xhci,id=xhci"]
        if settings.usb and not settings.empty_usb:
            command += ["-device", "usb-kbd,bus=xhci.0,port=1,id=tezz-keyboard",
                        "-device", "usb-mouse,bus=xhci.0,port=2,id=tezz-mouse"]
    if settings.firmware:
        nvram = destination / "vars.fd"
        copyfile(settings.vars, nvram)
        command += ["-drive", f"if=pflash,format=raw,readonly=on,file={settings.firmware.resolve().as_posix()}",
                    "-drive", f"if=pflash,format=raw,file={nvram.as_posix()}"]
    if settings.secure_boot:
        command += ["-global", "driver=cfi.pflash01,property=secure,value=on", "-nic", "none"]
    if settings.storage:
        volume = settings.storage.resolve(strict=True).as_posix()
        command += ["-drive", f"if=none,format=raw,cache=writeback,id=tezzfs,file={volume}",
                    "-device", "ide-hd,bus=ide.4,drive=tezzfs"]
    if settings.usb_storage:
        # Reserve ports 1 and 2 for the hotplugged keyboard and mouse.
        command += ["-drive", f"if=none,format=raw,snapshot=on,id=usbstick,file={image.as_posix()}",
                    "-device", "usb-storage,bus=xhci.0,port=3,drive=usbstick,bootindex=1"]
    elif settings.disk:
        command += ["-drive", f"format=raw,snapshot=on,file={image.as_posix()}", "-boot", "c"]
    else:
        command += ["-cdrom", image.as_posix(), "-boot", "d"]
    loader = "TEZZOS UEFI loader" if settings.firmware else "TEZZOS BIOS loader"
    with (destination / "qemu.log").open("wb") as log:
        with Popen(command, stdin=PIPE, stdout=PIPE, stderr=log) as process:
            try:
                guest = Guest(process, destination, settings.timeout)
                if settings.recovery:
                    checks = verify_recovery(guest, settings.recovery, settings.usb)
                elif settings.expect_secure_rejection:
                    rejection = {
                        "firmware": ("Security Violation", "rejected probably by Secure Boot"),
                        "external-kernel": ("Secure Boot requires a signed loader with an embedded kernel",),
                    }[settings.expect_secure_rejection]
                    guest.until(lambda: any(message in guest.log() for message in rejection), "/".join(rejection))
                    assert "[TEZZ KERNAL]" not in guest.log(), guest.log()
                elif settings.expect_uefi_error:
                    expected = {
                        "invalid-kernel": "TEZZOS: invalid x64 kernel ELF",
                        "missing-kernel": "TEZZOS: could not read KERNAL.ELF",
                    }[settings.expect_uefi_error]
                    guest.until(lambda: expected in guest.log(), expected)
                    assert "[TEZZ KERNAL]" not in guest.log(), guest.log()
                else:
                    if settings.secure_boot:
                        guest.until(lambda: "UEFI Secure Boot active" in guest.log(), "active Secure Boot")
                    if settings.storage:
                        guest.until(lambda: "[TEZZFS] Mounted persistent /home" in guest.log(), "TEZZFS mount")
                    if settings.panel_1366:
                        guest.until(lambda: "[Desktop] First frame" in guest.log(), "panel boot")
                        w, h, _ = guest.capture("panel")
                        geometry = f"FB width: 0x{w:016X}  height: 0x{h:016X}"
                        assert geometry in guest.log(), f"scanout and GOP disagree, expected {geometry}"
                    verify(guest, settings.usb, settings.empty_usb, loader)
                    if settings.ethernet:
                        guest.until(lambda: "DHCP lease acquired" in guest.log(), "DHCP")
                        guest.type("wifi prepare\n")
                        guest.until(lambda: "Request unavailable in the current wireless state." in guest.log(),
                                    "prepare without wireless hardware")
                        guest.type("wifi check\n")
                        guest.until(lambda: "Read-only check." in guest.log(), "radio check without an adapter")
                        guest.key("f6")
                        sleep(0.25)
                        initial = guest.capture("network-panel")
                        w, h, _ = initial
                        guest.key("ret")
                        sleep(0.25)
                        detail = guest.capture("wireless-details")
                        panel = (w-340, h-328, 320, 92)
                        assert region(initial,*panel) != region(detail,*panel), "Wi-Fi details did not open"
                        wired = (w-340,h-228,320,124)
                        assert region(initial,*wired) == region(detail,*wired), "Wi-Fi toggled Ethernet"
                        guest.key("tab")
                        guest.key("ret")
                        guest.key("esc")
                        guest.type("net\n")
                        guest.until(lambda: "Ethernet disabled" in guest.log(), "explicit Ethernet disable")
                        leases = guest.log().count("DHCP lease acquired")
                        guest.key("f6")
                        guest.move_to(w-120, h-300, w, h)
                        sleep(0.25)
                        off = guest.capture("ethernet-off")
                        guest.click()
                        sleep(0.25)
                        clicked = guest.capture("wifi-click")
                        assert region(off,*panel) != region(clicked,*panel), "mouse did not open radio details"
                        assert region(off,*wired) == region(clicked,*wired), "Wi-Fi click enabled Ethernet"
                        heartbeat = (w-181,h-25,6,6)
                        guest.until(lambda: region(guest.capture(),*heartbeat) != region(clicked,*heartbeat),
                                    "activity indicator after Wi-Fi click")
                        assert guest.log().count("DHCP lease acquired") == leases
                        guest.key("down")
                        guest.key("ret")
                        guest.key("esc")
                        guest.until(lambda: guest.log().count("DHCP lease acquired") > leases, "explicit reconnect")
                        guest.type("net\n")
                        guest.until(lambda: "IPv4      10.0.2.15" in guest.log(), "assigned address")
                        guest.type("net off\n")
                        guest.until(lambda: "Network stop requested." in guest.log(), "Terminal disconnect")
                        disabled = guest.log().count("Ethernet disabled")
                        guest.type("net\n")
                        guest.until(lambda: guest.log().count("Ethernet disabled") > disabled, "wired stop")
                        leases = guest.log().count("DHCP lease acquired")
                        guest.type("net connect\n")
                        guest.until(lambda: guest.log().count("DHCP lease acquired") > leases, "Terminal DHCP")
                        guest.type("net connect\n")
                        guest.type("net\n")
                        assert guest.log().count("DHCP lease acquired") == leases + 1, "duplicate DHCP restart"
                        guest.call("set_link", name="wired", up=False)
                        sleep(0.5)
                        leases = guest.log().count("DHCP lease acquired")
                        guest.call("set_link", name="wired", up=True)
                        guest.until(lambda: guest.log().count("DHCP lease acquired") > leases, "DHCP reconnect")
                    if settings.inventory:
                        guest.type("net\n")
                        guest.until(lambda: "0x8086:0x10D3" in guest.log(), "PCI controller IDs")
                        guest.capture("network-inventory")
                    if settings.menu_restart:
                        w, h, _ = guest.capture()
                        guest.move_to(24, h - 22, w, h)
                        guest.click()
                        guest.capture("start-menu")
                        guest.move(30, -48)
                        guest.click()
                        guest.capture("restart-confirmation")
                        assert "[Power] Restart requested" not in guest.log()
                        guest.click()
                    elif settings.restart:
                        guest.type("reboot\n")
                    if settings.restart or settings.menu_restart:
                        guest.until(lambda: "[Power] Restart requested" in guest.log(), "guest reset")
                        guest.until(lambda: guest.log().count("[Desktop] First frame") == 2, "second desktop")
                        guest.capture("rebooted")
            finally:
                if process.poll() is None:
                    process.terminate()
                    process.wait(timeout=10)
                try:
                    process.stdin.close()
                except OSError:
                    pass
    if settings.recovery:
        print(json.dumps({"status": "pass", "choice": settings.recovery, "checks": checks,
                          "input": "xhci-hid" if settings.usb else "i8042",
                          "image_sha256": sha256(image.read_bytes()).hexdigest()}, indent=2))
        return
    if settings.expect_uefi_error or settings.expect_secure_rejection:
        print(json.dumps({"status": "pass", "rejected": settings.expect_uefi_error or settings.expect_secure_rejection,
                          "image_sha256": sha256(image.read_bytes()).hexdigest()}))
        return
    print(json.dumps({"status": "pass", "image_sha256": sha256(image.read_bytes()).hexdigest(),
                      "firmware": "uefi" if settings.firmware else "bios",
                      "loader": loader,
                      "intel_usb": settings.intel_usb,
                      "secure_boot": settings.secure_boot,
                      "requested_panel": "1366x768" if settings.panel_1366 else "default",
                      "persistent_storage": "[TEZZFS] Mounted persistent /home" in guest.log(),
                      "input": "xhci-hid" if settings.usb else "i8042",
                      "media": "usb-storage" if settings.usb_storage else "disk" if settings.disk else "cdrom",
                      "checks": ["console", "framebuffer", "timer", "typing", "backspace", "mouse",
                                 "overlap", "focus isolation", "Alt+Tab", "taskbar", "window drag, cancellation and close",
                                 "resize outline, cancellation, and preserved text",
                                 "minimize, maximize, taskbar restore, and preserved editor contents",
                                 "VFS save and read", "F1 Terminal", "caret blink and movement", "repeated clear", "desktop return",
                                 "SDK and framebuffer reporting", "TEZZ KERNAL name and image path", "package failure status"] +
                                (["keyboard scroll"] if settings.usb else ["keyboard and PS/2 wheel scroll"]) +
                                (["Wi-Fi details preserve Ethernet", "heartbeat after Wi-Fi click with Ethernet off", "radio check without hardware", "Ethernet toggle", "Terminal connect and stop", "DHCP reconnect"] if settings.ethernet else []) +
                                (["unbound Ethernet PCI IDs"] if settings.inventory else []) +
                                (["Start menu restart confirmation"] if settings.menu_restart else []) +
                                (["guest reboot to desktop"] if settings.restart or settings.menu_restart else []) +
                                (["xHCI keyboard and mouse hotplug with held input"] if settings.usb else []) +
                                (["initially empty xHCI controller"] if settings.empty_usb else [])}, indent=2))


if __name__ == "__main__":
    main()
