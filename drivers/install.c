/* Local Setup only. There is deliberately no API accepting a destination LBA.
 * Freeze a plan against the boot inventory and publish partitions last. */
#include "../boot/update.h"
#include "ahci.h"
#include "disk_layout.h"
#define ABI __attribute__((ms_abi))
extern int64_t ABI tezz_usb_msc_read(int64_t,int64_t,void *);
extern int64_t ABI tezz_ahci_read(int64_t,int64_t,void *);
extern int64_t ABI tezz_ahci_write(int64_t,int64_t,void *);
extern int64_t ABI tezz_ahci_flush(void);
extern int64_t ABI pmem__alloc_pages(int64_t);
extern int64_t ABI pmem__free_n(int64_t,int64_t);
extern int64_t ABI vmem__phys_to_virt(int64_t);
extern int64_t ABI serial__log(const char *,const char *);
extern const SataDisk *tezz_install_target(unsigned, int);
extern int tezz_install_same_layout(unsigned, const DiskLayout *);
extern uint64_t tezz_install_source(void);
extern int64_t ABI tezz_sata_info(int64_t,int64_t,int64_t);
extern const char *ABI tezz_sata_text(int64_t,int64_t);

enum { MIB=2048, FIXED=5632*MIB, MINIMUM=FIXED+32*MIB, STEP=512,
       SLOT_BYTES=SLOT_SECTORS*512, PAGES=2*SLOT_BYTES/4096, FAT_START=2080, EFI_FILE=2104 };
