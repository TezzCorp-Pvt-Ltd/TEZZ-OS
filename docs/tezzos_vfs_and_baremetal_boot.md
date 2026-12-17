# TEZZOS boot and virtual filesystem

TEZZOS 0.1.24 has two x64 loaders built from this repository. The Dell Latitude 5480 uses UEFI. Both loaders start the same TEZZ KERNAL. Neither modifies motherboard firmware.

## Choose a boot path

| Medium | Firmware | How it starts |
| --- | --- | --- |
| `tezzos-usb.img` | UEFI | FAT32 with the kernel embedded in `EFI/BOOT/BOOTX64.EFI`, plus a 4 MiB TEZZFS partition for home. |
| `tezzos-x64.iso` | UEFI | EFI system partition or El Torito EFI image. The unsigned build reads `KERNAL.ELF`. |
| `tezzos-x64.iso` | Legacy BIOS | The disk MBR or no-emulation CD catalog starts [boot/bios.s](../boot/bios.s) and boots the normal desktop. |

Compare each local image with its matching `.sha256` file. The [published images](../README.md#run-tezzos) are older. Write the whole image to a spare USB drive in raw mode. This erases the selected USB. A file copy omits the BIOS boot sectors. The current downloads are unsigned. Only the UEFI loader provides the startup and recovery choices.

## Kernel handoff

[boot/uefi.tn](../boot/uefi.tn) validates the ELF, prepares memory mappings, and hands over the GOP display. [boot/boot.s](../boot/boot.s) checks the handoff signature, map count, pointer and loader ID before copying the 120-byte BootInfo record. Run `version` in Terminal to check which loader started the kernel.

The BIOS path requires an x86-64 processor, INT 13h extended reads, an E820 memory map with contiguous RAM from 2 to 16 MiB plus working memory above it, and a VBE 1024×768×32 linear framebuffer with BGRX byte order.

1. [The image builder](../tools/efi_image.py) checks the entry and segment bounds and packs the ELF load segments. The [xorriso boot information table](https://www.gnu.org/software/xorriso/man_1_xorrisofs.html) provides the BIOS image location. Only bytes 0–439 of the protective MBR are replaced.
2. The CD loads the 4 KiB stage directly. The disk path loads the remaining seven 512-byte sectors first. Both read the kernel through a 32 KiB low-memory buffer and copy it to physical address 2 MiB. The additive checksum catches accidental damage. It provides no signature verification.
3. The loader reserves low memory, checks display format and stride, searches for an ACPI root and builds identity, direct and higher-half mappings. It enters long mode and jumps to `0xffffffff80000000`. Loader IDs 1 and 2 identify UEFI and BIOS respectively.

## Reproduce the boot tests

Build with `./build.ps1 -Iso` or `bash build.sh --iso`. From the repository root, exercise the same image as a CD, disk and USB stick.

```sh
python scratch/test_uefi_vm.py build/tezzos.iso --out build/bios-cd --ethernet --restart
python scratch/test_uefi_vm.py build/tezzos.iso --out build/bios-disk --ethernet --disk
python scratch/test_uefi_vm.py build/tezzos.iso --out build/bios-usb --ethernet --usb-storage --usb
```

For UEFI tests supply matching `--firmware` and `--vars` paths as described in the [README](../README.md). The QEMU checks do not verify the physical laptop.

## Virtual filesystem

`/boot` contains read-only RAM metadata. Its ELF entry is a description of the boot image. Modifying the virtual filesystem cannot change boot sectors. Check the mounted storage before relying on persistence under `/home`.

The VFS is defined in [lib/vfs.tn](../lib/vfs.tn) and provides an in-memory Unix directory tree:

```
/
├── bin/          (Userland and system binaries)
├── boot/         (Boot metadata)
│   ├── tezz-kernal.elf
│   └── kernel.info
├── dev/          (Character and pseudo device nodes)
│   ├── null, zero, fb0, com1, mouse, rtc
├── doc/          (Documentation)
│   ├── readme.txt
│   └── commands.txt
├── etc/          (Configuration files)
│   ├── os-release
│   ├── motd
│   ├── hostname
│   ├── version
│   └── fstab
└── home/         (User personal files)
    └── welcome.txt
```

### Inode Structure (`VfsNode`)
```tezz
struct VfsNode:
  name_buf:[char;32]
  name_len:int
  node_type:int       // 1=file, 2=dir, 3=device
  size:int            // current size in bytes
  capacity:int        // allocated heap buffer capacity
  parent:int          // node index of parent (-1 for root)
  first_child:int     // first child index (-1 if none)
  next_sibling:int    // sibling chain (-1 if end)
  data_ptr:int        // 64-bit heap buffer pointer
  perm:int            // Unix octal permissions (0755 dir, 0644 file)
  in_use:int          // 1 if active, 0 if free
```

### Path Resolution
The `vfs_resolve_path(path:str)` function traverses absolute (`/`), relative (`subdir/file`), current directory (`.`), and parent directory (`..`) paths with zero external dependencies.
