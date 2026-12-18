/* Bounded 512-byte partition reader. No allocation, repair or writes.
 * https://uefi.org/specs/UEFI/2.11/05_GUID_Partition_Table_Format.html */
#ifndef TEZZ_DISK_LAYOUT_H
#define TEZZ_DISK_LAYOUT_H
#include <stdint.h>
#include <stddef.h>
extern int memcmp(const void *, const void *, size_t);
extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);

enum { RAW_DISK, MBR_DISK, GPT_DISK, MAX_DISK_REGIONS = 128 };
typedef struct {
    uint64_t base_lba, sectors;
    uint8_t id[16], type[16];
    uint64_t attributes;
    unsigned home, number;
} DiskRegion;

typedef struct {
    DiskRegion entries[MAX_DISK_REGIONS];
    uint8_t guid[16];
    unsigned count, format;
    uint32_t protective_start, protective_size, expected_size;
    int protective_mismatch;
} DiskLayout;

/* TEZZFS data type a13bc902-b24c-45cb-9858-de7ab5273fa9 in EFI byte order. */
static const uint8_t home_type[16] = {
    2,0xc9,0x3b,0xa1,0x4c,0xb2,0xcb,0x45,0x98,0x58,0xde,0x7a,0xb5,0x27,0x3f,0xa9
};
static const uint8_t zero_id[16];
typedef int (*SectorReader)(int, int64_t, int64_t, void *);

static uint32_t u32_le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1]<<8) | ((uint32_t)p[2]<<16) | ((uint32_t)p[3]<<24);
}
static uint64_t u64_le(const uint8_t *p) {
    return u32_le(p) | ((uint64_t)u32_le(p+4)<<32);
}
static uint32_t crc_step(uint32_t crc, const uint8_t *p, unsigned n) {
    while (n--) {
        crc ^= *p++;
        for (unsigned i=0; i<8; ++i) crc = (crc>>1) ^ ((crc&1) ? 0xedb88320u : 0);
    }
    return crc;
}
static uint32_t crc32_ieee(const uint8_t *p, unsigned n) {
    return ~crc_step(UINT32_MAX,p,n);
}

static int insert_region(DiskLayout *d, DiskRegion r) {
    if (!r.sectors || d->count >= MAX_DISK_REGIONS) return -1;
    for (unsigned i=0; i<d->count; ++i) {
        const DiskRegion *e=&d->entries[i];
        if (r.base_lba < e->base_lba+e->sectors && e->base_lba < r.base_lba+r.sectors) return -1;
        if (d->format==GPT_DISK && !memcmp(e->id,r.id,16)) return -1;
    }
    d->entries[d->count++]=r;
    return 0;
}

static int valid_gpt_header(uint8_t *h, uint64_t here, uint64_t other) {
    uint32_t size=u32_le(h+12), crc=u32_le(h+16);
    if (memcmp(h,"EFI PART",8) || u32_le(h+8)!=0x10000 || size<92 || size>512 ||
        u32_le(h+20) || u64_le(h+24)!=here || u64_le(h+32)!=other) return 0;
    memset(h+16,0,4);
    return crc32_ieee(h,size)==crc;
}

/* The caller discards the whole layout on any error, including a bad tail. */
static const char *read_layout(DiskLayout *d, int kind, uint64_t total, SectorReader read) {
    uint8_t a[512], b[512];
    memset(d,0,sizeof *d);
    if (!total || read(kind,0,1,a)) return "sector 0 read failed";
    if (a[510]!=85 || a[511]!=170) {
        d->format=RAW_DISK;
        if (!memcmp(a,"TZFSVOL1",8) || !memcmp(a,"TZFSVOL2",8))
            insert_region(d,(DiskRegion){.sectors=total,.home=1});
        return NULL;
    }
    d->format=MBR_DISK;
    unsigned protective=0;
    for (unsigned i=0; i<4; ++i) {
        const uint8_t *e=a+446+i*16;
        uint32_t start=u32_le(e+8), n=u32_le(e+12);
        if (!e[4]) continue;
        if (e[4]==0xee) {
            d->protective_start=start;
            d->protective_size=n;
            d->expected_size=total-1>UINT32_MAX ? UINT32_MAX : (uint32_t)(total-1);
            d->protective_mismatch=start!=1 || n!=d->expected_size;
            if (start!=1 || !n) return "invalid protective MBR range";
            /* Some disks have stale or saturated protective lengths. Read
             * both GPTs at the device boundaries for inventory only. Never
             * use this MBR length for I/O or allow a home on such a disk. */
            ++protective;
            continue;
        }
        if (!start || start>=total || n>total-start ||
            insert_region(d,(DiskRegion){.base_lba=start,.sectors=n,.number=i+1,.home=e[4]==0x83}))
            return "invalid MBR ranges";
    }
    if (!protective) return NULL;
    if (protective!=1 || d->count || total<68) return "ambiguous protective MBR";
    d->format=GPT_DISK;
    if (read(kind,1,1,a) || read(kind,total-1,1,b)) return "GPT header read failed";
    if (!valid_gpt_header(a,1,total-1) || !valid_gpt_header(b,total-1,1) ||
        u32_le(a+12)!=u32_le(b+12) || memcmp(a+40,b+40,32) || memcmp(a+80,b+80,12) || !memcmp(a+56,zero_id,16))
        return "GPT header mismatch or CRC";
    memcpy(d->guid,a+56,16);
    uint64_t first=u64_le(a+40), last=u64_le(a+48), primary=u64_le(a+72), backup=u64_le(b+72);
    uint32_t count=u32_le(a+80), size=u32_le(a+84), expected=u32_le(a+88);
    if (!count || count>MAX_DISK_REGIONS || (size!=128 && size!=256 && size!=512))
        return "unsupported GPT dimensions";
    uint32_t bytes=count*size, blocks=(bytes+511)/512;
    if (first<34 || last<first || last>total-34 || primary<2 || primary>=first ||
        blocks>first-primary || backup<=last || backup>=total-1 || blocks>total-1-backup)
        return "invalid GPT bounds";
    uint32_t crc=UINT32_MAX;
    for (unsigned i=0; i<blocks; ++i) {
        unsigned n=bytes>512 ? 512 : bytes;
        if (read(kind,primary+i,1,a) || read(kind,backup+i,1,b)) return "GPT entry read failed";
        if (memcmp(a,b,n)) return "GPT copies differ";
        crc=crc_step(crc,a,n);
        bytes-=n;
        for (unsigned j=0; j<n; j+=size) {
            const uint8_t *e=a+j;
            if (!memcmp(e,zero_id,16)) continue;
            uint64_t start=u64_le(e+32), end=u64_le(e+40);
            if (start<first || end<start || end>last || !memcmp(e+16,zero_id,16))
                return "invalid GPT partition";
            DiskRegion r={.base_lba=start,.sectors=end-start+1,.number=(512*i+j)/size+1,
                          .home=!d->protective_mismatch && !memcmp(e,home_type,16) && !(u64_le(e+48)&(UINT64_C(1)<<60))};
            memcpy(r.id,e+16,16);
            memcpy(r.type,e,16);
            r.attributes=u64_le(e+48);
            if (insert_region(d,r)) return "overlap or duplicate GPT ID";
        }
    }
    return ~crc==expected ? NULL : "GPT array CRC";
}
#endif
