/* USB and native GPT update backend. No raw target selection and no write to a mounted file. */
#include "../boot/update.h"
#define ABI __attribute__((ms_abi))
extern int64_t ABI tezz_usb_msc_read(int64_t,int64_t,void *);
extern int64_t ABI tezz_usb_msc_write(int64_t,int64_t,void *);
extern int64_t ABI tezz_usb_msc_flush(void);
extern int tezz_usb_finish_redundant_write(void);
extern int64_t ABI tezz_usb_readback_only(void);
extern int64_t ABI pmem__alloc_pages(int64_t);
extern int64_t ABI pmem__free_n(int64_t,int64_t);
extern int64_t ABI vmem__phys_to_virt(int64_t);
extern int64_t ABI serial__log(const char *,const char *);
extern const void *tezz_selection(void);
extern int tezz_update_media(void);
extern int tezz_find_home_again(void);
extern int64_t ABI vfs__adopt_empty_home(void);
extern int64_t ABI vfs__volume_status(void);

extern int tezz_native_map(NativeMap *);
extern int64_t ABI tezz_ahci_read(int64_t,int64_t,void *);
extern int64_t ABI tezz_ahci_write(int64_t,int64_t,void *);
extern int64_t ABI tezz_ahci_flush(void);
static NativeMap native;
static int internal;
static int available(void) {
    if (!internal) return tezz_update_media();
    NativeMap current;
    return tezz_native_map(&current) && !memcmp(&current,&native,sizeof current);
}
static int weak_barrier(void) { return !internal && tezz_usb_readback_only(); }
static int flush_media(void) { return internal?tezz_ahci_flush():tezz_usb_msc_flush(); }
static int transfer_slot(int write,uint64_t sector,unsigned n,void *buf) {
    if (internal) return write?tezz_ahci_write(sector,n,buf):tezz_ahci_read(sector,n,buf);
    return write?tezz_usb_msc_write(sector,n,buf):tezz_usb_msc_read(sector,n,buf);
}
static BootRecord state;
static BootSelection running;
static int ready, checked, restart;
static Package offer;
static unsigned char *buffer;
static int64_t physical, pages;
static unsigned received, written;
enum { CHUNK=768*1024 };
static char url[160];
static const char *setup_issue="USB home not mounted";
static int setup_blocked(const char *reason) {
    setup_issue=reason;
    return 0;
}
const char *tezz_setup_status(void) { return setup_issue; }
static const char *message="Check for a signed release";

static int read_media(BootRecord *out,const BootSelection *boot) {
    uint8_t b[512];
    BootRecord a,c;
    if (tezz_usb_msc_read(0,1,b) ||
        memcmp(b+440,"\1\24ZT",4) || b[450]!=12 || b[466]!=0x83 ||
        memcmp(b+454,"\0\10\0\0\0\170\1\0",8) ||
        memcmp(b+470,"\0\200\1\0\0\40\0\0",8) ||
        b[510]!=85 || b[511]!=170 || tezz_usb_msc_read(ESP_START,1,b) ||
        memcmp(b+3,"TEZZOS  ",8) || b[11] || b[12]!=2 || b[13]!=1 ||
        b[14]+256u*b[15]!=RESERVED ||
        tezz_usb_msc_read(ESP_START+16,1,&a) || tezz_usb_msc_read(ESP_START+24,1,&c)) return 0;
    BootRecord *s=newest(&a,&c);
    if (!s || memcmp(s->id,boot->id,16)) return 0;
    *out=*s;
    return 1;
}
static BootSelection boot_info(void) {
    BootSelection boot;
    memcpy(&boot,tezz_selection(),sizeof boot);
    return boot;
}
int tezz_boot_usb_expected(void) { BootSelection b=boot_info(); return b.generation && !(b.trial & NATIVE_BOOT); }
int tezz_boot_usb_matches(void) {
    BootSelection boot=boot_info();
    BootRecord tmp;
    return boot.generation && read_media(&tmp,&boot) && tmp.generation==boot.generation;
}
static int read_state(BootRecord *out) {
    if (!available()) return 0;
    if (!internal) return read_media(out,&running);
    BootRecord a,b;
    uint8_t fat[512];
    if (tezz_ahci_read(native.lba[0],1,fat) || memcmp(fat+3,"TEZZOS  ",8) ||
        fat[14]!=32 || fat[15] || tezz_ahci_read(native.lba[0]+16,1,&a) ||
        tezz_ahci_read(native.lba[0]+24,1,&b)) return 0;
    BootRecord *s=newest(&a,&b);
    if (!native_record(s,&native) || memcmp(running.id,s->id,16)) return 0;
    *out=*s;
    return 1;
}
static int unchanged(void) {
    BootRecord tmp;
    return ready && read_state(&tmp) && !memcmp(&state,&tmp,sizeof state);
}
/* Desktop externs use SysV, xHCI is called with the kernel ABI. */
int64_t tezz_setup_readback_only(void) { return weak_barrier(); }
int64_t tezz_native_boot(void) { return internal; }

