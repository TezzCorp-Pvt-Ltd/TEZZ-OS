"""Repeat a cold start and a synced /home write on a private SATA fixture."""
from argparse import ArgumentParser
from pathlib import Path
from tempfile import TemporaryDirectory
from time import sleep
from test_setup_vm import boot, blank, read, write, MIB, SIZE
from test_tezzfs_vm import COMMIT, guest_command


def check(args, folder):
    # Only the fresh dedicated test_setup_vm fixture layout is supported.
    assert args.source.stat().st_size == SIZE
    disk = blank(folder / 'daily.img')
    for offset, size in [(0, 8*MIB), (513*MIB, 6*MIB), (4609*MIB, 6*MIB),
                         (5633*MIB, 262*512), (SIZE-33*512, 33*512)]:
        write(disk, offset, read(args.source, offset, size))
    for i in range(args.boots):
        with boot(args, folder, [disk], False) as g:
            g.until(lambda: '[Update] Slot A' in g.log(), 'native slot')
            g.key('f1')
            sleep(.65)
            guest_command(g, 'df', '/home TEZZFS v3')
            if i:
                guest_command(g, 'cat /home/probe', 'cycle'+str(i))
            g.type('write /home/probe cycle'+str(i+1)+'\n')
            guest_command(g, 'sync', COMMIT)
            guest_command(g, 'cat /home/probe', 'cycle'+str(i+1))
            print('Boot', i+1, 'verified', flush=True)
            g.call('quit')
    print('PASS repeated SATA boot and /home remount')


if __name__ == '__main__':
    p = ArgumentParser()
    for field in ('source','firmware','vars'):
        p.add_argument(field, type=Path)
    p.add_argument('--qemu', default='qemu-system-x86_64')
    p.add_argument('--boots', type=int, default=20)
    args=p.parse_args()
    if args.boots<2:
        p.error('provide at least two boots')
    with TemporaryDirectory() as tmp:
        check(args, Path(tmp))
