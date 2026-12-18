# TEZZFS

## Version 3 on new SATA installations

The 0.1.33 installer sizes the volume to Data, up to 4,294,967,295 sectors of 512 bytes. Sector 0 contains TZFSVOL3. Two 129-sector snapshot indexes start at relative sectors 1 and 130. File extents begin at sector 259. The allocator keeps the current snapshot's extents reserved during a save. Changed files need a contiguous free extent and the writer verifies new data before publishing the next snapshot. Unchanged files can share extents across generations.

The available span is an upper bound. The index holds 1,024 entries including directories. Each file is limited to 256 MiB. Memory and fragmentation can limit a session sooner. The system loads files smaller than 4 KiB at mount. Larger files load into memory and undergo CRC validation when first read. A successful mount alone does not verify every file.

### Offline conversion and verification

Use a copy of a legacy raw **Data partition image**. The source stays unchanged. The example creates a new 64 MiB image. For a real migration choose the target partition's sector count and allow room for all files and subsequent changes.

~~~powershell
python tools/tezzfs3.py home-v2.img --convert-to new-data.img --sectors 131072
python tools/tezzfs3.py new-data.img
~~~

The tool refuses an existing destination and verifies converted payloads. It does not install a bootloader or restore a physical disk. Keep the original backup. Setup has no import step yet. Legacy layouts retain their own limits.

## Version 2 storage model

The 0.1.31 preview keeps the USB partition layout. Sector 0 of the home
volume holds TZFSVOL2, version 2, the arena span in sectors, 512 and the
CRC of the preceding 20 bytes, using the v1 field widths below. Two equal
arenas start at relative sectors 1 and 1 + span. The writer computes span
as floor((sectors - 1) / 2). The kernel accepts 2,049 to 32,767 sectors per
arena and checks both ends against the selected partition.

Each arena starts with a TZFSSNP2 header in the v1 layout. The byte count
is the sum of file allocations rounded individually to 512 bytes. The index
CRC covers exactly 64 times the record count. The next 128 sectors reserve
1,024 parent-first records. Bytes 0 through 47 have the v1 fields below.
Offset 48 holds a 32-bit sector relative to the arena, offset 52 a 32-bit
CRC over unpadded file bytes and offset 56 eight reserved zero bytes.
Directories and empty files have no extent and zero CRC.

The allocator packs consecutive extents from sector 129 in index order,
reclaiming deleted space on each sync. It checks the entire tree for fit
before writing. It streams data into the inactive arena in 64 KiB windows,
writes the index, flushes, reads back and checks each CRC, then publishes
and verifies a new generation after another flush. At mount, inconsistent
trees, noncanonical extents and checksum failures trigger fallback. If both
generations fail, persistent writes stay disabled. CRCs detect damage.
The preview has no encryption or authenticated storage.

The live tree is memory resident in a 32 MiB kernel heap with 1,152 VFS
nodes. The index and I/O window share the existing 1 MiB v1 scratch area.
A 4 MiB home has 2,030,592 usable bytes per generation. A 32 MiB raw
volume has 16,710,656. Sync rewrites all live files. Larger SSD volumes
will need a paged file cache and a larger allocator before deployment.

## Paths and permissions

| Path | Storage |
| --- | --- |
| /users | Alias for /home. Each private home uses its own numeric UID and mode 0700 |
| /applications | /home/apps, including installed TEZ1 bundles |
| /config | /home/config. Existing preferences stay at /home/.tezz-settings |
| /var | /home/var |
| /system | Read-only version information rebuilt at boot |
| /tmp | Writable, discarded at reboot |

The desktop runs as UID 1000. Filesystem ownership survives reboot. Account
creation and sign-in are separate from filesystem provisioning. The kernel
enforces owner and other permissions, with no group membership support.

## Offline tools

Work on unmounted raw home images or copies of the 52 MiB A/B image.
Check reports damaged banks and exits nonzero even if recovery is possible.
Migration and repair write a new raw **home volume only**. Never flash
their output over the boot disk. Both compare the recovered records and
contents with the input. Repair uses the newest intact generation and
refuses to reconstruct data when neither bank validates.

~~~powershell
python tools/tezzfs_image.py new.img --mib 32 --home user:1000 --home second:1001
python tools/tezzfs_image.py --check new.img
python tools/tezzfs_image.py old.img --migrate migrated.img
python tools/tezzfs_image.py damaged.img --repair recovered.img
~~~

## Legacy TEZZFS v1 on-disk format

TEZZFS v1 stores the `/home` subtree in a marked SATA or USB volume.
LBAs below are relative to the start of the volume. The 0.1.24 USB
image places this volume at disk LBA 98304 in MBR partition 2. All
integers are little-endian. Each logical sector is 512 bytes. The kernel
requires an explicit format marker before it will write to a disk.

| LBA | Content |
| --- | --- |
| 0 | Volume marker |
| 1 | Snapshot A header |
| 2–2049 | Snapshot A payload |
| 2050 | Snapshot B header |
| 2051–4098 | Snapshot B payload |

The volume marker starts with the eight ASCII bytes `TZFSVOL1`, then
three 32-bit fields for version (`1`), sectors per snapshot (`2049`),
and bytes per sector (`512`). The next four bytes store the IEEE CRC-32
of the preceding 20 bytes.

A snapshot header starts with `TZFSSNP1`, then a positive 64-bit
generation bounded by signed 64-bit range. Four 32-bit fields follow:
payload size in bytes, record count, payload CRC-32, and CRC-32 of the
preceding 28 header bytes. Header sectors are padded with zeroes. The
payload starts in the next sector and has up to 1 MiB of records. Bytes
beyond the payload length are ignored.

| Record offset | Content |
| --- | --- |
| 0 | 16-bit parent record index, with zero referring to `/home` |
| 2 | 8-bit type, `1` for a file and `2` for a directory |
| 3 | 8-bit filename length, from 1 to 31 bytes |
| 4 | 32-bit data length, zero for directories |
| 8 | 16-bit permission bits |
| 10 | 16-bit read-only flag |
| 12 | 32-bit owner UID |
| 16 | 32 bytes holding the zero-terminated file or directory name |
| 48 | File bytes |

Records are numbered from one in payload order. Parents must precede
children and must be directories. Sibling names must be unique. A volume
can store at most 127 records, and the kernel's shared VFS node pool can
impose a lower limit.

The writer overwrites only the inactive snapshot. It flushes the payload,
writes the header, then flushes again. The reader checks headers and
payloads and tries the highest valid generation first. If record validation
fails, the previous snapshot can still be restored. A volume with no valid
snapshot is left untouched. CRCs detect accidental damage and torn writes.