uint64_t tezz_install_source(void) {
    return !buffer && !restart && !running.trial && !state.pending && !state.active &&
           unchanged() ? state.high : 0;
}
static int commit(BootRecord next) {
    if (!unchanged()) return 0;
    next.generation++;
    next.crc=record_crc(&next);
    int enrollment=!state.installed && next.installed && !state.active && !state.pending;
    BootRecord check;
    if (!valid_record(&next) || (internal && !native_record(&next,&native)) ||
        transfer_slot(1,(internal?native.lba[0]:ESP_START)+record_sector(next.generation),1,&next) ||
        (enrollment ? tezz_usb_finish_redundant_write() : flush_media()) ||
        !read_state(&check) || memcmp(&next,&check,512)) {
        ready=0;
        return setup_blocked(internal?"SSD boot state write failed":"USB write failed. Check the drive");
    }
    state=next;
    return 1;
}
int64_t tezz_update_boot(void) {
    if (checked) return ready;
    checked=1;
    running=boot_info();
    internal=(running.trial & NATIVE_BOOT)!=0;
    running.trial &= 1;
    if (internal && (!tezz_native_map(&native) || !running.slot ||
        memcmp(native.part[4],running.id,16))) {
        message="SSD recovery or identity mismatch";
        serial__log("Update",message);
        return setup_blocked(message);
    }
    if (!running.generation) return setup_blocked("Boot the A/B USB in UEFI mode");
    if (!available()) {
        return setup_blocked(vfs__volume_status()<0?"Home snapshot unreadable":internal?"SSD home not mounted":"USB home not mounted");
    }
    if (!read_state(&state) || running.generation!=state.generation) {
        return setup_blocked(internal?"SSD boot record mismatch":"USB boot record mismatch");
    }
    if (internal && (running.slot>2 || state.sequence[running.slot-1]!=running.sequence ||
        (!running.trial && running.slot!=state.active && running.slot!=state.previous))) return 0;
    message="Check for a signed release";
    ready=1;
    if (running.trial) {
        unsigned slot=(unsigned)running.slot;
        if (!slot || slot>2 || slot==state.active || state.pending ||
            state.sequence[slot-1]!=running.sequence) return ready=0;
        BootRecord next=state;
        next.previous=state.active;
        next.active=slot;
        next.attempted=0;
        if (running.sequence>next.high) next.high=running.sequence;
        if (!commit(next)) {
            serial__log("Update","Trial unconfirmed");
            return ready=0;
        }
        message="Startup confirmed";
        serial__log("Update","Trial confirmed");
    } else if (running.slot!=state.active) {
        // A corrupt active slot booted a verified fallback or the factory.
        BootRecord next=state;
        next.active=(unsigned)running.slot;
        next.previous=0;
        next.pending=0;
        next.attempted=1;
        if (!commit(next)) return ready=0;
    }
    if (state.attempted) message="Trial failed. Previous system restored";
    serial__log("Update",state.active==1?"Slot A":state.active==2?"Slot B":"Factory USB");
    return 1;
}