static const uint8_t esp[16]={0x28,0x73,0x2a,0xc1,0x1f,0xf8,0xd2,0x11,0xba,0x4b,0,0xa0,0xc9,0x3e,0xc9,0x3b};
static const unsigned offsets[]={0,512*MIB,2560*MIB,4608*MIB,FIXED};
static const char *names[]={"TEZZOS EFI","TEZZOS System A","TEZZOS System B","TEZZOS Recovery","TEZZOS Data"};
typedef struct {
    uint8_t mbr[512], head[512], table[16384], mirror[16384], tail[512];
} Maps;
_Static_assert(sizeof(Maps)==67*512 && offsetof(Maps,mirror)==34*512,"GPT snapshot");
static Maps original, proposed;
static DiskLayout layout;
static SataDisk disk;
static uint64_t floor_seq, start, end, lba[5], seed;
static unsigned drive, repair, gaps, stage, progress, package_blocks, loader_blocks;
enum { FREE_SPACE, REPAIR, REPLACE_GPT };
static int planned, published, replace;
static char erase_word[16], erase_prompt[48];
static int64_t pages;
static uint8_t *package, *loader;
static uint8_t fat[EFI_FILE*512], data[262*512], check[STEP*512], empty[512];
static char user[17], description[96], range[96];
static const char *status="Select a disk";
static char *append(char *out,const char *s) {
    while (*s) *out++=*s++;
    *out=0;
    return out;
}
static char *dec(char *out,uint64_t n) {
    if (n>=10) out=dec(out,n/10);
    *out++='0'+n%10;
    *out=0;
    return out;
}
static void le16(uint8_t *b,uint16_t x) { memcpy(b,&x,2); }
static void le32(uint8_t *b,uint32_t x) { memcpy(b,&x,4); }
static void le64(uint8_t *b,uint64_t x) { memcpy(b,&x,8); }
static int read_disk(int k,int64_t sector,int64_t n,void *p) {
    (void)k;
    return tezz_ahci_read(sector,n,p);
}
static int maps(Maps *m) {
    return tezz_ahci_read(0,34,m) || tezz_ahci_read(disk.sectors-33,33,(uint8_t *)m+34*512);
}
static int guard(void) {
    return floor_seq && tezz_install_target(drive,replace) && !tezz_ahci_verify(&disk) &&
           tezz_install_source()==floor_seq;
}
static int fail(const char *why) {
    planned=stage=0;
    if (pages>0) pmem__free_n(pages,PAGES);
    pages=0;
    status=why;
    serial__log("Setup",why);
    return -1;
}
int64_t tezz_install_count(void) { return tezz_sata_info(-1,0,0); }
const char *tezz_install_label(int64_t field,int64_t index) {
    if (field==5) return erase_prompt;
    if (field==4) {
        char *s=append(dec(append(description,"Disk "),drive+1),"   S/N ");
        append(s,disk.serial);
        return description;
    }
    if (field==1) return range;
    if (field==2) return status;
    if (field==3) return tezz_sata_text(index,1);
    if (!tezz_install_count()) return "No SATA disk detected";
    char *s=append(dec(append(description,"Disk "),index+1),"  ");
    s=append(dec(s,tezz_sata_info(index,3,0))," MiB  ");
    const char *model=tezz_sata_text(index,0);
    for (int i=0;i<16 && model[i];i++) *s++=model[i];
    *s=0;
    return description;
}
static void type(uint8_t *p,unsigned i) {
    memcpy(p,i?home_type:esp,16);
    if (i && i<4) p[0]=0x10+i;
}
static int find_install(void) {
    for (unsigned i=0;i<layout.count;i++) {
        if (!layout.entries[i].home) continue;
        uint64_t base=layout.entries[i].base_lba;
        if (base<FIXED || layout.entries[i].sectors<32*MIB) return 0;
        start=base-FIXED;
        end=base+layout.entries[i].sectors;
        unsigned found=0;
        for (unsigned j=0;j<layout.count;j++) {
            DiskRegion *r=&layout.entries[j];
            uint8_t *p=original.table+128*(r->number-1);
            for (unsigned k=0;k<5;k++) {
                uint8_t id[16];
                type(id,k);
                if (r->base_lba!=start+offsets[k] || memcmp(p,id,16) || u64_le(p+48)) continue;
                if (k<4 && r->sectors!=offsets[k+1]-offsets[k]) return 0;
                for (unsigned t=0;names[k][t];t++)
                    if (p[56+t*2]!=names[k][t] || p[57+t*2]) return 0;
                found++;
            }
        }
        return found==5;
    }
    return 0;
}
static void consider(uint64_t a,uint64_t b,unsigned choice) {
    a=(a+MIB-1)&~(uint64_t)(MIB-1);
    b-=b%MIB;
    if (b<=a || b-a<MINIMUM) return;
    if (choice==gaps++) { start=a; end=b; }
}
int64_t tezz_install_plan(int64_t index,int64_t choice,int64_t mode) {
    if (stage) return -1;
    planned=0;
    range[0]=0;
    if (published) return fail("Restart before another installation");
    if (index<0 || index>=tezz_install_count() || choice<0 || choice>128)
        return fail("No suitable SATA target");
    drive=index;
    if (mode<FREE_SPACE || mode>REPLACE_GPT || (mode!=FREE_SPACE && choice))
        return fail("Invalid install mode");
    repair=mode==REPAIR;
    replace=mode==REPLACE_GPT;
    floor_seq=tezz_install_source();
    if (!floor_seq) return fail("Boot the signed installer USB");
    const SataDisk *target=tezz_install_target(drive,replace);
    if (!target) return fail("Read-only or ambiguous disk");
    disk=*target;
    if (disk.sectors<MINIMUM+MIB+33) return fail("Need at least 5666 MiB");
    if (tezz_ahci_reselect(&disk) || !guard()) return fail("Disk changed or unavailable");
    if (maps(&proposed)) return fail("Cannot read partition map");
    const char *issue=read_layout(&layout,1,disk.sectors,read_disk);
    if (issue || (!replace && layout.protective_mismatch) ||
        (replace && !tezz_install_same_layout(drive,&layout)) || maps(&original) ||
        memcmp(&original,&proposed,sizeof original)) return fail("Cannot validate partition map");
    if (replace && layout.format!=GPT_DISK) return fail("Erase requires a verified GPT disk");
    if (layout.format==RAW_DISK) {
        for (unsigned i=0;i<sizeof original;i++)
            if (((uint8_t *)&original)[i]) return fail("Unrecognized disk contents");
    } else if (layout.format!=GPT_DISK || u32_le(original.head+12)!=92 ||
               u32_le(original.head+80)!=128 || u32_le(original.head+84)!=128 ||
               u64_le(original.head+72)!=2 || u64_le(original.tail+72)!=disk.sectors-33)
        return fail("Requires blank disk or standard GPT");
    gaps=0;
    if (replace) {
        /* Never derive new bounds from the obsolete protective MBR. */
        consider(34,disk.sectors-33,0);
        if (!gaps) return fail("Disk too small");
        dec(append(erase_word,"erase"),drive+1);
        append(append(append(erase_prompt,"Type "),erase_word)," to erase this disk");
    } else if (repair) {
        if (!find_install()) return fail("No matching TEZZOS layout");
        gaps=1;
    } else {
        if (layout.count>123) return fail("Need five free GPT entries");
        for (unsigned i=0;i<layout.count;i++) {
            if (layout.entries[i].home) return fail("Existing data volume. Use Repair");
            for (unsigned j=i;j && layout.entries[j].base_lba<layout.entries[j-1].base_lba;j--) {
                DiskRegion tmp=layout.entries[j-1];
                layout.entries[j-1]=layout.entries[j];
                layout.entries[j]=tmp;
            }
        }
        uint64_t a=layout.format==RAW_DISK?34:u64_le(original.head+40);
        for (unsigned i=0;i<layout.count;i++) {
            consider(a,layout.entries[i].base_lba,choice);
            a=layout.entries[i].base_lba+layout.entries[i].sectors;
        }
        consider(a,layout.format==RAW_DISK?disk.sectors-33:u64_le(original.head+48)+1,choice);
        if (choice>=gaps) return fail("No free range of 5664 MiB");
    }
    for (unsigned i=0;i<5;i++) lba[i]=start+offsets[i];
    char *s=append(range,replace?"Erase ":repair?"Repair ":layout.format==RAW_DISK?"New GPT ":"Free ");
    s=append(dec(s,start/MIB)," - ");
    s=append(dec(s,end/MIB)," MiB   Data ");
    append(dec(s,(end-start-FIXED)/MIB)," MiB");
    status="Target selected";
    planned=1;
    return gaps;
}
static void guid(uint8_t *out) {
    uint8_t hash[32];
    ++seed;
    update_hash(&seed,sizeof seed,hash);
    memcpy(out,hash,16);
    out[7]=(out[7]&15)|0x40;
    out[8]=(out[8]&63)|0x80;
}
static void build_gpt(void) {
    if (replace) memset(&proposed,0,sizeof proposed);
    else proposed=original;
    seed=__builtin_ia32_rdtsc() ^ disk.sectors ^ u64_le((uint8_t *)disk.serial);
    uint8_t *h=proposed.head, *t=proposed.tail;
    if (replace || layout.format==RAW_DISK) {
        uint8_t *m=proposed.mbr;
        m[450]=0xee; m[448]=2;
        memset(m+451,255,3);
        le32(m+454,1);
        le32(m+458,disk.sectors-1>UINT32_MAX?UINT32_MAX:disk.sectors-1);
        le16(m+510,0xaa55);
        memcpy(h,"EFI PART",8);
        le32(h+8,65536); le32(h+12,92);
        le64(h+24,1); le64(h+32,disk.sectors-1);
        le64(h+40,34); le64(h+48,disk.sectors-34);
        guid(h+56);
        le64(h+72,2); le32(h+80,128); le32(h+84,128);
        memcpy(t,h,92);
        le64(t+24,disk.sectors-1); le64(t+32,1); le64(t+72,disk.sectors-33);
    }
    unsigned k=0;
    for (unsigned i=0;i<128 && k<5;i++) {
        uint8_t *e=proposed.table+i*128;
        if (memcmp(e,zero_id,16)) continue;
        memset(e,0,128);
        type(e,k); guid(e+16); le64(e+32,lba[k]);
        le64(e+40,(k==4?end:lba[k+1])-1);
        for (unsigned j=0;names[k][j];j++) e[56+2*j]=names[k][j];
        k++;
    }
    memcpy(proposed.mirror,proposed.table,16384);
    uint32_t crc=crc32_ieee(proposed.table,16384);
    le32(h+88,crc); le32(t+88,crc);
    le32(h+16,0); le32(t+16,0);
    le32(h+16,crc32_ieee(h,92)); le32(t+16,crc32_ieee(t,92));
}

