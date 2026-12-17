#include <stddef.h>
#include <stdint.h>

#define TEZZ_ABI __attribute__((ms_abi))

extern int64_t TEZZ_ABI tezz_ahci_next(void);
extern int64_t TEZZ_ABI tezz_ahci_read(int64_t lba, int64_t count, void *buffer);
extern int64_t TEZZ_ABI tezz_ahci_write(int64_t lba, int64_t count, void *buffer);
extern int64_t TEZZ_ABI tezz_ahci_flush(void);

extern int64_t TEZZ_ABI tezz_usb_msc_next(void);
extern int64_t TEZZ_ABI tezz_usb_prepare_storage(void);
extern void TEZZ_ABI tezz_usb_msc_reset(void);
extern int64_t TEZZ_ABI tezz_usb_msc_read(int64_t lba, int64_t count, void *buffer);
extern int64_t TEZZ_ABI tezz_usb_msc_write(int64_t lba, int64_t count, void *buffer);
extern int64_t TEZZ_ABI tezz_usb_msc_flush(void);
extern int64_t TEZZ_ABI vfs__volume_status(void);

typedef struct {
    uint64_t base_lba;
    uint64_t sectors;
} DiskRegion;

enum { MAX_DISK_REGIONS = 36 };
static DiskRegion disk_regions[MAX_DISK_REGIONS];
static unsigned disk_region_count, disk_region_cursor;
static int active_kind; /* 0 = none, 1 = AHCI, 2 = USB */
static int ahci_done, usb_done;
static int active_region = -1;
static uint8_t sector_buf[512];

static uint32_t u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t u64_le(const uint8_t *p) {
    return (uint64_t)u32_le(p) | ((uint64_t)u32_le(p + 4) << 32);
}

static int raw_read(int kind, int64_t lba, int64_t count, void *buf) {
    return kind == 1 ? (int)tezz_ahci_read(lba, count, buf)
                     : (int)tezz_usb_msc_read(lba, count, buf);
}

static void add_region(uint64_t base, uint64_t count) {
    if (disk_region_count >= MAX_DISK_REGIONS || count == 0) return;
    disk_regions[disk_region_count++] = (DiskRegion){base, count};
}

static void populate_disk_regions(int kind, uint64_t total_sectors) {
    disk_region_count = 0;
    disk_region_cursor = 0;
    active_region = -1;
    if (total_sectors == 0) return;
    add_region(0, total_sectors);
    if (raw_read(kind, 0, 1, sector_buf) != 0) return;
    if (sector_buf[510] != 0x55 || sector_buf[511] != 0xAA) return;

    int is_gpt = 0;
    for (unsigned p = 0; p < 4; ++p) {
        const uint8_t *ent = sector_buf + 446 + p * 16;
        uint8_t ptype = ent[4];
        uint32_t start = u32_le(ent + 8);
        uint32_t count = u32_le(ent + 12);
        if (ptype == 0xEE) is_gpt = 1;
        if (ptype != 0 && ptype != 0xEE && start > 0 && count > 0 &&
            start < total_sectors && count <= total_sectors - start) {
            add_region(start, count);
        }
    }

    if (is_gpt && total_sectors > 34 && raw_read(kind, 1, 1, sector_buf) == 0) {
        if (u64_le(sector_buf) == UINT64_C(0x5452415020494645)) {
            uint64_t part_lba = u64_le(sector_buf + 72);
            uint32_t num_parts = u32_le(sector_buf + 80);
            uint32_t ent_size = u32_le(sector_buf + 84);
            if (ent_size >= 128 && ent_size <= 512 && (512 % ent_size) == 0 &&
                part_lba >= 2 && part_lba < total_sectors) {
                uint32_t per_sec = 512 / ent_size;
                uint32_t max_parts = num_parts > 32 ? 32 : num_parts;
                for (uint32_t i = 0; i < max_parts; i += per_sec) {
                    uint64_t lba = part_lba + i / per_sec;
                    if (lba >= total_sectors || raw_read(kind, (int64_t)lba, 1, sector_buf) != 0) break;
                    for (uint32_t j = 0; j < per_sec && i + j < max_parts; ++j) {
                        const uint8_t *pe = sector_buf + j * ent_size;
                        uint64_t type_lo = u64_le(pe);
                        uint64_t type_hi = u64_le(pe + 8);
                        if (!type_lo && !type_hi) continue;
                        uint64_t first = u64_le(pe + 32);
                        uint64_t last = u64_le(pe + 40);
                        if (first > 0 && last >= first && last < total_sectors) {
                            add_region(first, last - first + 1);
                        }
                    }
                }
            }
        }
    }
}

int64_t TEZZ_ABI tezz_blk_next(void) {
    while (1) {
        if (disk_region_cursor < disk_region_count) {
            active_region = (int)disk_region_cursor++;
            return (int64_t)disk_regions[active_region].sectors;
        }
        if (!ahci_done) {
            int64_t secs = tezz_ahci_next();
            if (secs > 0) {
                active_kind = 1;
                populate_disk_regions(1, (uint64_t)secs);
                continue;
            }
            ahci_done = 1;
        }
        if (!usb_done) {
            int64_t secs = tezz_usb_msc_next();
            if (secs > 0) {
                active_kind = 2;
                populate_disk_regions(2, (uint64_t)secs);
                continue;
            }
            usb_done = 1;
        }
        active_kind = 0;
        active_region = -1;
        return 0;
    }
}

