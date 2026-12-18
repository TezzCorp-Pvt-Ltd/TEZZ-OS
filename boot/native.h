/* Exact Setup layout. Bind records to both the disk and all five partitions. */
#ifndef TEZZ_NATIVE_H
#define TEZZ_NATIVE_H
#include "../drivers/disk_layout.h"
typedef struct {
    uint64_t lba[5];
    uint8_t disk[16], part[5][16];
} NativeMap;
static int native_map(const DiskLayout *layout, uint64_t base, NativeMap *out) {
    static const uint8_t efi[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
    static const unsigned mib[]={0,512,2560,4608,5632};
    if (layout->format!=GPT_DISK || layout->protective_mismatch || !base || base%2048) return 0;
    memcpy(out->disk,layout->guid,16);
    for (unsigned i=0;i<5;i++) {
        uint8_t type[16];
        memcpy(type,i?home_type:efi,16);
        if (i && i<4) type[0]=0x10+i;
        out->lba[i]=base+mib[i]*2048;
        unsigned j=0;
        while (j<layout->count && layout->entries[j].base_lba!=out->lba[i]) ++j;
        if (j==layout->count) return 0;
        const DiskRegion *r=&layout->entries[j];
        if (r->attributes || memcmp(r->type,type,16) ||
            (i<4 ? r->sectors!=(mib[i+1]-mib[i])*2048 : r->sectors<65536)) return 0;
        memcpy(out->part[i],r->id,16);
    }
    return 1;
}
#endif
