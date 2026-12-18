/* Local, on-demand Intel HD Audio. CORB/RIRB, one solicited command at a
 * time. Reserve the DMA pages for the driver's lifetime, including faults. */
#include <stdint.h>
#include <stddef.h>
#define ABI __attribute__((ms_abi))
extern int64_t ABI pci__get_count(void), ABI pci__get_bus(int64_t), ABI pci__get_dev(int64_t), ABI pci__get_func(int64_t);
extern int64_t ABI pci__read_32(int64_t,int64_t,int64_t,int64_t);
extern int64_t ABI pci__write_32(int64_t,int64_t,int64_t,int64_t,int64_t);
extern int64_t ABI pmem__alloc_n(int64_t), ABI pit__uptime_ms(void);
extern int64_t ABI vmem__map_mmio(int64_t,int64_t), ABI vmem__phys_to_virt(int64_t);
extern void *memset(void *,int,size_t);

static volatile uint8_t *mm;
static volatile uint32_t *page;
static uint32_t phys;
static unsigned wp,rp,codec,failed;
#define B(x) mm[(x)]
#define W(x) (*(volatile uint16_t *)(mm+(x)))
#define D(x) (*(volatile uint32_t *)(mm+(x)))
static void wait_ms(unsigned n){
    int64_t end=pit__uptime_ms()+n;
    for(unsigned i=0;i<50000000 && pit__uptime_ms()<end;i++) __asm__ volatile("pause");
}
static int bind(void){
    if(mm) return 1;
    for(int i=0;i<pci__get_count();i++){
        int b=pci__get_bus(i),d=pci__get_dev(i),f=pci__get_func(i);
        if((uint32_t)pci__read_32(b,d,f,8)>>16!=0x0403 ||
           (pci__read_32(b,d,f,0)&65535)!=0x8086) continue;
        uint32_t bar=pci__read_32(b,d,f,16);
        if(bar&1) continue;
        uint64_t base=bar&~15u;
        if(bar&4) base|=(uint64_t)(uint32_t)pci__read_32(b,d,f,20)<<32;
        if(!base || (base&4095) || base>(1ULL<<52)-16384) continue;
        mm=(void *)(uintptr_t)vmem__map_mmio(base,16384);
        if(!mm) return 0;
        pci__write_32(b,d,f,4,(pci__read_32(b,d,f,4)&65535)|6);
        return 1;
    }
    return 0;
}
static uint32_t verb(unsigned node,unsigned data){
    if(failed || node>127){ failed=1; return 0; }
    wp=(wp+1)&255;
    page[wp]=(codec<<28)|(node<<20)|data;
    __asm__ volatile("mfence":::"memory");
    W(0x48)=wp;
    int64_t until=pit__uptime_ms()+50;
    for(unsigned spins=0;spins<1000000 && pit__uptime_ms()<until;spins++){
        if((W(0x58)&255)==rp) continue;
        rp=(rp+1)&255;
        volatile uint32_t *r=page+256+2*rp;
        B(0x5d)=5;
        if((r[1]&31)==codec) return r[0];
    }
    failed=1;
    return 0;
}
static uint32_t param(unsigned n,unsigned p){ return verb(n,0xf0000|p); }
static void power(unsigned n){
    if(param(n,9)&(1<<10)){ verb(n,0x70500); wait_ms(1); }
}
static void gain(unsigned n,unsigned group,int input,unsigned index){
    uint32_t caps=param(n,9);
    if(!(caps&(input?2:4))) return;
    unsigned amp=param((caps&8)?n:group,input?13:18);
    unsigned zero=amp&127;
    if(zero>((amp>>8)&127)) zero=(amp>>8)&127;
    verb(n,(input?0x37000:0x3b000)|(index<<8)|zero);
}
/* Traverse short connection lists, with a depth bound for cyclic mixers. */
static unsigned route(unsigned n,unsigned group,unsigned depth){
    if(failed || !n || n>127 || depth>3) return 0;
    unsigned cap=param(n,9), type=(cap>>20)&15;
    if(!type){
        unsigned pcm=param((cap&16)?n:group,10);
        if(!(cap&1) || (pcm&0x20040)!=0x20040) return 0;
        power(n);
        gain(n,group,0,0);
        return n;
    }
    if(type!=2 && type!=3 && !(type==4 && !depth)) return 0;
    unsigned count=param(n,14)&255;
    if(count>16) return 0;
    for(unsigned i=0;i<count;i++){
        unsigned src=verb(n,0xf0200|i)&255;
        unsigned dac=route(src,group,depth+1);
        if(!dac) continue;
        power(n);
        if(type!=2 && count>1) verb(n,0x70100|i);
        gain(n,group,1,i);
        gain(n,group,0,0);
        return dac;
    }
    return 0;
}
static int output(unsigned group){
    verb(group,0x70500);
    wait_ms(2);
    unsigned list=param(group,4),start=(list>>16)&255, count=list&255;
    if(!start || start+count>128) return 0;
    const unsigned priority[]={1,0,2};
    for(unsigned i=0;i<3;i++) for(unsigned n=start;n<start+count && !failed;n++){
        if(((param(n,9)>>20)&15)!=4) continue;
        unsigned cfg=verb(n,0xf1c00), pin=param(n,12);
        if((cfg>>30)==1 || ((cfg>>20)&15)!=priority[i] || !(pin&16)) continue;
        unsigned dac=route(n,group,0);
        if(!dac) continue;
        verb(n,0x70740|(priority[i]==2?128:0));
        if(pin&(1<<16)) verb(n,0x70c02);
        verb(dac,0x20011);
        verb(dac,0x70610);
        return !failed;
    }
    return 0;
}
static int configure(void){
    for(codec=0;codec<15 && !failed;codec++){
        if(!(W(14)&(1u<<codec))) continue;
        unsigned list=param(0,4),first=(list>>16)&255,count=list&255;
        for(unsigned i=0;i<count && first+i<128 && !failed;i++)
            if((param(first+i,5)&255)==1 && output(first+i)) return 1;
    }
    return 0;
}
static int tone(unsigned s){
    /* Two 4 KiB periods of 48 kHz 16-bit stereo, 750 Hz, peak -24 dBFS. */
    for(unsigned i=0;i<2048;i++){
        int x=(int)(i&63);
        uint16_t v=(uint16_t)(((x<32?x:64-x)-16)*128);
        page[1024+i]=v|((uint32_t)v<<16);
    }
    page[768]=phys+4096;
    page[770]=4096;
    page[772]=phys+8192;
    page[774]=4096;
    D(s)=1;
    wait_ms(1);
    D(s)=0;
    wait_ms(1);
    if(B(s)&3) return 0;
    D(s+24)=phys+3072;
    D(s+28)=0;
    W(s+12)=1;
    D(s+8)=8192;
    W(s+18)=0x11;
    B(s+3)=28;
    __asm__ volatile("mfence":::"memory");
    D(s)=(1u<<20)|2;
    unsigned moved=0,last=D(s+4);
    for(unsigned i=0;i<32 && !(B(s+3)&24);i++){
        wait_ms(10);
        unsigned now=D(s+4);
        if(now!=last && now<8192) moved++;
        last=now;
    }
    B(s)=0;
    wait_ms(1);
    return moved>5 && !(B(s)&2) && !(B(s+3)&24);
}
const char *ABI tezz_audio_test(void);
const char *tezz_desktop_sound(void){ return tezz_audio_test(); }
static const char *initialize(void){
    if(!bind() || W(0)==65535 || !(W(0)&0xf000)) return "No supported Intel HDA output";
    if(!page){
        int64_t p=pmem__alloc_n(3);
        if(p<=0 || p>0xffffd000) return "No HDA DMA memory";
        phys=p;
        page=(void *)(uintptr_t)vmem__phys_to_virt(p);
    }
    D(32)=0;
    D(8)=0;
    wait_ms(2);
    if(D(8)&1) return "HDA reset failed";
    D(8)=1;
    wait_ms(5);
    if(!(D(8)&1) || !(W(14)&32767)) return "No HDA codec response";
    if(!(B(0x4e)&64) || !(B(0x5e)&64)) return "HDA ring size unsupported";
    memset((void *)page,0,12288);
    B(0x4e)=2; B(0x5e)=2;
    D(0x40)=phys; D(0x44)=0;
    D(0x50)=phys+1024; D(0x54)=0;
    W(0x48)=0; W(0x4a)=0x8000; W(0x4a)=0;
    W(0x58)=0x8000; W(0x5a)=1;
    wp=rp=failed=0;
    B(0x5c)=3; B(0x4c)=2;
    int ready=configure();
    B(0x4c)=0; B(0x5c)=0;
    if(!ready) return failed?"HDA command timeout":"No compatible analog speaker route";
    return NULL;
}
#include "wav.h"
extern void *memcpy(void *,const void *,size_t);
extern int64_t ABI pmem__free_n(int64_t,int64_t);
/* The controller owns a separate 1 MiB ring. Clone source PCM so a file
 * change or unmount cannot invalidate a playing stream. */
