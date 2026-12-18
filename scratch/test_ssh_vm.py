"""Loopback-only OpenSSH interoperability test with disposable keys."""
import argparse
import re
import socket
import subprocess as sp
from pathlib import Path
from tempfile import TemporaryDirectory
from time import sleep
from test_uefi_vm import Guest


def check(args, work):
    with socket.socket() as s:
        s.bind(("127.0.0.1", 0))
        port = s.getsockname()[1]
    client, other = work / "client", work / "other"
    for key in (client, other):
        sp.run(["ssh-keygen", "-q", "-t", "ecdsa", "-b", "256", "-N", "", "-f", key], check=True)
    fp = sp.check_output(["ssh-keygen", "-lf", str(client)+".pub"], text=True).split()[1]
    dest = args.out.resolve()
    dest.mkdir(parents=True, exist_ok=True)
    serial = dest / "serial.log"
    serial.write_bytes(b"")
    vm = sp.Popen([
        args.qemu, "-machine", "q35", "-cpu", "max", "-m", "512M",
        "-qmp", "stdio", "-monitor", "none", "-display", "none", "-no-reboot",
        "-serial", "file:"+serial.as_posix(), "-vga", "std", "-cdrom", args.image,
        "-netdev", f"user,id=net,hostfwd=tcp:127.0.0.1:{port}-:2222", "-device", "e1000,netdev=net",
    ], stdin=sp.PIPE, stdout=sp.PIPE)
    known = work / "known"
    ssh = None

    def connect(key, command, initial=False):
        return sp.Popen([
            "ssh", "-F", "none", "-T" if command else "-tt",
            "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none",
            "-o", "StrictHostKeyChecking="+("accept-new" if initial else "yes"),
            "-o", "UserKnownHostsFile="+known.as_posix(), "-o", "ConnectTimeout=5",
            "-p", str(port), "-i", key, "tezz@127.0.0.1", *command
        ], stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.PIPE, text=True)

    try:
        guest = Guest(vm, dest, 90)
        guest.until(lambda: "DHCP lease acquired" in guest.log(), "initial DHCP")
        guest.key("f1")
        sleep(0.6)
        guest.type("ssh\n")
        guest.until(lambda: "SSH off." in guest.log(), "default off")
        guest.type("ssh dev\n" if args.dev else "ssh on\n")
        guest.until(lambda: "Host SHA256:" in guest.log(), "listener")
        assert ("DEV untimed" if args.dev else "15 min max") in guest.log()
        host = re.search(r"Host (SHA256:\S+)", guest.log())[1]
        ssh = connect(client, ["report"], True)
        sleep(0.5)
        guest.type("ssh allow\n")
        guest.until(lambda: "verify the pending client fingerprint first" in guest.log(), "unreviewed key rejection")
        for _ in range(6):
            sleep(0.5)
            if ssh.poll() is not None:
                raise RuntimeError(ssh.communicate()[1])
            guest.type("ssh\n")
            if "Pending "+fp in guest.log():
                break
        assert "Pending "+fp in guest.log(), guest.log()[-1200:]
        assert host in sp.check_output(["ssh-keygen", "-lf", known], text=True)
        assert ssh.poll() is None
        guest.type("ssh allow\n")
        out, err = ssh.communicate(timeout=12)
        assert ssh.returncode == 0 and all(s in out for s in ("TEZZOS", "IPv4", "Display controller", "CPU family")), (out, err)
        assert "Session memory" in out and "Pages managed" in out, out
        before_tx = int(re.search(r"TX frames (\d+)", out)[1])
        print(out)
        sleep(0.4)
        ssh = connect(other, ["net"])
        out, err = ssh.communicate(timeout=12)
        assert ssh.returncode and "Permission denied" in err and not out, (out,err)
        sleep(0.4)
        ssh = connect(client, ["reboot"])
        out, err = ssh.communicate(timeout=12)
        assert ssh.returncode == 127 and "Read-only" in out, (out,err)
        sleep(0.4)
        ssh = connect(client, [])
        out, err = ssh.communicate("version\nnet\nlspci\nlsblk\nusb\nexit\n", timeout=12)
        assert ssh.returncode == 0 and all(s in out for s in ("TEZZOS", "IPv4", "Slot", "MOUNTPOINT", "xHCI")), (out,err)
        after_tx = int(re.search(r"TX frames (\d+)", out)[1])
        print(f"TX frames during SSH {before_tx} -> {after_tx}")
        assert after_tx > before_tx, out
        def check_file(command, code, expected):
            sleep(0.4)
            proc = connect(client, [command])
            output, err = proc.communicate(timeout=12)
            assert proc.returncode == code and expected in output, (command, output, err)
        check_file("put demo.txt data", 1, "disabled")
        guest.type("ssh share\n")
        guest.until(lambda: "SSH read/write enabled" in guest.log(), "file sharing")
        check_file("put ../escape data", 1, "Invalid")
        check_file("get /etc/version", 1, "Invalid")
        check_file("put demo.txt sample text", 0, "Written")
        check_file("put demo.txt overwrite", 1, "Check file")
        check_file("get demo.txt", 0, "sample text")
        check_file("put demo.tn fn main() -> int:\n  a:int = 2+3*4\n  say a\n  ret 0", 0, "Written")
        guest.type("tezz run /home/share/demo.tn\n")
        guest.until(lambda: "\n14\n" in guest.log() and "Program exit 0" in guest.log(), "local console program")
        guest.type("chmod 400 /home/share/demo.txt\n")
        guest.until(lambda: "Permissions updated" in guest.log(), "read only")
        check_file("replace demo.txt denied", 1, "Write failed")
        check_file("get demo.txt", 0, "sample text")
        guest.type("chmod 000 /home/share/demo.txt\n")
        guest.until(lambda: guest.log().count("Permissions updated") >= 2, "no access")
        check_file("get demo.txt", 1, "Read denied")
        guest.type("chmod 600 /home/share/demo.txt\n")
        guest.until(lambda: guest.log().count("Permissions updated") >= 3, "restore access")
        check_file("replace demo.txt new content", 0, "Written")
        check_file("get demo.txt", 0, "new content")
        guest.type("ssh unshare\n")
        guest.until(lambda: "SSH file sharing disabled" in guest.log(), "revoke")
        check_file("get demo.txt", 1, "disabled")
        guest.type("ssh off\n")
        guest.until(lambda: guest.log().count("SSH off.") >= 2, "shutdown")
        ssh = connect(client, ["report"])
        out, err = ssh.communicate(timeout=10)
        assert ssh.returncode and not out, (out,err)
        guest.type("ssh on\n")
        guest.until(lambda: guest.log().count("Waiting for ECDSA") >= 2, "restart")
        assert "15 min max" in guest.log().split("SSH off.")[-1]
        guest.type("net off\n")
        sleep(0.5)
        guest.type("ssh\n")
        sleep(0.3)
        assert guest.log().count("SSH off.") >= 3, guest.log()[-800:]
        print("OpenSSH pairing, authenticated reports, rejected key, command restrictions, interactive commands, scoped transfers, permissions, local execution, shutdown and link revocation passed")
    finally:
        for p in (ssh, vm):
            if p and p.poll() is None:
                p.kill()
                p.wait()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--dev", action="store_true", help="pair in untimed development mode")
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    with TemporaryDirectory() as tmp:
        check(parser.parse_args(), Path(tmp))
