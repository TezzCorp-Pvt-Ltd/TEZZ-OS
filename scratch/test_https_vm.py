"""Opt-in live TLS smoke test. Requires working public DNS and Internet access."""

import argparse
from pathlib import Path
from subprocess import PIPE, Popen
from time import sleep

from test_uefi_vm import Guest


def run(args):
    dest = args.out.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    serial = dest / "serial.log"
    serial.write_bytes(b"")
    cmd = [
        args.qemu, "-machine", "q35", "-cpu", "max", "-m", "512M",
        "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
        "-serial", "file:" + serial.as_posix(), "-vga", "std", "-cdrom", str(args.image),
        "-netdev", "user,id=net", "-device", "e1000,netdev=net",
    ]
    process = Popen(cmd, stdin=PIPE, stdout=PIPE)
    try:
        guest = Guest(process, dest, args.timeout)
        guest.until(lambda: "DHCP lease acquired" in guest.log(), "initial DHCP")
        guest.key("f5")
        sleep(0.7)
        for host, expected in [
            ("example.com", "HTTPS response complete"),
            ("wrong.host.badssl.com", "Certificate hostname mismatch"),
            ("expired.badssl.com", "Certificate date invalid"),
            ("self-signed.badssl.com", "Untrusted certificate"),
        ]:
            before = len(guest.log())
            guest.key("ctrl", "l")
            guest.type("https")
            guest.key("shift", "semicolon")
            guest.type("//" + host + "/\n")
            guest.until(lambda: expected in guest.log()[before:], host)
            log = guest.log()[before:]
            assert "HTTP response complete" not in log, log
            if host != "example.com":
                assert "HTTPS response complete" not in log, log
            guest.capture(host)
            print(host, expected)
        guest.call("quit")
        process.wait(timeout=5)
    finally:
        if process.poll() is None:
            process.kill()
            process.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    run(parser.parse_args())
