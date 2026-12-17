# TEZZFS v1 on-disk format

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
