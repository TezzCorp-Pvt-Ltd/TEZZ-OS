#include "update.h"

typedef struct BootDisk BootDisk;
struct BootDisk {
    uint64_t revision;
    BlockMedia *media;
    EfiReserved reset;
    EfiStatus (*read)(BootDisk *,uint32_t,uint64_t,size_t,void *);
    EfiStatus (*write)(BootDisk *,uint32_t,uint64_t,size_t,void *);
    EfiStatus (*flush)(BootDisk *);
};
static BootSelection selection;
static _Alignas(4096) BootRecord first, second, trial;
static _Alignas(4096) Package header;
static _Alignas(4096) uint8_t bpb[512];

int memcmp(const void *a,const void *b,size_t n) {
    const uint8_t *p=a,*q=b;
    for (size_t i=0;i<n;i++) if (p[i]!=q[i]) return p[i]-q[i];
    return 0;
}
void *memmove(void *a,const void *b,size_t n) {
    uint8_t *p=a;
    const uint8_t *q=b;
    if ((uintptr_t)p>(uintptr_t)q) while(n) { --n; p[n]=q[n]; }
    else for (size_t i=0;i<n;i++) p[i]=q[i];
    return a;
}

/* Resolve the exact parent of the loaded ESP. Never select a disk by size. */
static NativeMap native;
static BootDisk *parent;
static DiskLayout native_layout;
static _Alignas(4096) uint8_t aligned_sector[512];
static int parent_read(int kind,int64_t sector,int64_t n,void *p) {
    (void)kind;
    if (n!=1 || parent->read(parent,parent->media->id,sector,512,aligned_sector)) return -1;
    memcpy(p,aligned_sector,512);
    return 0;
}
static int find_parent(EfiHandle device) {
    uint8_t *path=0;
    if (boot->handle_protocol(device,&path_id,(void **)&path) || !path) return 0;
    unsigned len=0;
    while (len<4096 && path[len]!=0x7f && path[len]!=4) {
        unsigned size=path[len+2]+256u*path[len+3];
        if (size<4 || size>4096-len) return 0;
        len+=size;
    }
    uint8_t *hd=path+len;
    if (!len || len>=4096 || hd[0]!=4 || hd[1]!=1 || hd[2]!=42 || hd[3] ||
        hd[40]!=2 || hd[41]!=2 || hd[42]!=0x7f) return 0;
    EfiHandle *handles=0;
    size_t count=0;
    if (boot->locate_handle_buffer(2,&block_id,0,&count,&handles)) return 0;
    parent=NULL;
    for (size_t i=0;i<count;i++) {
        BootDisk *d=0;
        uint8_t *p=0;
        if (boot->handle_protocol(handles[i],&block_id,(void **)&d) || !d || !d->media ||
            d->media->partition || !d->media->present || d->media->block_size!=512 ||
            d->media->align>4096 || d->media->last>=INT64_MAX ||
            boot->handle_protocol(handles[i],&path_id,(void **)&p) || !p) continue;
        unsigned j=0;
        while (j<len && p[j]!=0x7f) {
            unsigned size=p[j+2]+256u*p[j+3];
            if (size<4 || size>len-j || memcmp(p+j,path+j,size)) break;
            j+=size;
        }
        if (j!=len || p[j]!=0x7f || p[j+1]!=0xff) continue;
        if (parent) { parent=NULL; break; }
        parent=d;
    }
    if (handles) boot->free_pool(handles);
    return parent && !read_layout(&native_layout,1,parent->media->last+1,parent_read) &&
           native_map(&native_layout,u64_le(hd+8),&native) && !memcmp(hd+24,native.part[0],16);
}
static size_t read_slot(BootDisk *d,uint32_t id,const BootRecord *s,unsigned slot,
                        void *dest,size_t capacity) {
    if (!slot || slot>2) return 0;
    uint64_t sector=slot_sector(slot);
    if (selection.trial & NATIVE_BOOT) {
        d=parent;
        id=d->media->id;
        sector=native.lba[slot];
    }
    if (!slot || slot>2 || d->read(d,id,sector,512,&header) ||
        !signed_header(&header) || header.sequence!=s->sequence[slot-1] ||
        ((header.size+511u)&~511u)>capacity) return 0;
    for (unsigned at=0;at<header.size;at+=65536) {
        unsigned n=(header.size-at+511u)&~511u;
        if (n>65536) n=65536;
        if (d->read(d,id,sector+1+at/512,n,(uint8_t *)dest+at)) return 0;
    }
    return image_matches(&header,dest)?header.size:0;
}

static size_t choose_update(void *dest,size_t capacity) {
    EfiLoadedImage *loaded;
    BootDisk *d;
    if (boot->handle_protocol(image,&loaded_id,(void **)&loaded) ||
        boot->handle_protocol(loaded->device,&block_id,(void **)&d)) return 0;
    BlockMedia *m=d->media;
    if (!m || !m->partition || !m->present || m->block_size!=512 || m->align>4096) return 0;
    int internal=m->last==1048575;
    if (internal ? !find_parent(loaded->device) : m->last!=ESP_SIZE-1) return 0;
    uint32_t id=m->id;
    if (d->read(d,id,0,512,bpb) || memcmp(bpb+3,"TEZZOS  ",8) ||
        (bpb[14]+256u*bpb[15])!=(internal?32:RESERVED) ||
        d->read(d,id,16,512,&first) || d->read(d,id,24,512,&second)) return 0;
    BootRecord *s=newest(&first,&second);
    if (!s || (internal && !native_record(s,&native))) return 0;
    if (internal) selection.trial=NATIVE_BOOT;
    memcpy(selection.id,s->id,16);
    selection.generation=s->generation;
    if (s->pending && !m->readonly) {
        /* Disarm before jumping. A reset, watchdog, crash or bad ELF now
         * selects the last confirmed kernel, even without a working OS. */
        trial=*s;
        trial.generation++;
        trial.pending=0;
        trial.attempted=s->pending!=s->previous;
        trial.crc=record_crc(&trial);
        unsigned sector=record_sector(trial.generation);
        BootRecord *check=s==&first?&second:&first;
        if (!d->write(d,id,sector,512,&trial) && !d->flush(d) &&
            !d->read(d,id,sector,512,check) && !memcmp(check,&trial,512)) {
            selection.generation=trial.generation;
            size_t n=read_slot(d,id,s,s->pending,dest,capacity);
            if (n) {
                selection.slot=s->pending;
                selection.sequence=header.sequence;
                selection.trial|=1;
                return n;
            }
        }
    }
    unsigned slot=s->active;
    size_t n=read_slot(d,id,s,slot,dest,capacity);
    if (slot && !n) {
        slot=s->previous;
        n=read_slot(d,id,s,slot,dest,capacity);
    }
    if (internal && !n) {
        /* The recovery package has its own signed sequence. Never promote it. */
        if (parent->read(parent,parent->media->id,native.lba[3],512,&header) ||
            !signed_header(&header) || header.sequence>s->high ||
            ((header.size+511u)&~511u)>capacity) return 0;
        for (unsigned at=0;at<header.size;at+=65536) {
            unsigned bytes=(header.size-at+511u)&~511u;
            if (bytes>65536) bytes=65536;
            if (parent->read(parent,parent->media->id,native.lba[3]+1+at/512,bytes,(uint8_t *)dest+at)) return 0;
        }
        return image_matches(&header,dest)?header.size:0;
    }
    if (n) {
        selection.slot=slot;
        selection.sequence=header.sequence;
    }
    return n;
}