int64_t TEZZ_ABI tezz_blk_kind(void) {
    return active_kind;
}

int64_t TEZZ_ABI tezz_blk_read(int64_t lba, int64_t count, void *buffer) {
    if (active_kind == 0 || active_region < 0 || (unsigned)active_region >= disk_region_count ||
        !buffer || lba < 0 || count < 1) return -1;
    const DiskRegion *r = &disk_regions[active_region];
    if ((uint64_t)lba >= r->sectors || (uint64_t)count > r->sectors - (uint64_t)lba) return -1;
    int64_t abs_lba = (int64_t)(r->base_lba + (uint64_t)lba);
    return active_kind == 1 ? tezz_ahci_read(abs_lba, count, buffer)
                            : tezz_usb_msc_read(abs_lba, count, buffer);
}

int64_t TEZZ_ABI tezz_blk_write(int64_t lba, int64_t count, void *buffer) {
    if (active_kind == 0 || active_region < 0 || (unsigned)active_region >= disk_region_count ||
        !buffer || lba < 0 || count < 1) return -1;
    const DiskRegion *r = &disk_regions[active_region];
    if ((uint64_t)lba >= r->sectors || (uint64_t)count > r->sectors - (uint64_t)lba) return -1;
    int64_t abs_lba = (int64_t)(r->base_lba + (uint64_t)lba);
    return active_kind == 1 ? tezz_ahci_write(abs_lba, count, buffer)
                            : tezz_usb_msc_write(abs_lba, count, buffer);
}

int64_t TEZZ_ABI tezz_blk_flush(void) {
    if (active_kind == 0 || active_region < 0) return -1;
    return active_kind == 1 ? tezz_ahci_flush() : tezz_usb_msc_flush();
}

static void put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void put_u64_le(uint8_t *p, uint64_t v) {
    put_u32_le(p, (uint32_t)v);
    put_u32_le(p + 4, (uint32_t)(v >> 32));
}

static uint32_t crc32_ieee(const uint8_t *data, unsigned len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (unsigned i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

int64_t TEZZ_ABI tezz_usb_make_persist(void) {
    if (vfs__volume_status() == 1) return 1;
    if (tezz_usb_prepare_storage() != 0) return -2;
    tezz_usb_msc_reset();
    int64_t secs;
    while ((secs = tezz_usb_msc_next()) > 0) {
        if (tezz_usb_msc_read(0, 1, sector_buf) != 0) continue;
        if (sector_buf[510] != 0x55 || sector_buf[511] != 0xAA) continue;
        int has_gpt = 0;
        uint64_t max_end = 32768ULL;
        for (unsigned p = 0; p < 4; ++p) {
            const uint8_t *e = sector_buf + 446 + p * 16;
            if (e[4] == 0xEE) has_gpt = 1;
            if (e[4] != 0) {
                uint64_t end = (uint64_t)u32_le(e + 8) + (uint64_t)u32_le(e + 12);
                if (end > max_end) max_end = end;
            }
        }
        /* Require empty MBR partition slot 2 and no GPT protective table. */
        if (has_gpt || sector_buf[462 + 4] != 0) continue;
        uint64_t start_lba = ((max_end + 2047ULL) / 2048ULL) * 2048ULL;
        if ((uint64_t)secs < start_lba + 8192ULL || start_lba > 0xFFFFFF00ULL) continue;
        uint64_t avail = (uint64_t)secs - start_lba;
        uint32_t part_secs = avail > 65536ULL ? 65536u : (uint32_t)avail;

        uint8_t blk[512];
        for (unsigned i = 0; i < 512; ++i) blk[i] = 0;
        static const char vm[8] = {'T','Z','F','S','V','O','L','1'};
        for (unsigned i = 0; i < 8; ++i) blk[i] = (uint8_t)vm[i];
        put_u32_le(blk + 8, 1);
        put_u32_le(blk + 12, 2049);
        put_u32_le(blk + 16, 512);
        put_u32_le(blk + 20, crc32_ieee(blk, 20));
        if (tezz_usb_msc_write((int64_t)start_lba, 1, blk) != 0) continue;

        for (unsigned i = 0; i < 512; ++i) blk[i] = 0;
        static const char bm[8] = {'T','Z','F','S','S','N','P','1'};
        for (unsigned i = 0; i < 8; ++i) blk[i] = (uint8_t)bm[i];
        put_u64_le(blk + 8, 1);
        put_u32_le(blk + 28, crc32_ieee(blk, 28));
        if (tezz_usb_msc_write((int64_t)(start_lba + 1), 1, blk) != 0) continue;

        uint8_t *p2 = sector_buf + 462;
        for (unsigned i = 0; i < 16; ++i) p2[i] = 0;
        p2[4] = 0x83;
        put_u32_le(p2 + 8, (uint32_t)start_lba);
        put_u32_le(p2 + 12, part_secs);
        if (tezz_usb_msc_write(0, 1, sector_buf) != 0) continue;
        if (tezz_usb_msc_flush() != 0) return -1;

        usb_done = 0;
        disk_region_count = 0;
        disk_region_cursor = 0;
        active_kind = 0;
        active_region = -1;
        tezz_usb_msc_reset();
        return 0;
    }
    return -1;
}
