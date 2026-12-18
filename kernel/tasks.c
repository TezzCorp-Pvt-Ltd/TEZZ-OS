/* Single-core scheduler for sealed, short-lived browser workers. */
#include <stdint.h>
#include <stddef.h>
#include "worker.h"

#define ABI __attribute__((ms_abi))
extern int64_t ABI pmem__alloc_pages(int64_t),pmem__free_n(int64_t,int64_t);
extern uintptr_t ABI vmem__phys_to_virt(uintptr_t),tezz_page_root(void);
extern uint8_t worker_start[],worker_end[];

typedef struct {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rbx,rdx,rcx,rax;
    uint64_t line,rip,cs,flags,rsp,ss;
    _Alignas(16) uint8_t fx[512];
} Context;
_Static_assert(offsetof(Context,rax)==112 && offsetof(Context,fx)==176,"interrupt frame");
extern long task_slice(Context *,uint64_t root);

enum { PAGE=4096, TABLES=4, PAGES=36, BYTES=(PAGES+TABLES)*PAGE };
typedef struct {
    Context cpu;
    int64_t root;
    uint8_t *mem;
    int state;
    unsigned ticks;
} Task;
static int ready,busy;
static void wipe(void *p){
    volatile uint64_t *q=p;
    for(int i=0;i<BYTES/8;i++)q[i]=0;
}
static void release(Task *t){
    if(!t->mem)return;
    wipe(t->mem-TABLES*PAGE);
    pmem__free_n(t->root,PAGES+TABLES);
    t->mem=0;
}
static int spawn(Task *t,int mode,long len,long cap){
    uint32_t lo,hi;
    __asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(0xc0000080U));
    if(!(lo & (1u<<11)))return 0; /* Require execute-disable protection. */
    uintptr_t root=tezz_page_root()&0x000ffffffffff000ULL;
    size_t size=(uintptr_t)worker_end-(uintptr_t)worker_start;
    if(!root||!size||size>16*PAGE)return 0;
    uint64_t *kernel=(void *)vmem__phys_to_virt(root);
    if(kernel[1]&1)return 0;
    t->root=pmem__alloc_pages(PAGES+TABLES);
    if(t->root<0)return 0;
    uint64_t *pt=(void *)vmem__phys_to_virt(t->root);
    wipe(pt);
    t->mem=(uint8_t *)pt+TABLES*PAGE;
    for(size_t i=0;i<size;i++)t->mem[i]=worker_start[i];
    for(int i=256;i<512;i++)pt[i]=kernel[i]&~4ULL;
    pt[1]=(t->root+PAGE)|7;
    pt[512]=(t->root+2*PAGE)|7;
    pt[1024]=(t->root+3*PAGE)|7;
    for(int i=0;i<PAGES;i++){
        if((i<16 && i*PAGE>=size)||i==19)continue;
        pt[1536+i]=(t->root+(TABLES+i)*PAGE)|(i<18?5:7)|(i>=16?1ULL<<63:0);
    }
    Context *c=&t->cpu;
    c->rip=USER_BASE;c->rsp=USER_BASE+PAGES*PAGE-8;
    c->cs=27;c->ss=35;c->flags=0x202;
    c->rdi=mode;c->rsi=len;c->rdx=cap;
    c->fx[0]=0x7f;c->fx[1]=3;c->fx[24]=0x80;c->fx[25]=31;
    return 1;
}
/* IRQ0 returns to this loop with the complete interrupted register image.
   An exception terminates only that address space. */
static void schedule(Task *jobs,int count,unsigned rounds){
    for(unsigned r=0;r<rounds;r++){
        int live=0;
        for(int i=0;i<count;i++){
            Task *t=jobs+i;
            if(t->state)continue;
            t->state=task_slice(&t->cpu,t->root);
            if(!t->state){t->ticks++;live++;}
        }
        if(!live)break;
    }
}
int64_t tezz_web_script(const uint8_t *,int64_t,uint8_t *,int64_t);
int64_t ABI tezz_task_test(void){
    if(busy)return -1;
    busy=1;
    Task t[5]={0};
    int pass=0;
    for(int i=0;i<5;i++)if(!spawn(t+i,i<2?1:i,41+i,0))goto out;
    for(int i=0;i<10;i++){
        schedule(t,5,1);
        if(*(long *)(t[0].mem+18*PAGE)==41 && *(long *)(t[1].mem+18*PAGE)==42)break;
    }
    for(int i=0;i<2;i++){
        long *v=(void *)(t[i].mem+18*PAGE);
        if(!t[i].ticks || t[i].state || *v!=41+i)goto out;
        *v+=10;
    }
    schedule(t,5,16);
    if(t[0].state!=1||t[1].state!=1||t[0].cpu.rax!=51||t[1].cpu.rax!=52||
       t[2].state!= -15||t[3].state!= -14||t[4].state!= -15)goto out;
    pass=1;
out:
    for(int i=0;i<5;i++)release(t+i);
    ready=pass;busy=0;
    const uint8_t probe[]="let k=40;k=k+2;document.write(`${k}`)";
    uint8_t output[2];
    if(pass && (tezz_web_script(probe,sizeof probe-1,output,2)!=2 ||
                output[0]!='4'||output[1]!='2'))ready=0;
    return ready;
}
int64_t tezz_web_script(const uint8_t *p,int64_t n,uint8_t *out,int64_t cap){
    if(!ready||busy||n<1||n>8192||cap<1||cap>4096)return -1;
    busy=1;
    Task t={0};
    int64_t result=-1;
    if(spawn(&t,0,n,cap)){
        for(int i=0;i<n;i++)t.mem[16*PAGE+i]=p[i];
        schedule(&t,1,64);
        if(t.state==1 && t.cpu.rax<=(uint64_t)cap){
            result=t.cpu.rax;
            for(int i=0;i<result;i++)out[i]=t.mem[18*PAGE+i];
        }
        release(&t);
    }
    busy=0;
    return result;
}
