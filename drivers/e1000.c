/* Intel 82540EM legacy descriptors. Single-threaded, bounded polling from
 * the desktop event loop. No host services or filesystem dependencies. */
#include <stddef.h>
#include <stdint.h>
#define ABI __attribute__((ms_abi))
extern int64_t ABI pci__get_count(void), ABI pci__get_bus(int64_t), ABI pci__get_dev(int64_t), ABI pci__get_func(int64_t);
extern int64_t ABI pci__read_32(int64_t,int64_t,int64_t,int64_t);
extern int64_t ABI pci__write_32(int64_t,int64_t,int64_t,int64_t,int64_t);
extern int64_t ABI pmem__alloc_n(int64_t), ABI pmem__free_n(int64_t,int64_t);
extern int64_t ABI vmem__phys_to_virt(int64_t), ABI vmem__map_mmio(int64_t,int64_t);
extern int64_t ABI pit__uptime_ms(void), ABI serial__log(const char *,const char *);
extern void *memcpy(void*,const void*,size_t), *memset(void*,int,size_t);

enum { COUNT=16, BUFFER=2048, PAGES=17, CTRL=0, STATUS=8, IMC=0xd8, RXCTL=0x100,
       TXCTL=0x400, TIPG=0x410, RXBASE=0x2800, TXBASE=0x3800, RAL=0x5400, RAH=0x5404 };
typedef struct {
    uint64_t addr;
    uint16_t length;
    uint8_t off, cmd, status, errors;
    uint16_t special;
} Desc;
_Static_assert(sizeof(Desc)==16,"e1000 descriptor");
static volatile uint32_t *regs;
static volatile Desc *rx,*tx;
static uint8_t *buffers, mac[6];
static unsigned rx_head,tx_tail;
enum { ABSENT, DOWN, CONFIGURING, BOUND };
static uint32_t state,ip,gateway,dns,netmask,received,sent,transaction,offer,server;
static int64_t retry,renew,expiry;
#define REG(offset) regs[(offset)/4]

static int start_device(void){
    for(int i=0;i<pci__get_count();i++){
        int b=pci__get_bus(i),d=pci__get_dev(i),f=pci__get_func(i);
        if((uint32_t)pci__read_32(b,d,f,0)!=0x100e8086)continue;
        uint32_t bar=pci__read_32(b,d,f,16);
        if((bar&7) || !(bar&~15u))continue;
        volatile uint32_t *mmio=(void*)(uintptr_t)vmem__map_mmio(bar&~15u,0x6000);
        if(!mmio)continue;
        int64_t phys=pmem__alloc_n(PAGES);
        if(phys<=0)return 0;
        uint16_t command=pci__read_32(b,d,f,4);
        pci__write_32(b,d,f,4,command|2);
        regs=mmio;
        REG(IMC)=~0u;
        REG(RXCTL)=REG(TXCTL)=0;
        REG(CTRL)|=1u<<26;
        unsigned limit=1000000;
        while((REG(CTRL)&(1u<<26)) && limit)limit--;
        REG(IMC)=~0u;
        uint32_t low=REG(RAL),high=REG(RAH);
        if(!limit || (low&1) || !(high>>31) || !(low|(high&65535))){
            pci__write_32(b,d,f,4,command);
            pmem__free_n(phys,PAGES);
            regs=NULL;
            return 0;
        }
        for(int j=0;j<6;j++)mac[j]=(j<4?low:high)>>(8*(j%4));
        uint8_t *base=(void*)(uintptr_t)vmem__phys_to_virt(phys);
        memset(base,0,4096);
        rx=(void*)base;
        tx=(void*)(base+1024);
        buffers=base+4096;
        for(unsigned j=0;j<COUNT;j++){
            rx[j].addr=phys+4096+j*BUFFER;
            tx[j].addr=phys+4096+(j+COUNT)*BUFFER;
            tx[j].status=1;
        }
        pci__write_32(b,d,f,4,command|6);
        REG(CTRL)|=1u<<6;
        for(unsigned ring=0;ring<2;ring++){
            unsigned off=ring?TXBASE:RXBASE;
            uint64_t addr=phys+ring*1024;
            REG(off)=addr;
            REG(off+4)=addr>>32;
            REG(off+8)=COUNT*sizeof(Desc);
            REG(off+16)=0;
            REG(off+24)=ring?0:COUNT-1;
        }
        REG(TIPG)=10|(8<<10)|(6<<20);
        REG(TXCTL)=2|8|(15<<4)|(64<<12);
        REG(RXCTL)=2|(1<<15)|(1<<26); /* broadcast, strip FCS */
        serial__log("Ethernet","Intel 82540EM ready");
        return 1;
    }
    return 0;
}

