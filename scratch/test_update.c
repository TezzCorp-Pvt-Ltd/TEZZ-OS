/* Host-side integration test. All device writes go to an in-memory copy. */
#include <stdio.h>
#include <assert.h>
#include <stdlib.h>
#include "../drivers/update.c"
static uint8_t disk[106496*512], feed[8192], part[CHUNK];
static BootSelection boot;
static int writes, fault, udisk, native_mode;
static NativeMap fixture;
int tezz_native_map(NativeMap *m) {
    if (!native_mode) return 0;
    *m=fixture;
    return 1;
}
/* Map only the ESP header and B into RAM. Any access to A, recovery or
 * home fails the test, including an out-of-range read. */
static uint8_t *mapped(int64_t l,int64_t n) {
    assert(native_mode && n>0);
    if (l==ESP_START || l==ESP_START+16 || l==ESP_START+24) {
        assert(n==1);
        return disk+l*512;
    }
    assert(l>=fixture.lba[2] && l+n<=fixture.lba[2]+SLOT_SECTORS);
    return disk+(ESP_START+32+l-fixture.lba[2])*512;
}
int64_t ABI tezz_ahci_read(int64_t l,int64_t n,void *p) {
    memcpy(p,mapped(l,n),n*512);
    if(fault==2 && l>=fixture.lba[2]) ((uint8_t *)p)[0]^=1;
    return 0;
}
int64_t ABI tezz_ahci_write(int64_t l,int64_t n,void *p) {
    assert(l!=ESP_START);
    if(fault==1 && n>1) return -1;
    ++writes;
    memcpy(mapped(l,n),p,n*512);
    return 0;
}
int64_t ABI tezz_ahci_flush(void) { return fault==3?-1:0; }
int64_t ABI tezz_usb_readback_only(void) { return udisk; }
int tezz_usb_finish_redundant_write(void) { return fault==3?-1:0; }
static void *ram;
static int mounted=1, retry;
int tezz_update_media(void) { return mounted; }
int tezz_find_home_again(void) { return 1; }
int64_t ABI vfs__volume_status(void) { return mounted; }
int64_t ABI vfs__adopt_empty_home(void) {
    if (retry==1) mounted=1;
    return retry;
}
const void *tezz_selection(void) { return &boot; }
int64_t ABI tezz_usb_msc_read(int64_t l,int64_t n,void *p) {
    assert(l>=0 && n>0 && l+n<=106496);
    memcpy(p,disk+l*512,n*512);
    if (fault==2 && l>=ESP_START+32) ((uint8_t *)p)[0]^=1;
    return 0;
}
int64_t ABI tezz_usb_msc_write(int64_t l,int64_t n,void *p) {
    assert(l==ESP_START+16 || l==ESP_START+24 ||
        (l>=ESP_START+32 && l+n<=ESP_START+32+SLOT_SECTORS));
    if (fault==1 && n>1) return -1;
    writes++;
    memcpy(disk+l*512,p,n*512);
    return 0;
}
int64_t ABI tezz_usb_msc_flush(void) { return fault==3?-1:0; }
int64_t ABI pmem__alloc_pages(int64_t n) { assert(!ram); ram=malloc(n*4096); return (int64_t)(uintptr_t)ram; }
int64_t ABI vmem__phys_to_virt(int64_t p) { return p; }
int64_t ABI pmem__free_n(int64_t p,int64_t n) { assert((uintptr_t)ram==p); free(ram); ram=NULL; return 0; }
int64_t ABI serial__log(const char *a,const char *b) { puts(b); return 0; }
static size_t load(const char *path,void *data,size_t n) {
    FILE *f=fopen(path,"rb");
    assert(f);
    size_t got=fread(data,1,n,f);
    assert(fgetc(f)==EOF && !ferror(f));
    fclose(f);
    return got;
}
int main(int argc,char **argv) {
    assert(argc==3 || argc==5);
    native_mode=argc==5;
    assert(load(argv[1],disk,sizeof disk)==sizeof disk);
    BootRecord *s=(void *)(disk+(ESP_START+24)*512);
    memcpy(boot.id,s->id,16);
    boot.generation=s->generation;
    boot.id[0]^=1;
    assert(!tezz_boot_usb_matches());
    assert(!tezz_update_boot() && tezz_setup()<0 && !writes);
    checked=0;
    boot.id[0]^=1;
    ++boot.generation;
    assert(!tezz_boot_usb_matches());
    --boot.generation;
    assert(tezz_boot_usb_matches());
    mounted=0;
    assert(!tezz_update_boot() && !tezz_setup_ready());
    const char empty[]="{\"state\":\"no_release\"}";
    assert(!tezz_update_offer(empty,sizeof empty-1));
    assert(!strcmp(tezz_update_status(),"No release published"));
    assert(!strcmp(tezz_setup_status(),"USB home not mounted"));
    assert(!tezz_update_begin() && !tezz_retry_setup() && !writes);
    retry=-1;
    assert(!tezz_retry_setup() && !mounted && !writes);
    retry=1;
    assert(tezz_retry_setup() && tezz_setup_ready() && !tezz_update_action() && !writes);
    assert(tezz_update_boot() && tezz_setup()==1 && writes==1);
    udisk=1;
    assert(tezz_update_action()==3 && !tezz_update_toggle() && !tezz_can_rollback());
    assert(!tezz_update_begin() && writes==1);
    udisk=0;
    assert(!tezz_update_auto() && tezz_update_toggle() && tezz_update_auto());
    assert(tezz_update_toggle() && !tezz_update_auto());
    if(native_mode) {
        /* Input is the first 32 sectors of an installed native ESP. */
        assert(load(argv[3],disk+ESP_START*512,32*512)==32*512);
        s=(void *)(disk+(ESP_START+16)*512);
        memcpy(fixture.disk,s->pad+8,16);
        memcpy(fixture.part,s->pad+24,80);
        fixture.lba[0]=ESP_START;
        fixture.lba[2]=2561*2048;
        boot=(BootSelection){.generation=s->generation,.slot=1,.sequence=s->sequence[0],.trial=NATIVE_BOOT};
        memcpy(boot.id,s->id,16);
        ready=checked=mounted=0;
        assert(tezz_update_boot() && !tezz_can_rollback());
        fixture.disk[0]^=1;
        assert(!unchanged());
        fixture.disk[0]^=1;
        assert(unchanged());
    }
    int baseline=writes;
    char path[1024];
    snprintf(path,sizeof path,"%s/updates.tezzcorp.com/tezzos/v1/latest/stable.json",argv[2]);
    int len=(int)load(path,feed,sizeof feed);
    int off=contains((char *)feed,len,"\"header\":\"");
    assert(off>0);
    feed[off+15]^=1;
    assert(!tezz_update_offer((char *)feed,len));
    feed[off+15]^=1;
    uint64_t floor=state.high;
    state.high=UINT64_MAX;
    assert(!tezz_update_offer((char *)feed,len));
    state.high=floor;
    assert(tezz_update_offer((char *)feed,len));
    const char *u=tezz_update_url();
    snprintf(path,sizeof path,"%s/%.*ssystem-%llu.tezupd",argv[2],(int)strlen(u+8)-5,u+8,(unsigned long long)offer.sequence);
    static unsigned char package[MAX_IMAGE+512];
    size_t size=load(path,package,sizeof package);
    assert(!tezz_update_local(package,size-1));
    package[0]^=1;
    assert(!tezz_update_local(package,size));
    package[0]^=1;
    package[size-1]^=1;
    assert(!tezz_update_local(package,size) && !ram);
    package[size-1]^=1;
    assert(tezz_update_local(package,size) && ram);
    assert(!tezz_update_step() && writes==baseline);
    tezz_update_cancel();
    assert(!ram && !tezz_update_approve());
    assert(tezz_update_local(package,size));
    buffer[512]^=1;
    assert(!tezz_update_approve() && !ram && writes==baseline);
    assert(tezz_update_local(package,size));
    package[512]^=1;
    assert(tezz_update_approve() && writes==baseline);
    tezz_update_cancel();
    package[512]^=1;
    puts("PASS offline signature, payload, review, cancel and revalidation");
    for (fault=4;fault>=0;fault--) {
        int result;
        if (fault==0) {
            assert(tezz_update_local(package,size) && tezz_update_approve());
            result=2;
        } else {
            assert(tezz_update_offer((char *)feed,len));
            assert(tezz_update_begin());
            do {
                const char *u=tezz_update_url();
                assert(!strncmp(u,"https://download.tezzcorp.com/",30));
                snprintf(path,sizeof path,"%s/%s",argv[2],u+8);
                size_t n=load(path,part,sizeof part);
                if (fault==4) part[1]^=1;
                result=(int)tezz_update_chunk(part,n);
            } while(result==1);
        }
        if (fault==4) assert(!result && writes==baseline);
        else {
            assert(result==2);
            while(tezz_update_step()) {}
        }
        assert(!ram);
        puts(tezz_update_status());
        assert(state.pending==(fault?0:native_mode?2:1) && unchanged());
    }
    assert(!tezz_update_action());
    assert(!memcmp(disk+(ESP_START+32)*512,"TZUPD001",8));
    if(native_mode){
        assert(state.active==1 && state.sequence[1]>state.high);
        FILE *out=fopen(argv[4],"wbx");
        assert(out);
        assert(fwrite(disk+ESP_START*512,512,32+SLOT_SECTORS,out)==32+SLOT_SECTORS);
        assert(!fclose(out));
        /* Emulate EFI disarming the new slot, then a successful desktop. */
        ++state.generation;
        state.pending=0;
        state.attempted=1;
        state.crc=record_crc(&state);
        memcpy(mapped(ESP_START+record_sector(state.generation),1),&state,512);
        boot.generation=state.generation;
        boot.slot=2;
        boot.sequence=state.sequence[1];
        boot.trial=NATIVE_BOOT|1;
        ready=checked=restart=0;
        assert(tezz_update_boot() && state.active==2 && state.previous==1 && state.high==boot.sequence);
        assert(!tezz_update_offer((char *)feed,len));
        assert(tezz_can_rollback() && tezz_rollback() && state.pending==1);
    }
    puts("PASS");
}
