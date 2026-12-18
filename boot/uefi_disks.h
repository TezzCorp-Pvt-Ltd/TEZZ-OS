/* Read firmware metadata before ExitBootServices. Never open a disk for I/O.
 * Pass only plain text to the kernel. No firmware pointers survive the handoff. */
typedef struct {
    uint32_t id;
    uint8_t removable, present, partition, readonly, caching;
    uint32_t block_size, align;
    uint64_t last;
} BlockMedia;
typedef struct { uint64_t revision; BlockMedia *media; } BlockIo;
typedef struct DiskInfo DiskInfo;
struct DiskInfo {
    EfiGuid interface;
    EfiReserved inquiry;
    EfiStatus (*identify)(DiskInfo *, void *, uint32_t *);
};
_Static_assert(offsetof(BlockMedia,last)==24, "EFI_BLOCK_IO_MEDIA");
static const EfiGuid block_id = {0x964e5b21,0x6459,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const EfiGuid path_id = {0x09576e91,0x6d3f,0x11d2,{0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const EfiGuid disk_id = {0xd432a67f,0x14dc,0x484b,{0xb3,0xbb,0x3f,2,0x91,0x84,0x93,0x27}};
static const EfiGuid ide_id = {0x5e948fe3,0x26d3,0x42b5,{0xaf,0x17,0x61,2,0x87,0x18,0x8d,0xec}};
static const EfiGuid ahci_id = {0x9e498932,0x4abc,0x45af,{0xa3,0x4d,2,0x47,0x78,0x7b,0xe7,0xc6}};

static int same_guid(const EfiGuid *a,const EfiGuid *b) {
    for (unsigned i=0;i<sizeof(*a);++i)
        if (((const uint8_t *)a)[i]!=((const uint8_t *)b)[i]) return 0;
    return 1;
}

static const char *disk_bus(const uint8_t *p) {
    const char *bus="Block";
    for (unsigned n=0;p && n<64 && p[0]!=0x7f;++n) {
        unsigned size=p[2]+256u*p[3];
        if (size<4 || size>4096) break;
        if (p[0]==3) switch (p[1]) {
            case 1: bus="ATA"; break;
            case 2: bus="SCSI"; break;
            case 5: case 15: case 16: return "USB";
            case 18: bus="SATA"; break;
            case 23: bus="NVMe"; break;
            case 26: bus="SD"; break;
            case 29: bus="eMMC"; break;
        }
        p+=size;
    }
    return bus;
}

static char *disk_detail(DiskInfo *info,char *out) {
    static _Alignas(8) uint8_t raw[512];
    if (!info || !info->identify) return out;
    int ata=same_guid(&info->interface,&ide_id) || same_guid(&info->interface,&ahci_id);
    /* NVMe DiskInfo may return namespace data, which lacks a model field. */
    if (!ata) return out;
    uint32_t bytes=sizeof raw;
    if (info->identify(info,raw,&bytes) || bytes!=sizeof raw) return out;
    if (!(raw[1]&0x80)) {
        unsigned rpm=raw[434]+256u*raw[435];
        const char *kind=rpm==1?" SSD":rpm>=0x401 && rpm<0xffff?" HDD":"";
        while (*kind) *out++=*kind++;
    }
    char *start=out;
    *out++=' ';
    for (unsigned i=0;i<40;i++) {
        unsigned c=raw[54+(i^1)];
        *out++=c>=32 && c<127?(char)c:' ';
    }
    while (out>start && out[-1]==' ') --out;
    return out;
}

static char *disk_number(char *out,uint64_t number) {
    char digits[20];
    unsigned n=0;
    do { digits[n++]='0'+number%10; number/=10; } while (number);
    while (n) *out++=digits[--n];
    return out;
}

/* Fast boot may only connect the device holding the boot application.
 * Bind storage controllers only, without recursively mounting partitions. */
typedef struct PciIo PciIo;
struct PciIo {
    EfiReserved poll[2], memory[2], io[2];
    EfiStatus (*read)(PciIo *, uint32_t, uint32_t, size_t, void *);
};
typedef EfiStatus (*ConnectController)(EfiHandle,EfiHandle *,void *,uint8_t);
static void storage_controllers(void) {
    static const EfiGuid pci_id={0x4cf5b200,0x68b8,0x4ca5,{0x9e,0xec,0xb2,0x3e,0x3f,0x50,2,0x9a}};
    EfiHandle *handles=0;
    size_t count=0;
    ConnectController connect=(ConnectController)boot->controller_services[0];
    if (!connect || boot->locate_handle_buffer(2,&pci_id,0,&count,&handles)) return;
    for (size_t i=0;i<count;i++) {
        PciIo *pci=0;
        uint8_t cls=0;
        if (!boot->handle_protocol(handles[i],&pci_id,(void **)&pci) && pci && pci->read &&
            !pci->read(pci,0,11,1,&cls) && cls==1)
            connect(handles[i],0,0,0);
    }
    if (handles) boot->free_pool(handles);
}

int64_t efi_disks(int64_t buffer) {
    EfiHandle *handles=0;
    size_t count=0;
    char *out=(char *)(uintptr_t)buffer;
    if (!out || !boot->locate_handle_buffer) return 0;
    storage_controllers();
    if (boot->locate_handle_buffer(2,&block_id,0,&count,&handles)) return 0;
    unsigned shown=0;
    /* Each row is below 128 bytes. The boot contract reserves 2048. */
    for (size_t i=0;i<count && shown<16;i++) {
        BlockIo *io=0;
        if (boot->handle_protocol(handles[i],&block_id,(void **)&io) || !io) continue;
        BlockMedia *m=io->media;
        if (!m || !m->present || m->partition || !m->block_size ||
            m->last>=UINT64_MAX/m->block_size) continue;
        uint8_t *path=0;
        if (boot->handle_protocol(handles[i],&path_id,(void **)&path)) path=0;
        const char *bus=disk_bus(path);
        *out++='#';
        out=disk_number(out,++shown);
        *out++=' ';
        while (*bus) *out++=*bus++;
        *out++=' ';
        out=disk_number(out,((m->last+1)*m->block_size)>>20);
        const char *unit=" MiB";
        while (*unit) *out++=*unit++;
        if (m->readonly) { *out++=' '; *out++='R'; *out++='O'; }
        DiskInfo *info=0;
        if (!boot->handle_protocol(handles[i],&disk_id,(void **)&info))
            out=disk_detail(info,out);
        *out++='\n';
    }
    *out=0;
    if (handles) boot->free_pool(handles);
    return shown;
}