static uint16_t u16(const uint8_t *p){return (p[0]<<8)|p[1];}
static uint32_t u32(const uint8_t *p){return ((uint32_t)u16(p)<<16)|u16(p+2);}
static void put16(uint8_t *p,unsigned n){p[0]=n>>8;p[1]=n;}
static void put32(uint8_t *p,uint32_t n){put16(p,n>>16);put16(p+2,n);}
static uint16_t checksum(const uint8_t *p,unsigned n,uint32_t sum){
    while(n>=2){sum+=u16(p);n-=2;p+=2;}
    if(n)sum+=*p<<8;
    while(sum>>16)sum=(sum&65535)+(sum>>16);
    return (uint16_t)~sum;
}
static void send_frame(uint8_t *p,unsigned n){
    unsigned slot=tx_tail;
    if(n>1514 || !(tx[slot].status&1))return;
    memcpy(p+6,mac,6);
    memcpy(buffers+(COUNT+slot)*BUFFER,p,n);
    tx[slot].length=n;
    tx[slot].cmd=11; /* EOP, IFCS, RS */
    tx[slot].status=0;
    __asm__ volatile("sfence":::"memory");
    tx_tail=(slot+1)%COUNT;
    REG(TXBASE+24)=tx_tail;
    sent++;
}
static void dhcp_send(int request){
    uint8_t frame[342]={0};
    uint8_t *v=frame+14,*udp=v+20,*p=udp+8;
    memset(frame,255,6);put16(frame+12,0x800);
    v[0]=0x45;put16(v+2,328);v[8]=64;v[9]=17;
    put32(v+16,0xffffffff);put16(v+10,checksum(v,20,0));
    put16(udp,68);put16(udp+2,67);put16(udp+4,308);
    p[0]=1;p[1]=1;p[2]=6;put32(p+4,transaction);
    put16(p+10,0x8000);memcpy(p+28,mac,6);put32(p+236,0x63825363);
    uint8_t *opt=p+240;
    *opt++=53;*opt++=1;*opt++=request?3:1;
    if(request){
        *opt++=50;*opt++=4;put32(opt,offer);opt+=4;
        *opt++=54;*opt++=4;put32(opt,server);opt+=4;
    }
    *opt++=55;*opt++=4;*opt++=1;*opt++=3;*opt++=6;*opt++=51;*opt=255;
    send_frame(frame,sizeof(frame));
}
static void dhcp_receive(const uint8_t *p,unsigned n,int64_t now){
    if(n<241 || p[0]!=2 || p[1]!=1 || p[2]!=6 || u32(p+4)!=transaction || u32(p+236)!=0x63825363)return;
    for(int i=0;i<6;i++)if(p[28+i]!=mac[i])return;
    uint32_t type=0,host=0,mask=0,router=0,resolver=0,lease=3600;
    for(unsigned i=240;i<n;){
        unsigned option=p[i++];
        if(option==255)break;
        if(!option)continue;
        if(i>=n)return;
        unsigned size=p[i++];
        if(size>n-i)return;
        if(option==53 && size==1)type=p[i];
        if(size>=4){
            if(option==54)host=u32(p+i);
            if(option==1)mask=u32(p+i);
            if(option==3)router=u32(p+i);
            if(option==6)resolver=u32(p+i);
            if(option==51)lease=u32(p+i);
        }
        i+=size;
    }
    uint32_t address=u32(p+16);
    if(!host || !address || address>=0xe0000000)return;
    if(type==2 && !offer){
        offer=address;server=host;
        dhcp_send(1);
    }else if(type==5 && offer==address && host==server && lease){
        ip=address;gateway=router;dns=resolver;netmask=mask;
        state=BOUND;expiry=now+lease*1000LL;renew=now+lease*500LL;
        offer=0;retry=renew;
        serial__log("Ethernet","DHCP lease acquired");
    }
}
static void receive(uint8_t *frame,unsigned n,int64_t now){
    if(n<42 || n>1514)return;
    uint8_t *v=frame+14;
    if(u16(frame+12)==0x806){
        if(state!=BOUND || u32(v)!=0x00010800 || u16(v+4)!=0x0604 || u16(v+6)!=1 || u32(v+24)!=ip)return;
        memcpy(frame,frame+6,6);put16(v+6,2);
        memcpy(v+18,v+8,10);memcpy(v+8,mac,6);put32(v+14,ip);
        send_frame(frame,42);
        return;
    }
    unsigned len=u16(v+2);
    if(u16(frame+12)!=0x800 || v[0]!=0x45 || (u16(v+6)&0x3fff) ||
       len<28 || len>n-14 || checksum(v,20,0))return;
    uint8_t *payload=v+20;
    if(v[9]==17 && u16(payload)==67 && u16(payload+2)==68 && u16(payload+4)==len-20){
        uint32_t pseudo=u16(v+12)+u16(v+14)+u16(v+16)+u16(v+18)+17+len-20;
        if(u16(payload+6) && checksum(payload,len-20,pseudo))return;
        dhcp_receive(payload+8,len-28,now);
    }else if(state==BOUND && v[9]==1 && u32(v+16)==ip && u16(payload)==0x800 && !checksum(payload,len-20,0)){
        memcpy(frame,frame+6,6);put32(v+16,u32(v+12));put32(v+12,ip);
        v[8]=64;put16(v+10,0);put16(v+10,checksum(v,20,0));
        payload[0]=0;put16(payload+2,0);put16(payload+2,checksum(payload,len-20,0));
        send_frame(frame,14+len);
    }
}
void tezz_net_poll(void){
    static int started;
    if(!started){started=1;if(start_device())state=DOWN;}
    if(!regs)return;
    int64_t now=pit__uptime_ms();
    if(!(REG(STATUS)&2)){
        state=DOWN;ip=offer=0;retry=0;
        return;
    }
    if(state==DOWN || (state==BOUND && now>=expiry)){
        state=CONFIGURING;ip=offer=0;retry=0;
    }
    if(now>=retry){
        transaction=(transaction+1)^((uint32_t)now<<8)^u32(mac+2);
        offer=0;retry=now+4000;
        dhcp_send(0);
    }
    for(int i=0;i<COUNT && (rx[rx_head].status&1);i++){
        unsigned slot=rx_head;
        __asm__ volatile("lfence":::"memory");
        if(!rx[slot].errors && (rx[slot].status&2)){
            received++;
            receive(buffers+slot*BUFFER,rx[slot].length,now);
        }
        rx[slot].status=0;
        __asm__ volatile("sfence":::"memory");
        REG(RXBASE+24)=slot;
        rx_head=(slot+1)%COUNT;
    }
}
int64_t ABI tezz_net_info(int64_t field){
    switch(field){
        case 0:return state;
        case 1:return ip;
        case 2:return gateway;
        case 3:return dns;
        case 4:return netmask;
        case 5:return received;
        case 6:return sent;
        default:return -1;
    }
}
