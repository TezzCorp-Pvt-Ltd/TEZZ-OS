/* clang -std=c11 scratch/test_storage_policy.c -o build/storage-policy.exe */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/disk_layout.h"
#include "../drivers/msc_sync.h"

static unsigned char disk[100][512];
static int bad_sector=-1;
static int read_one(int kind, int64_t lba, int64_t count, void *out) {
    assert(kind==1 && count==1 && lba>=0 && lba<100);
    if (lba==bad_sector) return -1;
    memcpy(out,disk[lba],512);
    return 0;
}
static void put(unsigned char *p, uint32_t word) {
    for (int i=0; i<4; ++i) p[i]=(uint8_t)(word>>(8*i));
}
static void seal(void) {
    memcpy(disk+67,disk+2,32*512);
    uint32_t crc=crc32_ieee((const uint8_t *)(disk+2),32*512);
    for (unsigned i=1; i<=99; i+=98) {
        unsigned char *h=disk[i];
        memcpy(h,"EFI PART",8);
        put(h+8,65536); put(h+12,92); put(h+16,0);
        put(h+24,i); put(h+32,100-i);
        put(h+40,34); put(h+48,66); h[56]=17;
        put(h+72,i==1 ? 2 : 67);
        put(h+80,128); put(h+84,128); put(h+88,crc);
        put(h+16,crc32_ieee(h,92));
    }
}
static void layout_test(void) {
    DiskLayout layout;
    disk[0][510]=85; disk[0][511]=170;
    disk[0][450]=0xee; disk[0][454]=1; disk[0][458]=99;
    unsigned char *p=disk[2], *q=disk[33]+384;
    memcpy(p,home_type,16); p[16]=1; p[32]=34; p[40]=43;
    memcpy(q,home_type,16); q[16]=2; q[32]=44; q[40]=66;
    seal();
    assert(!read_layout(&layout,1,100,read_one) && layout.count==2);
    assert(layout.entries[1].number==128 && layout.entries[1].home);
    for (unsigned i=0; i<2; i++) {
        put(disk[0]+458,i ? UINT32_MAX : 90);
        assert(!read_layout(&layout,1,100,read_one) && layout.count==2);
        assert(layout.protective_mismatch && layout.expected_size==99);
        assert(!layout.entries[0].home && !layout.entries[1].home);
        disk[99][16]^=1;
        assert(read_layout(&layout,1,100,read_one));
        disk[99][16]^=1;
    }
    put(disk[0]+458,0);
    assert(read_layout(&layout,1,100,read_one));
    put(disk[0]+458,99);
    disk[0][454]=2;
    assert(read_layout(&layout,1,100,read_one));
    disk[0][454]=1;
    q[55]=16;
    seal();
    assert(!read_layout(&layout,1,100,read_one) && !layout.entries[1].home);
    q[55]=0; q[32]=43;
    seal();
    assert(read_layout(&layout,1,100,read_one));
    q[32]=44; q[16]=1;
    seal();
    assert(read_layout(&layout,1,100,read_one));
    q[16]=2; q[40]=67;
    seal();
    assert(read_layout(&layout,1,100,read_one));
    q[40]=66;
    seal();
    bad_sector=98;
    assert(read_layout(&layout,1,100,read_one));
    bad_sector=-1;
    disk[2][61]=disk[67][61]=4;
    assert(read_layout(&layout,1,100,read_one));
    seal();
    disk[0][466]=0x83; disk[0][470]=34; disk[0][474]=8;
    assert(read_layout(&layout,1,100,read_one));
}
static void sense_test(void) {
    uint8_t fixed[18]={0x70,0,5,0,0,0,0,10,0,0,0,0,0x20};
    assert(sense_code(fixed,18)==0x052000);
    assert(sense_code(fixed,12)<0);
    fixed[0]=0x71;
    assert(sense_code(fixed,18)<0);
    uint8_t descriptor[8]={0x72,7,0x27};
    assert(sense_code(descriptor,8)==0x072700);
    uint8_t page[24]={23,0,0,8};
    page[12]=8; page[13]=10;
    assert(cache_state(page,24,0)==CACHE_OFF);
    for (int i=0; i<24; ++i) assert(cache_state(page,i,0)!=CACHE_OFF);
    page[14]=4;
    assert(cache_state(page,24,0)!=CACHE_OFF);
    page[14]=0; page[2]=128;
    assert(cache_state(page,24,0)!=CACHE_OFF);
    page[2]=0; page[12]=0x48;
    assert(cache_state(page,24,0)!=CACHE_OFF);
    page[12]=8; page[13]=255;
    assert(cache_state(page,24,0)!=CACHE_OFF);
}
/* Exercise the driver policy without requiring a specific USB bridge. */
typedef struct {
    int reject, succeed_at, fail_at, failure;
    int calls;
    unsigned mode;
    uint8_t data[252];
} Bridge;
static int issue(void *opaque, const uint8_t *cdb, unsigned length, unsigned cap, int *sense) {
    Bridge *b=opaque;
    int step=++b->calls;
    if (b->fail_at==step) {
        *sense=b->failure;
        return b->failure==-2 ? -1 : MSC_REJECTED;
    }
    if (cdb[0]==0x35 || cdb[0]==0x91) {
        assert(cap==0 && length==(cdb[0]==0x35 ? 10u : 16u));
        if (cdb[0]==0x35 && step>1 && b->reject!=0x0b0006) {
            /* Big-endian LBA 0x10002 and length 0x202 cover both writes. */
            assert(step==2 && cdb[2]==0 && cdb[3]==1 && cdb[4]==0 && cdb[5]==2);
            assert(cdb[7]==2 && cdb[8]==2);
        } else {
            for (unsigned i=1;i<length;i++) assert(cdb[i]==0);
        }
        if (step==b->succeed_at) return 0;
        *sense=b->reject;
        return MSC_REJECTED;
    }
    assert((length==6 && cdb[0]==0x1a) || (length==10 && cdb[0]==0x5a));
    assert(cap==(cdb[2]==63 ? sizeof b->data : 64) && cdb[length-2]==cap);
    if (b->mode==1 && length==6 && cdb[1]==0 && cdb[2]==8) {
        b->data[0]=15; b->data[4]=8; b->data[5]=10;
        return 16;
    }
    if (length!=10 || cdb[2]!=63) {
        *sense=0x052400;
        return MSC_REJECTED;
    }
    uint8_t page[32]={0,30,0,0,0,0,0,8};
    page[16]=1; page[17]=2; page[20]=8; page[21]=10;
    if (b->mode==3) page[22]=4;
    if (b->mode==4) page[3]=128;
    memcpy(b->data,page,sizeof page);
    return b->mode ? 32 : 31;
}
/* Captured General UDisk responses. No caching page and invalid field
 * on flush must stay distinguishable from an actual flush success. */