int64_t tezz_can_retry_setup(void) { return !internal && running.generation && !running.trial && !restart; }
int64_t tezz_retry_setup(void) {
    if (internal || ready || restart || buffer || !running.generation || running.trial) return 0;
    if (!tezz_update_media()) {
        if (vfs__volume_status()!=0) return setup_blocked("Check the USB and restart");
        if (!tezz_find_home_again()) return setup_blocked("USB busy. Retry in a moment");
        int64_t result=vfs__adopt_empty_home();
        if (result<0) return setup_blocked("Saved home found. Restart to load");
        if (!result) return setup_blocked("Boot USB unavailable. Retry");
    }
    checked=0;
    return tezz_update_boot();
}
const char *tezz_update_status(void) {
    if (!buffer || !offer.size || received!=offer.size || !written) return message;
    unsigned sectors=1+(received+511)/512;
    static char progress[40];
    const char *stage=written<sectors?"Writing inactive slot  ":"Checking inactive slot  ";
    unsigned n=strlen(stage), percent=100*(written%sectors)/sectors;
    memcpy(progress,stage,n);
    if(percent>=10) progress[n++]='0'+percent/10;
    progress[n++]='0'+percent%10;
    progress[n++]='%';
    progress[n]=0;
    return progress;
}
const char *tezz_update_slot(void) {
    if (!ready) {
        if (internal) return "SSD recovery / updates disabled";
        if (!running.generation) return "No A/B boot handoff";
        if (running.trial) return "Unconfirmed trial. Restart";
        return tezz_update_media()?"Check USB boot records":"Session storage only";
    }
    if (!state.installed) return "USB ready for TEZZOS Setup";
    if (weak_barrier()) return "USB readback only. No flush";
    if (restart || state.pending) return "Restart to switch systems";
    return state.active==1?"Running slot A":state.active==2?"Running slot B":"Running factory system";
}
const char *ABI tezz_boot_usb_status(void) { return tezz_update_slot(); }
int64_t tezz_restart_required(void) { return restart || (ready && state.pending) || (!ready && running.trial); }
int64_t tezz_setup_ready(void) { return ready && !restart && !state.pending; }
int64_t tezz_setup(void) {
    if (!tezz_setup_ready() || !unchanged()) {
        setup_issue="USB boot records changed";
        return -1;
    }
    if (state.installed) return 1;
    BootRecord next=state;
    next.installed=1;
    if (!commit(next)) return -1;
    serial__log("Update","Setup complete");
    message=update_key[0]?"Setup complete":"Setup done. No release key";
    if (weak_barrier()) message="Setup done. Shut down before removal";
    return 1;
}
int64_t tezz_update_action(void) {
    if (!ready || !state.installed || restart || state.pending) return 0;
    if (weak_barrier()) return 3; /* check only */
    return update_key[0]==4?1:2;
}
int64_t tezz_can_rollback(void) {
    return tezz_update_action() && !weak_barrier() && state.active && (!internal || state.previous);
}
int64_t tezz_update_auto(void) {
    return ready && state.automatic && !state.attempted;
}
int64_t tezz_update_toggle(void) {
    if (tezz_update_action()!=1 || buffer) return 0;
    BootRecord next=state;
    next.automatic=!tezz_update_auto();
    next.attempted=0;
    return commit(next);
}
int64_t tezz_rollback(void) {
    if (!tezz_can_rollback() || buffer) {
        message="No previous system available";
        return 0;
    }
    BootRecord next=state;
    if (state.previous) next.pending=state.previous;
    else { next.previous=state.active; next.active=0; }
    if (!commit(next)) { message="Boot state write failed"; return 0; }
    restart=1;
    message="Rollback scheduled";
    return 1;
}

static int local_review;
static int finish(const char *msg) {
    local_review=0;
    if (buffer) pmem__free_n(physical,pages);
    buffer=NULL;
    received=written=0;
    memset(&offer,0,sizeof offer);
    message=msg;
    return 0;
}
int64_t tezz_update_cancel(void) { return finish("Download stopped"); }
static int nibble(unsigned char ch) {
    if (ch>='0' && ch<='9') return ch-'0';
    if (ch>='a' && ch<='f') return ch-'a'+10;
    return -1;
}
static int contains(const char *s,size_t n,const char *tag) {
    size_t len=strlen(tag);
    for (size_t i=0;i+len<=n;i++) if (!memcmp(s+i,tag,len)) return (int)(i+len);
    return 0;
}
int64_t tezz_update_offer(const char *s,int64_t n) {
    finish("Invalid stable feed");
    if (!s || n<=0 || n>8192 || tezz_restart_required()) return 0;
    int at=contains(s,n,"\"header\":\"");
    if (!at && contains(s,n,"\"no_release\"")) return finish("No release published");
    if (!at || !contains(s,n,"\"install_enabled\":true") || at+1024>=n || s[at+1024]!='"') return 0;
    for (unsigned i=0;i<512;i++) {
        int a=nibble(s[at+2*i]),b=nibble(s[at+2*i+1]);
        if (a<0 || b<0) return finish("Bad package header");
        ((unsigned char *)&offer)[i]=(unsigned char)(16*a+b);
    }
    if (update_key[0]!=4) return finish("Build has no release key");
    if (!signed_header(&offer)) return finish("Signature or target rejected");
    if (tezz_update_action()==3) return finish("Install requires USB flush support");
    if (tezz_update_action()!=1) return finish("Release found. Finish setup first");
    if (offer.sequence<=state.high) return finish("No newer release");
    message=offer.version;
    return 1;
}
int64_t tezz_update_begin(void) {
    if (buffer || tezz_update_action()!=1 || !unchanged() ||
        !signed_header(&offer) || offer.sequence<=state.high) return finish("Check for updates again");
    pages=(offer.size+512+4095)/4096;
    physical=pmem__alloc_pages(pages);
    if (physical<0) return finish("Insufficient memory");
    buffer=(unsigned char *)(uintptr_t)vmem__phys_to_virt(physical);
    memcpy(buffer,&offer,512);
    message="Downloading signed system";
    return 1;
}
const char *tezz_update_url(void) {
    static const char prefix[]="https://download.tezzcorp.com/tezzos/v1/";
    static const char hex[]="0123456789abcdef";
    memcpy(url,prefix,sizeof prefix-1);
    unsigned pos=sizeof prefix-1;
    for (unsigned i=0;i<32;i++) {
        url[pos++]=hex[offer.digest[i]>>4];
        url[pos++]=hex[offer.digest[i]&15];
    }
    url[pos++]='/';
    url[pos++]='0'+received/CHUNK;
    memcpy(url+pos,".bin",5);
    return url;
}
int64_t tezz_update_chunk(const void *data,int64_t n) {
    if (!buffer || !data || n<=0 || received>=offer.size ||
        n!=(offer.size-received>CHUNK?CHUNK:offer.size-received)) return finish("Incomplete download");
    memcpy(buffer+512+received,data,n);
    received+=(unsigned)n;
    if (received<offer.size) return 1;
    if (!image_matches(&offer,buffer+512)) return finish("Payload verification failed");
    memset(buffer+512+received,0,(-received)&511);
    if (!unchanged()) return finish("Disk changed. Update stopped");
    message="Writing inactive slot";
    return 2;
}
/* Read-only review. Retain a verified private copy until the local
 * user confirms or cancels. No reference to removable media survives. */
