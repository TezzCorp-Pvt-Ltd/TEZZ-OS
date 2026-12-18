#include <stdint.h>
#include <assert.h>
#include <stdio.h>
#define TEZZ_ABI
enum {CURSOR_W=2,CURSOR_H=2};
static uint64_t slots[512];
static uint32_t mmio[3072],flush,icon[4096];
static int presented=1,accelerated,mouse_x,mouse_y,freed;
static struct {int boot_mode;} g_bootinfo;
static struct {uintptr_t pixels;int width,height,pitch;} scanout={0xd0000000,1366,768,5504};
static unsigned pci__read_32(int b,int d,int f,int r){
    return r==0?0x19168086:r==4?6:r==16?0xc0000000:r==24?0xd0000000:r==80?64:0;
}
static uintptr_t vmem__map_mmio(unsigned p,unsigned n){
    return p==0xc0070000?(uintptr_t)mmio:p==0xc0101008?(uintptr_t)&flush:
           p==0xc0820000?(uintptr_t)slots:0;
}
static void _mm_clflush(void *p){}
static void _mm_pause(void){}
static void _mm_mfence(void){}
static void serial__log(const char *a,const char *b){}
static int64_t pmem__alloc_pages(int n){return 0x5000;}
static void pmem__free_n(int64_t p,int n){assert(p==0x5000&&n==4);freed++;}
static uintptr_t vmem__phys_to_virt(uintptr_t p){return p==0x5000?(uintptr_t)icon:p;}
static int64_t pit__uptime_ms(void){
    static int64_t t;
    mmio[1024+0xac/4]=mmio[1024+0x84/4];
    return t++;
}
#include "../drivers/skl_cursor.h"
int main(void){
    uint32_t *p=mmio+1024;
    p[0x180/4]=0x84000000;
    p[0x190/4]=(767<<16)|1365;
    p[0x188/4]=86;
    p[0x17c/4]=7<<16;
    skl_start("w  b");
    assert(!skl_pipe&&!flush);
    p[0x140/4]=1u<<31;
    slots[2]=23;
    skl_start("w  b");
    assert(skl_pipe==p && flush==1 && slots[2]==23 && slots[4]==0x5001 && slots[7]==0x8001);
    assert(icon[0]==0xffffffff && icon[1]==0 && icon[65]==0xff000000);
    skl_move(1365,767);
    assert(p[SKL_POS]==((767<<16)|1365));
    skl_stop();
    assert(!skl_pipe&&freed==1&&!slots[4]&&slots[2]==23);
    puts("PASS Skylake pipe B, watermark guard, occupied PTE, movement and restoration");
}
