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
extern int tezz_usb_finish_redundant_write(void);
extern int64_t TEZZ_ABI vfs__volume_status(void);
extern int tezz_usb_wait_boot(void);
extern int tezz_boot_usb_expected(void);
extern int tezz_boot_usb_matches(void);
static unsigned boot_retries;

#include "disk_layout.h"
#include "ahci.h"
static DiskRegion disk_regions[MAX_DISK_REGIONS];
static unsigned disk_region_count, disk_region_cursor;
static int active_kind; /* 0 = none, 1 = AHCI, 2 = USB */
static int ahci_done, usb_done;
static int active_region = -1;
static uint8_t sector_buf[512];
static uint64_t write_limit;

int tezz_update_media(void) {
    if (active_kind!=2 || active_region<0 || (unsigned)active_region>=disk_region_count ||
        vfs__volume_status()!=1) return 0;
    const DiskRegion *r=&disk_regions[active_region];
    return r->base_lba==98304 && r->sectors==8192;
}

static int raw_read(int kind, int64_t lba, int64_t count, void *buf) {
    return kind == 1 ? (int)tezz_ahci_read(lba, count, buf)
                     : (int)tezz_usb_msc_read(lba, count, buf);
}

static void add_region(uint64_t base, uint64_t count) {
    if (disk_region_count >= MAX_DISK_REGIONS || count == 0) return;
    disk_regions[disk_region_count++] = (DiskRegion){.base_lba=base, .sectors=count};
}

#include "sata_inventory.h"
#include "../boot/native.h"
int tezz_native_map(NativeMap *map) {
    return active_kind==1 && vfs__volume_status()==1 && home.base_lba>5632*2048 &&
           same_home() && native_map(&scratch_layout,home.base_lba-5632*2048,map);
}

const SataDisk *tezz_install_target(unsigned index, int replace) {
    if (!tezz_update_media() || !tezz_boot_usb_expected() || index>=drive_count ||
        *selection_issue || (selected && selected!=&sata[index])) return NULL;
    SataReport *s=&sata[index];
    if (s->issue || !s->disk.serial[0]) return NULL;
    /* Only whole-disk replacement can discard the saturated protective
     * entry seen on the Dell. Both GPT copies must have passed inventory. */
    if (s->layout.protective_mismatch &&
        (!replace || s->layout.format!=GPT_DISK || s->layout.protective_start!=1 ||
         s->layout.protective_size!=UINT32_MAX)) return NULL;
    for (unsigned i=0;i<drive_count;i++) {
        if (i==index) continue;
        if (!memcmp(s->disk.serial,sata[i].disk.serial,20) ||
            (s->layout.format==GPT_DISK && !memcmp(s->layout.guid,sata[i].layout.guid,16))) return NULL;
    }
    return &s->disk;
}

/* Reject a media change between startup and the destructive preview. */
int tezz_install_same_layout(unsigned index, const DiskLayout *fresh) {
    if (index>=drive_count) return 0;
    const DiskLayout *old=&sata[index].layout;
    if (old->format!=fresh->format || old->count!=fresh->count ||
        old->protective_start!=fresh->protective_start || old->protective_size!=fresh->protective_size ||
        memcmp(old->guid,fresh->guid,16)) return 0;
    for (unsigned i=0;i<old->count;i++) {
        const DiskRegion *a=&old->entries[i], *b=&fresh->entries[i];
        if (a->base_lba!=b->base_lba || a->sectors!=b->sectors ||
            a->number!=b->number || memcmp(a->id,b->id,16)) return 0;
    }
    return 1;
}

static void populate_usb_regions(uint64_t total) {
    active_region=-1;
    disk_region_count=disk_region_cursor=0;
    if (read_layout(&scratch_layout,2,total,raw_read)) return;
    for (unsigned i=0; i<scratch_layout.count; ++i) {
        const DiskRegion *r=&scratch_layout.entries[i];
        if (r->home) add_region(r->base_lba,r->sectors);
    }
}

/* A/B media have a dedicated home partition. Never adopt a SATA volume
 * or a different removable filesystem when the boot stick is late. */
static void restart_usb_search(void) {
    disk_region_count = disk_region_cursor = 0;
    active_region = -1;
    active_kind = usb_done = 0;
    tezz_usb_msc_reset();
}

int tezz_find_home_again(void) {
    if (!tezz_boot_usb_expected() || vfs__volume_status()!=0 ||
        tezz_usb_prepare_storage()!=0) return 0;
    restart_usb_search();
    return 1;
}