static void dirent(uint8_t *p,const char *name,unsigned cluster,uint32_t length) {
    memcpy(p,name,11);
    p[11]=length?32:16;
    le16(p+26,cluster); le32(p+28,length);
}
static void build_fat(uint32_t size) {
    memset(fat,0,sizeof fat);
    memcpy(fat,"\xeb\x58\x90TEZZOS  ",11);
    le16(fat+11,512); fat[13]=8; le16(fat+14,32); fat[16]=2;
    fat[21]=248; le16(fat+24,63); le16(fat+26,255); le32(fat+28,start);
    le32(fat+32,512*MIB); le32(fat+36,1024); le32(fat+44,2);
    le16(fat+48,1); le16(fat+50,6);
    fat[64]=128; fat[66]=41; le32(fat+67,crc32_ieee(loader,size));
    memcpy(fat+71,"NO NAME    FAT32   ",19);
    le16(fat+510,0xaa55);
    BootRecord record={.magic="TZBOOT01",.generation=1,.active=1,.installed=1,
                       .high=floor_seq,.sequence={floor_seq,0}};
    memcpy(record.pad,"TZGPT001",8);
    memcpy(record.pad+8,proposed.head+56,16);
    for (unsigned j=0;j<128;j++) {
        uint8_t *e=proposed.table+j*128;
        if (!memcmp(e,zero_id,16)) continue;
        for (unsigned i=0;i<5;i++) if (u64_le(e+32)==lba[i])
            memcpy(record.pad+24+16*i,e+16,16);
    }
    memcpy(record.id,record.pad+24+64,16);
    record.crc=record_crc(&record);
    memcpy(fat+16*512,&record,512);
    memcpy(fat+24*512,&record,512);
    uint8_t *info=fat+512;
    le32(info,0x41615252); le32(info+484,0x61417272);
    le32(info+488,UINT32_MAX); le32(info+492,UINT32_MAX);
    le16(info+510,0xaa55);
    memcpy(fat+3072,fat,1024);
    uint8_t *f=fat+32*512;
    le32(f,0x0ffffff8);
    for (unsigned i=1;i<5;i++) le32(f+4*i,0x0fffffff);
    unsigned last=4+(size+4095)/4096;
    for (unsigned i=5;i<=last;i++) le32(f+4*i,i==last?0x0fffffff:i+1);
    memcpy(f+1024*512,f,1024*512);
    uint8_t *root=fat+FAT_START*512, *efi=root+4096, *boot=efi+4096;
    dirent(root,"EFI        ",3,0);
    dirent(efi,".          ",3,0); dirent(efi+32,"..         ",0,0);
    dirent(efi+64,"BOOT       ",4,0);
    dirent(boot,".          ",4,0); dirent(boot+32,"..         ",3,0);
    dirent(boot+64,"BOOTX64 EFI",5,size);
}
static void profile(unsigned i,const char *name,const char *content) {
    uint8_t *p=data+1024+64*i;
    p[2]=content?1:2; p[3]=strlen(name);
    le16(p+8,content?0600:0700);
    le32(p+12,1000); memcpy(p+16,name,p[3]);
    if (content) {
        unsigned n=strlen(content);
        le32(p+4,n); le32(p+48,259+i);
        memcpy(data+(259+i)*512,content,n);
        le32(p+52,crc32_ieee((const uint8_t *)content,n));
    }
}
static void build_data(unsigned region,unsigned keyboard) {
    memset(data,0,sizeof data);
    memcpy(data,"TZFSVOL3",8); le32(data+8,3);

    le32(data+16,512); le32(data+20,crc32_ieee(data,20));
    char prefs[]="TZ20" "030";
    prefs[4]+=region;
    profile(0,".tezz-user",user);
    profile(1,".tezz-settings",prefs);
    profile(2,".tezz-keyboard",keyboard?"uk":"us");
    profile(3,user,NULL);
    uint8_t *h=data+512;
    memcpy(h,"TZFSSNP3",8); le64(h+8,1); le32(h+16,3); le32(h+20,4);
    le32(h+24,crc32_ieee(h+512,256)); le32(h+28,crc32_ieee(h,28));
}
int64_t tezz_install_account(const char *name,int64_t region,int64_t keyboard) {
    if (stage || region<0 || region>3 || keyboard<0 || keyboard>1) return 0;
    user[0]=0;
    unsigned n=strlen(name);
    if (!n || n>16 || (n==4 && !memcmp(name,"root",4))) return 0;
    for (unsigned i=0;i<n;i++)
        if ((name[i]<'a'||name[i]>'z') && (!i || name[i]<'0'||name[i]>'9')) return 0;
    memcpy(user,name,n+1);
    build_data(region,keyboard);
    return 1;
}
int64_t tezz_install_cancel(void) {
    if (!stage) planned=user[0]=0;
    return 0;
}
int64_t tezz_install_begin(const char *confirm) {
    if (stage) return -1;
    const char *word=replace?erase_word:repair?"repair":"install";
    if (!planned || (!repair && !user[0]) || strlen(confirm)!=strlen(word) ||
        memcmp(confirm,word,strlen(word))) return 0;
    planned=0;
    if (!guard() || maps(&proposed) || memcmp(&original,&proposed,sizeof original))
        return fail("Disk or USB changed");
    pages=pmem__alloc_pages(PAGES);
    if (pages<=0) return fail("Need 12 MiB contiguous RAM");
    package=(uint8_t *)(uintptr_t)vmem__phys_to_virt(pages);
    loader=package+SLOT_BYTES;
    progress=0;
    stage=1;
    status="Authenticating installer";
    serial__log("Setup",status);
    return 1;
}
static int verified(uint64_t sector,unsigned n,uint8_t *src,int write) {
    if (!n || n>STEP || sector>=disk.sectors || n>disk.sectors-sector || !guard()) return 0;
    if (write && (tezz_ahci_write(sector,n,src) || tezz_ahci_flush())) return 0;
    return !tezz_ahci_read(sector,n,check) && !memcmp(src,check,n*512);
}
static int advance(const char *next) {
    ++stage;
    progress=0;
    status=next;
    serial__log("Setup",status);
    return 1;
}
/* One bounded batch per desktop tick. Each write is flushed and compared
 * with the signed source or generated filesystem before advancing. */
