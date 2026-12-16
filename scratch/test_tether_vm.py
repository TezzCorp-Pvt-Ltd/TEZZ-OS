"""Check xHCI RNDIS attach, address renewal and browsing with QEMU usb-net."""

import argparse
from hashlib import sha256
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import json
from pathlib import Path
from subprocess import PIPE, Popen
from threading import Event, Thread
from time import sleep

from test_uefi_vm import Guest


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path != "/tezz":
            self.send_error(404)
            return
        body = b" " * 80000 + b"<p>USB tether test</p>" * 125
        self.send_response(200)
        self.send_header("Content-Type", "text/html")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)
        self.server.served.set()


def run(args, server):
    dest = args.out.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    serial = dest / "serial.log"
    serial.write_bytes(b"")
    cmd = [
        args.qemu, "-machine", "q35", "-cpu", "qemu64", "-m", "512M",
        "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
        "-serial", "file:" + serial.as_posix(), "-vga", "std", "-cdrom", str(args.image),
        "-device", "qemu-xhci,id=xhci", "-device", "usb-mouse,bus=xhci.0,port=2",
        "-netdev", "user,id=phone_net",
    ]
    if args.ethernet:
        cmd += ["-netdev", "user,id=wired,net=10.0.3.0/24,restrict=on",
                "-device", "e1000,id=card,netdev=wired,mac=52:54:00:13:35:56"]
    else:
        cmd += ["-device", "usb-net,id=phone,bus=xhci.0,port=1,netdev=phone_net,mac=52:54:00:12:34:56"]
    process = Popen(cmd, stdin=PIPE, stdout=PIPE)
    try:
        guest = Guest(process, dest, args.timeout)

        def check_network(address, adapter):
            before = len(guest.log())
            guest.type("net\n")
            guest.until(lambda: address in guest.log()[before:], address)
            assert adapter in guest.log()[before:], guest.log()[-600:]

        def attach(identifier):
            guest.call("device_add", driver="usb-net", id=identifier, bus="xhci.0", port="1",
                       netdev="phone_net", mac="52:54:00:12:34:57")

        guest.until(lambda: "First frame" in guest.log(), "desktop")
        guest.until(lambda: "DHCP lease acquired" in guest.log(), "initial DHCP")
        guest.key("f1")
        if args.ethernet:
            check_network("10.0.3.15", "82540EM")
            guest.type("net tether\n")
            guest.until(lambda: "No RNDIS or NCM interface" in guest.log(), "missing phone")
            check_network("10.0.3.15", "82540EM")
            attach("phone")
        else:
            check_network("10.0.2.15", "RNDIS")
            guest.call("device_del", id="phone")
            guest.until(lambda: "RNDIS tether detached" in guest.log(), "USB removal")
            # Recreate an Android mode switch while the OS has no active
            # NIC. Exercise cancellation before waiting for a fresh identity.
            guest.type("net off\n")
            guest.until(lambda: "Network stop requested" in guest.log(), "stop before switch")
            for attempt in range(2):
                before = len(guest.log())
                guest.type("net tether\n")
                guest.type("net\n")
                guest.until(lambda: "Waiting for Android USB networking" in guest.log()[before:], "USB wait")
                if not attempt:
                    guest.type("net off\n")
                    guest.until(lambda: guest.log().count("Network stop requested") >= 2, "cancel wait")
                    before = len(guest.log())
                    guest.type("net\n")
                    guest.until(lambda: "Ethernet disabled" in guest.log()[before:], "offline after cancellation")
                    assert "Waiting for Android USB networking" not in guest.log()[before:]
            sleep(0.5)
            attach("replacement")
        guest.until(lambda: guest.log().count("DHCP lease acquired") >= 2, "new MAC lease")
        check_network("10.0.2.15" if args.ethernet else "10.0.2.16", "RNDIS")
        guest.type("net off\n")
        guest.until(lambda: "Network stop requested" in guest.log(), "stop USB")
        guest.type("net\n")
        guest.until(lambda: "USB phone ready" in guest.log(), "USB available")
        leases = guest.log().count("DHCP lease acquired")
        guest.type("net tether\n")
        guest.until(lambda: guest.log().count("DHCP lease acquired") > leases, "manual tether")
        check_network("10.0.2.15" if args.ethernet else "10.0.2.16", "RNDIS")
        guest.type("usb\n")
        guest.until(lambda: "Timeouts: 0" in guest.log(), "no USB timeouts")
        guest.key("f5")
        sleep(0.3)
        guest.key("ctrl", "l")
        for c in f"http://10.0.2.2:{server.server_port}/tezz":
            if c == ":":
                guest.key("shift", "semicolon")
            else:
                guest.type(c)
        guest.key("ret")
        guest.until(lambda: server.served.is_set() and "HTTP response complete" in guest.log(),
                    "local HTTP over RNDIS")
        guest.capture("browser")
        if args.ethernet:
            guest.call("device_del", id="phone")
            guest.until(lambda: guest.log().count("DHCP lease acquired") > leases + 1, "wired fallback")
            guest.key("f1")
            check_network("10.0.3.15", "82540EM")
        print(json.dumps({"status": "pass", "image_sha256": sha256(args.image.read_bytes()).hexdigest(),
                          "checks": ["USB RNDIS", "DHCP", "local HTTP", "Ethernet fallback"
                                     if args.ethernet else "USB wait, cancellation and hotplug with changed MAC"]}, indent=2))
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
    parser.add_argument("--ethernet", action="store_true", help="Start with an Intel e1000 and test fallback")
    parser.add_argument("--timeout", type=int, default=75)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    with ThreadingHTTPServer(("127.0.0.1", 0), Page) as http:
        http.served = Event()
        Thread(target=http.serve_forever, daemon=True).start()
        try:
            run(parser.parse_args(), http)
        finally:
            http.shutdown()
