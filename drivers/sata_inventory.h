/* Included by storage.c. Probe only during normal boot, before any mount.
 * Reading the report later (including via SSH) never advances the disk cursor. */
enum { MAX_SATA = 16 };
typedef struct {
    SataDisk disk;
    DiskLayout layout;
    const char *issue;
} SataReport;
static SataReport sata[MAX_SATA];
static unsigned drive_count, candidates;
static SataReport *selected;
static DiskRegion home;
static DiskLayout scratch_layout;
static const char *selection_issue = "";
static int probed;

static uint64_t home_limit(const uint8_t *b, uint64_t sectors) {
    uint32_t span=u32_le(b+12);
    if (u32_le(b+16)!=512 || u32_le(b+20)!=crc32_ieee(b,20)) return 0;
    if (!memcmp(b,"TZFSVOL1",8) && u32_le(b+8)==1 && span==2049 && sectors>=4099) return 4099;
    if (!memcmp(b,"TZFSVOL2",8) && u32_le(b+8)==2 && span>=2049 && span<=32767 &&
        1+2*span<=sectors) return 1+2*span;
    if (!memcmp(b,"TZFSVOL3",8) && u32_le(b+8)==3 && span>=65536 && span<=sectors)
        return span;
    return 0;
}

static int marked(const DiskRegion *r, int kind) {
    uint8_t block[512];
    return r->home && r->sectors>=4099 && !raw_read(kind,r->base_lba,1,block) &&
           (!memcmp(block,"TZFSVOL1",8) || !memcmp(block,"TZFSVOL2",8) || !memcmp(block,"TZFSVOL3",8));
}

int64_t TEZZ_ABI tezz_storage_probe(void) {
    if (probed) return drive_count;
    probed=1;
    while (tezz_ahci_next()>0) {
        if (drive_count>=MAX_SATA) {
            selection_issue="SATA inventory limit reached";
            continue;
        }
        SataReport *s=&sata[drive_count++];
        s->disk=*tezz_ahci_current();
        s->issue=s->disk.logical!=512 ? "unsupported logical sector" :
            read_layout(&s->layout,1,s->disk.sectors,raw_read);
        if (s->issue) continue;
        for (unsigned i=0; i<s->layout.count; ++i) {
            DiskRegion *r=&s->layout.entries[i];
            if (!marked(r,1)) continue;
            ++candidates;
            selected=s;
            home=*r;
        }
    }
    if (candidates>1) selection_issue="Multiple SATA homes, selection blocked";
    if (selected && !selected->disk.serial[0]) selection_issue="Missing SATA serial";
    if (selected) for (unsigned i=0; i<drive_count; ++i) {
        SataReport *s=&sata[i];
        if (s==selected) continue;
        if (!memcmp(s->disk.serial,selected->disk.serial,20) ||
            (selected->layout.format==GPT_DISK && !memcmp(s->layout.guid,selected->layout.guid,16)))
            selection_issue="Duplicate SATA identity";
    }
    return drive_count;
}

static int same_home(void) {
    if (!selected || *selection_issue || tezz_ahci_verify(&selected->disk) ||
        read_layout(&scratch_layout,1,selected->disk.sectors,raw_read) ||
        scratch_layout.format!=selected->layout.format ||
        memcmp(scratch_layout.guid,selected->layout.guid,16)) return 0;
    for (unsigned i=0; i<scratch_layout.count; ++i) {
        DiskRegion *r=&scratch_layout.entries[i];
        if (r->number==home.number && r->base_lba==home.base_lba && r->sectors==home.sectors &&
            !memcmp(r->id,home.id,16) && r->home) {
            uint8_t volume[512];
            return !raw_read(1,r->base_lba,1,volume) && home_limit(volume,r->sectors)!=0;
        }
    }
    return 0;
}

const char *TEZZ_ABI tezz_sata_text(int64_t drive, int64_t field) {
    if (drive<0) return *selection_issue ? selection_issue : tezz_ahci_error();
    if ((uint64_t)drive>=drive_count) return "";
    SataReport *s=&sata[drive];
    if (!field) return s->disk.model;
    if (s->issue) return s->issue;
    if (s->layout.protective_mismatch) return "GPT verified, protective size mismatch, read-only";
    return s->layout.format==GPT_DISK ? "GPT verified" : s->layout.format==MBR_DISK ? "MBR" : "raw";
}

int64_t TEZZ_ABI tezz_sata_info(int64_t drive, int64_t field, int64_t entry) {
    if (drive<0) return drive_count;
    if ((uint64_t)drive>=drive_count) return 0;
    SataReport *s=&sata[drive];
    switch (field) {
        case 0: return s->disk.controller;
        case 1: return s->disk.port;
        case 2: return s->disk.logical;
        case 3: return s->disk.logical && s->disk.sectors<=UINT64_MAX/s->disk.logical ?
                       s->disk.sectors*s->disk.logical/1048576 : 0;
        case 4: return s->disk.rotation;
        case 5: return s->issue ? 0 : s->layout.count;
        case 6: return s==selected && active_kind==1 && !*selection_issue;
        case 10: return s->layout.protective_mismatch;
        case 11: return s->layout.protective_start;
        case 12: return s->layout.protective_size;
        case 13: return s->layout.expected_size;
    }
    if (s->issue || (uint64_t)entry>=s->layout.count) return 0;
    DiskRegion *r=&s->layout.entries[entry];
    if (field==7) return r->number;
    if (field==8) return r->base_lba;
    if (field==9) return r->sectors;
    return 0;
}