int64_t tezz_install_step(int64_t discharging) {
    if (!stage) return 0;
    if (discharging) return fail("AC lost. Installation stopped");
    Package *p=(Package *)package;
    uint8_t hash[32];
    if (stage==1) {
        if (!guard() || tezz_usb_msc_read(ESP_START+32,1,p) || !signed_header(p) ||
            p->sequence!=floor_seq || memcmp(p->reserved,"TZSET001",8))
            return fail("Invalid installer signature or USB");
        uint32_t bytes=u32_le(p->reserved+8);
        if (bytes<512 || bytes>SLOT_BYTES) return fail("Invalid EFI size");
        package_blocks=1+(p->size+511)/512;
        loader_blocks=(bytes+511)/512;
        advance("Reading signed kernel");
        progress=1;
        return 1;
    }
    if (stage==2 || stage==3) {
        unsigned n=(stage==2?package_blocks:loader_blocks)-progress;
        if (n>STEP) n=STEP;
        if (tezz_usb_msc_read(ESP_START+slot_sector(stage-1)+progress,n,
                              (stage==2?package:loader)+progress*512))
            return fail("USB read failed");
        progress+=n;
        if (stage==2 && progress==package_blocks) return advance("Reading EFI loader");
        if (stage==3 && progress==loader_blocks) {
            uint32_t bytes=u32_le(p->reserved+8);
            update_hash(loader,bytes,hash);
            if (!image_matches(p,package+512) || memcmp(hash,p->reserved+12,32) ||
                memcmp(loader,"MZ",2) || u32_le(loader+60)>bytes-6 ||
                memcmp(loader+u32_le(loader+60),"PE\0\0\x64\x86",6))
                return fail("Damaged kernel or EFI loader");
            memset(package+512+p->size,0,package_blocks*512-512-p->size);
            memset(loader+bytes,0,loader_blocks*512-bytes);
            if (!guard() || maps(&proposed) || memcmp(&original,&proposed,sizeof original))
                return fail("Target changed before write");
            if (!repair) build_gpt();
            build_fat(bytes);
            if (repair) {
                /* Boot state changes after installation. Keep both records
                 * intact and never overwrite a newer A or a pending trial. */
                BootRecord a,b;
                NativeMap map;
                if (!native_map(&layout,start,&map) ||
                    tezz_ahci_read(start+16,1,&a) || tezz_ahci_read(start+24,1,&b))
                    return fail("Cannot verify native boot records");
                BootRecord *current=newest(&a,&b);
                if (!native_record(current,&map) || current->pending ||
                    current->sequence[0]!=floor_seq)
                    return fail("Repair needs factory A and no trial");
                memcpy(fat+16*512,&a,512);
                memcpy(fat+24*512,&b,512);
            }
            return advance(repair?"Checking recovery":"Writing recovery");
        }
        return 1;
    }
    /* Repair requires an exact signed recovery match and an unchanged FAT
     * layout before it can restore the fallback boot file or System A. */
    if (stage>=4 && stage<=7) {
        unsigned count=stage==5?EFI_FILE:stage==6?loader_blocks:package_blocks;
        uint64_t at=stage==4?lba[3]:stage==5?start:stage==6?start+EFI_FILE:lba[1];
        uint8_t *src=stage==5?fat:stage==6?loader:package;
        unsigned n=count-progress;
        if (n>STEP) n=STEP;
        if (!verified(at+progress,n,src+progress*512,!repair || stage>=6))
            return fail(repair?"Recovery or EFI mismatch / I/O":"Disk changed or readback failed");
        progress+=n;
        if (progress<count) return 1;
        if (stage==4) return advance(repair?"Checking EFI filesystem":"Creating EFI filesystem");
        if (stage==5) return advance(repair?"Restoring EFI boot file":"Writing EFI boot file");
        if (stage==6) return advance(repair?"Restoring System A":"Writing System A");
        return advance(repair?"Verifying repair":"Creating TEZZFS and user");
    }
    if (stage==8 && !repair) {
        le32(data+12,end-lba[4]>UINT32_MAX?UINT32_MAX:(uint32_t)(end-lba[4]));
        le32(data+20,crc32_ieee(data,20));
        if (!verified(lba[2],1,empty,1) ||
            !verified(lba[4],262,data,1)) return fail("Data readback failed");
        return advance("Publishing partition map");
    }
    if (stage==9) {
        if (maps((Maps *)check) || memcmp(check,&original,sizeof original))
            return fail("Partition map changed");
        published=1;
        if (!verified(disk.sectors-33,33,(uint8_t *)&proposed+34*512,1) ||
            !verified(2,32,proposed.table,1) || !verified(1,1,proposed.head,1) ||
            ((replace || layout.format==RAW_DISK) && !verified(0,1,proposed.mbr,1)))
            return fail("GPT write failed. Check disk");
        return advance("Verifying boot layout");
    }
    if (!guard() || read_layout(&layout,1,disk.sectors,read_disk) ||
        layout.protective_mismatch || (replace && layout.count!=5) ||
        maps(&original) || memcmp(&original,&proposed,sizeof original) ||
        !find_install() || !verified(start+EFI_FILE,1,loader,0) || !verified(lba[1],1,package,0))
        return fail("Boot layout verification failed");
    pmem__free_n(pages,PAGES);
    pages=stage=0;
    status=repair?"System A restored and verified":"Installation verified";
    serial__log("Setup",status);
    return 0;
}