static int udisk_issue(void *opaque,const uint8_t *cmd,unsigned len,unsigned cap,int *sense) {
    Bridge *b=opaque;
    if (++b->calls==b->fail_at) {
        *sense=b->failure;
        return *sense==-2 ? -1 : MSC_REJECTED;
    }
    if (cmd[0]==0x1a) {
        uint8_t page[12]={11,0,0,8,0,3,0xe3,17,0,0,8,0};
        if (b->mode==1) page[2]=128;
        memcpy(b->data,page,12);
        return b->mode==2 ? 11 : 12;
    }
    *sense=0x052400;
    return MSC_REJECTED;
}
static void udisk_test(void) {
    uint8_t inq[36]={0,128,2,2,31};
    memcpy(inq+8,"General UDisk           5.00",28);
    assert(general_udisk(0xabcd1234,inq,36));
    assert(!general_udisk(0xabcd1234,inq,35));
    assert(!general_udisk(0xabcd1235,inq,36));
    inq[35]='1';
    assert(!general_udisk(0xabcd1234,inq,36));
    MscSync s={0};
    msc_written(&s,98306,2);
    Bridge b={0};
    assert(msc_sync(&s,udisk_issue,&b,b.data)==MSC_NO_BARRIER && s.dirty && b.calls==9);
    for (unsigned mode=1;mode<=2;mode++) {
        Bridge bad={.mode=mode};
        assert(msc_sync(&s,udisk_issue,&bad,bad.data)==-1 && s.dirty);
    }
    int errors[]={-2,-1,0,0x050000,0x031100,0x062800,0x072700};
    for (unsigned i=0;i<sizeof errors/sizeof *errors;i++) {
        for (int at=1;at<=9;at++) {
            Bridge bad={.fail_at=at,.failure=errors[i]};
            assert(msc_sync(&s,udisk_issue,&bad,bad.data)==-1 && s.dirty);
        }
    }
}
static void barriers(void) {
    MscSync s={0};
    msc_written(&s,0x10202,2);
    msc_written(&s,0x10002,1);
    for (int i=1;i<=3;i++) {
        Bridge b={.reject=0x052400,.succeed_at=i};
        assert(!msc_sync(&s,issue,&b,b.data) && !s.dirty && b.calls==i);
        msc_written(&s,0x10202,2);
        msc_written(&s,0x10002,1);
    }
    int errors[]={-2,-1,0x023a00,0x031100,0x040000,0x062800,0x072700,0x052100};
    for (unsigned i=0;i<sizeof errors/sizeof errors[0];i++) {
        for (int at=1;at<=4;at++) {
            Bridge b={.reject=0x052400,.fail_at=at,.failure=errors[i]};
            assert(msc_sync(&s,issue,&b,b.data)<0 && s.dirty && b.calls==at);
        }
    }
    Bridge aborted={.reject=0x0b0006};
    assert(msc_sync(&s,issue,&aborted,aborted.data)<0 && s.dirty && aborted.calls==2);
    Bridge transient={.reject=0x0b0006,.succeed_at=2};
    assert(!msc_sync(&s,issue,&transient,transient.data) && !s.dirty && transient.calls==2);
    assert(s.initial==0x0b0006 && s.opcode==0x35);
    msc_written(&s,0x10002,0x202);
    Bridge zero={.reject=0};
    assert(msc_sync(&s,issue,&zero,zero.data)<0 && s.dirty && zero.calls==9);
    for (unsigned i=0;i<=4;i++) {
        Bridge b={.reject=0x052000,.mode=i};
        msc_written(&s,0,1);
        int ok=msc_sync(&s,issue,&b,b.data)==0;
        assert(ok==(i==1 || i==2) && ok==!s.dirty);
        assert(s.initial==0x052000 && s.opcode==(i==1 ? 0x1a : 0x5a));
    }
    msc_written(&s,0xfffffff0,2);
    Bridge large={.reject=0x052400,.succeed_at=2};
    assert(!msc_sync(&s,issue,&large,large.data) && s.opcode==0x91);
}
int main(void) {
    udisk_test();
    barriers();
    layout_test();
    sense_test();
    puts("PASS GPT bounds, identities, checksums, overlap, read errors, SCSI sense and cache policy");
}
