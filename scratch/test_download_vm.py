"""Test TezzNative HTTP redirects, early hints, chunked bodies and desktop Save."""
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from subprocess import PIPE, Popen
from sys import argv
from tempfile import TemporaryDirectory
from threading import Thread
from time import sleep

from test_tezzfs_vm import guest_command
from test_uefi_vm import Guest


class Page(BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/":
            self.wfile.write(b"HTTP/1.1 302 Found\r\nLocation: /test\r\nContent-Length: 0\r\n\r\n")
        elif self.path == "/test":
            self.wfile.write(b"HTTP/1.1 103 Early Hints\r\n\r\nHTTP/1.1 200 OK\r\n"
                             b"Content-Type: text/html\r\nTransfer-Encoding: chunked\r\n\r\n"
                             b"3\r\n<p>\r\n5\r\nTEZZ!\r\n4\r\n</p>\r\n0\r\n\r\n")
        else:
            self.send_error(404)


def run(folder, port):
    serial = folder / "serial.log"
    serial.touch()
    cmd = ["qemu-system-x86_64", "-machine", "q35", "-cpu", "max", "-m", "512M",
           "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
           "-serial", "file:" + serial.as_posix(), "-vga", "std", "-cdrom", argv[1],
           "-netdev", "user,id=net", "-device", "e1000,netdev=net"]
    with Popen(cmd, stdin=PIPE, stdout=PIPE) as vm:
        try:
            g = Guest(vm, folder, 35)
            g.until(lambda: "DHCP lease acquired" in g.log(), "initial DHCP")
            g.key("f5")
            sleep(0.8)
            g.key("ctrl", "l")
            g.type("http")
            g.key("shift", "semicolon")
            g.type("//10.0.2.2")
            g.key("shift", "semicolon")
            g.type(str(port) + "/\n")
            g.until(lambda: "HTTP response complete" in g.log(), "browser GET")
            for _ in range(2):
                g.key("ctrl", "s")
                sleep(0.5)
            g.key("f1")
            sleep(0.5)
            for i in range(2):
                guest_command(g, f"cat /home/download-0{i}.html", "<p>TEZZ!</p>")
            g.call("quit")
            vm.wait(timeout=5)
            print("Redirect, HTTP 103, chunked body and two distinct downloads passed")
        except Exception:
            print(serial.read_text(errors="replace")[-900:])
            raise
        finally:
            if vm.poll() is None:
                vm.kill()


if __name__ == "__main__":
    with TemporaryDirectory() as d, HTTPServer(("127.0.0.1", 0), Page) as server:
        Thread(target=server.serve_forever, daemon=True).start()
        try:
            run(Path(d), server.server_port)
        finally:
            server.shutdown()
