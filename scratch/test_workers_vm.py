"""Check protected worker startup and fallback on a CPU without NX."""
from argparse import ArgumentParser
from pathlib import Path
from shutil import copyfile
from tempfile import TemporaryDirectory
from time import sleep

from test_setup_vm import boot


def check(args, cpu, message):
    with TemporaryDirectory() as tmp:
        folder = Path(tmp)
        copyfile(args.image, folder / "stick.img")
        args.cpu = cpu
        with boot(args, folder, []) as guest:
            assert message in guest.log(), guest.log()[-1200:]
            guest.key("f5")
            sleep(1)
            guest.key("f1")
            guest.type("version\n")
            guest.until(lambda: "TEZZ KERNAL v" in guest.log().split("[Desktop] First frame")[-1], "Terminal responsive")
            print("PASS", cpu, message)


if __name__ == "__main__":
    parser = ArgumentParser(description=__doc__)
    for field in ("image", "firmware", "vars"):
        parser.add_argument(field, type=Path)
    parser.add_argument("--qemu", default="qemu-system-x86_64")
    args = parser.parse_args()
    check(args, "max", "Ring 3 preemption and fault isolation passed")
    check(args, "max,-nx", "Worker checks failed, browser scripts disabled")
