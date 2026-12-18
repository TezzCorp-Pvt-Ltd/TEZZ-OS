"""Open a locally approved TEZZOS diagnostic session with a disposable key."""
import argparse
from ipaddress import IPv4Address
from pathlib import Path
from subprocess import run
from tempfile import TemporaryDirectory


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("address", type=IPv4Address, help="IPv4 address shown by net in TEZZOS")
    parser.add_argument("command", nargs="?", choices=[
        "report", "wifi", "net", "battery", "version", "uptime", "mem",
        "lscpu", "gpuinfo", "lspci", "lsblk", "usb",
    ], help="omit for the interactive diagnostic prompt")
    args = parser.parse_args()
    with TemporaryDirectory(prefix="tezz-ssh-") as folder:
        key = Path(folder, "client")
        hosts = Path(folder, "known_hosts")
        run(["ssh-keygen", "-q", "-t", "ecdsa", "-b", "256", "-N", "", "-f", key], check=True)
        print('Check the OpenSSH prompt against the Host fingerprint from "ssh on" or "ssh dev" in TEZZOS.')
        print('In TEZZOS, run "ssh". Type "ssh allow" only if Pending matches this client key.', flush=True)
        run(["ssh-keygen", "-lf", str(key)+".pub"], check=True)
        try:
            return run([
                "ssh", "-F", "none", "-o", "IdentitiesOnly=yes", "-o", "IdentityAgent=none",
                "-o", "PreferredAuthentications=publickey", "-o", "StrictHostKeyChecking=ask",
                "-o", f'UserKnownHostsFile="{hosts.as_posix()}"', "-o", "ConnectTimeout=10",
                "-i", key, "-p", "2222", "tezz@"+str(args.address),
                *([args.command] if args.command else []),
            ]).returncode
        finally:
            print("Run ssh off in TEZZOS. A fresh pairing requires ssh off followed by ssh on or ssh dev.")


if __name__ == "__main__":
    raise SystemExit(main())