enum { PERIOD=16384, PERIODS=64, RING=PERIOD*PERIODS };
static unsigned stream,volume=25,previous;
static uint32_t ring_phys;
static volatile uint32_t *ring_data;
static Wave audio;
static int64_t source,source_pages,last_poll,last_progress;
static uint64_t cursor,total;
static void audio_stop(void){
    if(stream){
        B(stream)=0;
        wait_ms(1);
        D(8)=0;
        wait_ms(2);
        D(8)=1;
        stream=0;
    }
    if(source) pmem__free_n(source,source_pages);
    source=0;
    audio=(Wave){0};
}
static unsigned output_stream(void){return 128+32*((W(0)>>8)&15);}
const char *ABI tezz_audio_test(void){
    audio_stop();
    const char *error=initialize();
    if(error) return error;
    stream=output_stream();
    int ok=tone(stream);
    audio_stop();
    return ok?"HDA stereo DMA completed":"HDA playback stalled";
}
static void fill_period(unsigned i){
    wav_render(&audio,ring_data+i*(PERIOD/4),PERIOD/4,volume);
    __asm__ volatile("mfence":::"memory");
}
static void poll_stream(void){
    if(!source || !stream) return;
    int64_t now=pit__uptime_ms();
    if(now==last_poll) return;
    unsigned pos=D(stream+4);
    if(pos>=RING || (B(stream+3)&24) || now-last_poll>=5000){ audio_stop();return; }
    last_poll=now;
    unsigned delta=(pos+RING-previous)%RING;
    if(delta) last_progress=now;
    else if(now-last_progress>=1000){ audio_stop();return; }
    uint64_t start=cursor/PERIOD;
    cursor+=delta;
    previous=pos;
    if(cursor>=total){audio_stop();return;}
    for(;start<cursor/PERIOD;start++) fill_period(start%PERIODS);
}
int64_t ABI tezz_audio_poll(void){poll_stream();return !!source;}
int64_t ABI tezz_audio_control(int64_t level){
    if(level==-2) audio_stop();
    if(level>=0 && level<=100){
        volume=(unsigned)level;
        if(!volume) audio_stop();
        else if(source){
            poll_stream();
            if(source){
                /* Skip DMA's current and prefetched periods. Restore the
                 * resampler to the start of each subsequent period. */
                uint64_t period=cursor/PERIOD;
                uint64_t phase=(period+2)*(PERIOD/4)*audio.rate;
                audio.index=phase/48000;
                audio.phase=phase%48000;
                for(unsigned i=2;i<PERIODS;i++) fill_period((period+i)%PERIODS);
            }
        }
    }
    return volume;
}
const char *ABI tezz_audio_play(const uint8_t *data,int64_t bytes){
    Wave w;
    if(bytes<44 || bytes>33554432 || !wav_parse(&w,data,(unsigned)bytes))
        return "Expected mono/stereo 8/16-bit PCM WAV up to 32 MiB";
    if(!volume) return "Set sound volume above 0";
    audio_stop();
    const char *error=initialize();
    if(error) return error;
    if(!ring_data){
        int64_t p=pmem__alloc_n(RING/4096);
        if(p<=0 || p>0x100000000LL-RING){
            if(p>0) pmem__free_n(p,RING/4096);
            return "No HDA ring memory";
        }
        ring_phys=(uint32_t)p;
        ring_data=(void *)(uintptr_t)vmem__phys_to_virt(p);
    }
    unsigned n=w.frames*w.channels*(w.bits/8);
    source_pages=(n+4095)/4096;
    int64_t copy=pmem__alloc_n(source_pages);
    if(copy<=0) return "No PCM memory";
    source=copy;
    w.data=memcpy((void *)(uintptr_t)vmem__phys_to_virt(copy),w.data,n);
    audio=w;
    cursor=previous=0;
    total=4*((w.frames*48000ULL+w.rate-1)/w.rate);
    for(unsigned i=0;i<PERIODS;i++){
        page[768+4*i]=ring_phys+i*PERIOD;
        page[770+4*i]=PERIOD;
        fill_period(i);
    }
    unsigned s=stream=output_stream();
    D(s)=1;wait_ms(1);
    D(s)=0;wait_ms(1);
    if(B(s)&3){audio_stop();return "HDA stream reset failed";}
    D(s+24)=phys+3072;D(s+28)=0;
    W(s+12)=PERIODS-1;D(s+8)=RING;
    W(s+18)=0x11;B(s+3)=28;
    last_poll=last_progress=pit__uptime_ms();
    __asm__ volatile("mfence":::"memory");
    D(s)=(1u<<20)|2;
    return "Playing WAV";
}