int64_t tezz_update_local(const void *data,int64_t length) {
    if (buffer || tezz_update_action()!=1) return 0;
    finish("Invalid TEZZOS.UPD size");
    if (!data || length<576 || length>MAX_IMAGE+512) return 0;
    memcpy(&offer,data,512);
    if (!signed_header(&offer) || length!=512+(int64_t)offer.size)
        return finish("Signature or target rejected");
    if (offer.sequence<=state.high) return finish("No newer release");
    if (!tezz_update_begin()) return 0;
    int result=1;
    while (result==1) {
        unsigned n=offer.size-received;
        result=tezz_update_chunk((const uint8_t *)data+512+received,n>CHUNK?CHUNK:n);
    }
    if (result!=2) return 0;
    local_review=1;
    serial__log("Update","USB package verified for review");
    message=offer.version;
    return 1;
}
int64_t tezz_update_approve(void) {
    if (!local_review || !buffer || written) return 0;
    if (tezz_update_action()!=1 || !unchanged() || offer.sequence<=state.high ||
        !signed_header(&offer) || !image_matches(&offer,buffer+512))
        return finish("System changed. Check again");
    local_review=0;
    message="Writing inactive slot";
    return 1;
}
int64_t tezz_update_step(void) {
    if (local_review) return 0;
    if (!buffer || received!=offer.size || (!written && !unchanged()) || (!internal && !tezz_update_media())) return finish("Update disk unavailable");
    unsigned slot=state.active==1?2:1;
    uint64_t start=internal?native.lba[slot]:ESP_START+slot_sector(slot);
    unsigned total=1+(received+511)/512;
    unsigned pos=written%total;
    unsigned count=total-pos>64?64:total-pos;
    // Retire an older rollback target before reusing it. A partial
    // overwrite must never leave that image selectable as a known good boot.
    if (!written && state.previous==slot) {
        BootRecord next=state;
        next.previous=0;
        if (!commit(next)) return finish("Cannot reserve inactive slot");
    }
    if (internal && written<total && !unchanged()) return finish("SSD changed. Update stopped");
    if (written<total) {
        if (transfer_slot(1,start+pos,count,buffer+pos*512)) return finish("Slot write failed");
        written+=count;
        if (written==total) {
            if (flush_media()) return finish("Disk flush failed");
            message="Verifying system image";
        }
        return 1;
    }
    static unsigned char check[64*512];
    if (transfer_slot(0,start+pos,count,check) || memcmp(check,buffer+pos*512,count*512))
        return finish("Slot verification failed");
    written+=count;
    if (written<2*total) return 1;
    BootRecord next=state;
    next.pending=slot;
    next.previous=0; // that slot has been overwritten
    next.sequence[slot-1]=offer.sequence;
    next.attempted=0;
    if (!commit(next)) return finish("Cannot activate update");
    restart=1;
    serial__log("Update","Trial scheduled");
    return finish("Verified. Restart to try update");
}
