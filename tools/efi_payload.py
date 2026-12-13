"""Generate a COFF assembly input that embeds the exact kernel ELF."""

import argparse
import json
from pathlib import Path


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kernel", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    kernel = args.kernel.resolve(strict=True)
    if not 64 <= kernel.stat().st_size < 2 * 1024 * 1024:
        parser.error("kernel ELF exceeds the UEFI loader's size limits")
    quoted = json.dumps(kernel.as_posix(), ensure_ascii=False)
    args.output.write_text(
        '.section .rdata,"dr"\n'
        '.p2align 4\n'
        '.globl tezz_kernel_start, tezz_kernel_end\n'
        'tezz_kernel_start:\n'
        f'.incbin {quoted}\n'
        'tezz_kernel_end:\n',
        encoding="utf-8",
    )


if __name__ == "__main__":
    main()