int64_t TEZZ_ABI tezz_blk_next(void) {
    int boot_usb = tezz_boot_usb_expected();
    while (1) {
        if (disk_region_cursor < disk_region_count) {
            active_region = (int)disk_region_cursor++;
            write_limit=0;
            return (int64_t)disk_regions[active_region].sectors;
        }
        if (!boot_usb && !ahci_done) {
            ahci_done=1;
            if (*selection_issue) return 0;
            if (selected) {
                if (!tezz_ahci_select(&selected->disk) && same_home()) {
                    active_kind=1;
                    add_region(home.base_lba,home.sectors);
                    continue;
                }
                selection_issue="SATA target verification failed";
                return 0;
            }
        }
        if (!usb_done) {
            int64_t secs = tezz_usb_msc_next();
            if (secs > 0) {
                active_kind = 2;
                if (boot_usb) {
                    if (secs < 106496 || !tezz_boot_usb_matches()) continue;
                    add_region(98304,8192);
                } else populate_usb_regions((uint64_t)secs);
                continue;
            }
            if (boot_usb && boot_retries < 3 && tezz_usb_wait_boot()) {
                ++boot_retries;
                restart_usb_search();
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
    int rc=raw_read(active_kind,abs_lba,count,buffer);
    if (!lba && count==1) write_limit=rc ? 0 : home_limit(buffer,r->sectors);
    return rc;
}

int64_t TEZZ_ABI tezz_blk_write(int64_t lba, int64_t count, void *buffer) {
    if (active_kind == 0 || active_region < 0 || (unsigned)active_region >= disk_region_count ||
        !buffer || lba < 0 || count < 1) return -1;
    const DiskRegion *r = &disk_regions[active_region];
    if ((uint64_t)lba >= r->sectors || (uint64_t)count > r->sectors - (uint64_t)lba) return -1;
    int64_t abs_lba = (int64_t)(r->base_lba + (uint64_t)lba);
    /* Only snapshot LBAs, never the marker, partition table or unused tail. */
    if (vfs__volume_status()!=1 || !lba || (uint64_t)lba>=write_limit || (uint64_t)count>write_limit-(uint64_t)lba) return -1;
    if (active_kind==1 && (!same_home() || r->base_lba!=home.base_lba || r->sectors!=home.sectors)) {
        selection_issue="SATA identity or layout changed";
        return -1;
    }
    return active_kind == 1 ? tezz_ahci_write(abs_lba, count, buffer)
                            : tezz_usb_msc_write(abs_lba, count, buffer);
}

int64_t TEZZ_ABI tezz_blk_flush(void) {
    if (active_kind == 0 || active_region < 0) return -1;
    if (active_kind==1) return tezz_ahci_flush();
    if (tezz_update_media() && tezz_boot_usb_expected()) return tezz_usb_finish_redundant_write();
    return tezz_usb_msc_flush();
}

static void put_u32_le(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void put_u64_le(uint8_t *p, uint64_t v) {
    put_u32_le(p, (uint32_t)v);
    put_u32_le(p + 4, (uint32_t)(v >> 32));
}

int64_t TEZZ_ABI tezz_usb_make_persist(void) {
    if (vfs__volume_status() == 1) return 1;
    if (tezz_boot_usb_expected()) return -1;
    if (tezz_usb_prepare_storage() != 0) return -2;
    tezz_usb_msc_reset();
    int64_t secs;
    while ((secs = tezz_usb_msc_next()) > 0) {
        if (tezz_usb_msc_read(0, 1, sector_buf) != 0) continue;
        if (sector_buf[510] != 0x55 || sector_buf[511] != 0xAA) continue;
        /* Legacy home creation must never provision unrelated media just
         * because its partition table contains an unused entry. */
        if (u32_le(sector_buf+440)!=0x545a1401 || sector_buf[450]!=12 ||
            u32_le(sector_buf+454)!=2048 || u32_le(sector_buf+458)!=96256) continue;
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
        static const char vm[8] = {'T','Z','F','S','V','O','L','2'};
        for (unsigned i = 0; i < 8; ++i) blk[i] = (uint8_t)vm[i];
        put_u32_le(blk + 8, 2);
        put_u32_le(blk + 12, (part_secs-1)/2);
        put_u32_le(blk + 16, 512);
        put_u32_le(blk + 20, crc32_ieee(blk, 20));
        if (tezz_usb_msc_write((int64_t)start_lba, 1, blk) != 0) continue;

        for (unsigned i = 0; i < 512; ++i) blk[i] = 0;
        static const char bm[8] = {'T','Z','F','S','S','N','P','2'};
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
