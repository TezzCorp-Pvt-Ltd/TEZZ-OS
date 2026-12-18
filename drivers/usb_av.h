/* USB HCI and UVC descriptor selection. Only alternate zero is active at
 * enumeration. Video streaming is opt-in, including on a hotplug. */
#ifndef TEZZ_USB_AV_H
#define TEZZ_USB_AV_H
#include <stdint.h>
typedef struct {
    unsigned control, version, unit, video, format, frame, width, height, interval;
    unsigned ep, packet, period, alt, bulk, burst;
    unsigned rx,tx,rx_size,tx_size,ready;
    unsigned choices;
    struct { unsigned ep,packet,period,alt,burst; } choices_by_alt[32];
} UsbAV;
static unsigned av16(const uint8_t *p){ return p[0]|p[1]<<8; }
/* High-speed wMaxPacketSize encodes one to three transactions per service interval. */
static int av_choose(UsbAV *a,unsigned payload){
    if(a->bulk) return payload && payload<=2048;
    unsigned chosen=0;
    for(unsigned i=0;i<a->choices;i++){
        unsigned bytes=a->choices_by_alt[i].packet*(1+a->choices_by_alt[i].burst);
        if(payload ? (bytes<payload || (chosen && bytes>=chosen)) : bytes<=chosen) continue;
        chosen=bytes;
        a->ep=a->choices_by_alt[i].ep; a->alt=a->choices_by_alt[i].alt;
        a->period=a->choices_by_alt[i].period; a->burst=a->choices_by_alt[i].burst;
        a->packet=a->choices_by_alt[i].packet;
    }
    return chosen!=0;
}
static int av_parse(UsbAV *a,const uint8_t *p,unsigned size,int bt){
    *a=(UsbAV){0};
    unsigned kind=0,alt=0,fmt=0,iface=0;
    for(unsigned i=0;i<size;){
        if(size-i<2 || p[i]<2 || p[i]>size-i) return 0;
        const uint8_t *d=p+i;
        unsigned n=*d;
        i+=n;
        if(d[1]==4){
            if(n<9) return 0;
            iface=d[2]; alt=d[3]; fmt=0; kind=0;
            if(bt && !alt && !iface && d[5]==224 && d[6]==1 && d[7]==1) kind=3;
            if(!bt && d[5]==14 && d[6]==1 && !alt){ kind=1; a->control=iface; }
            if(!bt && d[5]==14 && d[6]==2) kind=2;
        }else if(d[1]==36 && n>=3){
            if(kind==1 && d[2]==1 && n>=12) a->version=av16(d+3);
            if(kind==1 && d[2]==5 && n>=10 && d[7] && (d[8]&1)) a->unit=d[3];
            if(kind!=2 || alt) continue;
            if(d[2]==6 && n>=11) fmt=d[3];
            else if(d[2]==7 && fmt && n>=26){
                unsigned w=av16(d+5),h=av16(d+7);
                uint32_t period=av16(d+21)|((uint32_t)av16(d+23)<<16);
                if(!w || !h || w>1280 || h>720 || !period || !d[3]) continue;
                if(!a->frame || (iface==a->video && w*h<a->width*a->height)){
                    a->video=iface; a->format=fmt; a->frame=d[3];
                    a->width=w; a->height=h; a->interval=period;
                }
            }else if(d[2]!=7) fmt=0;
        }else if(d[1]==5 && n>=7 && (d[2]&0xf0)==128 && (d[2]&15)){
            unsigned raw=av16(d+4), packet=raw&2047, burst=raw>>11, mode=d[3]&3;
            if(!packet || packet>1024 || burst>2 || (burst && mode!=1)) continue;
            if(kind==3 && mode==2 && packet<=512){
                a->rx=2*(d[2]&15)+1; a->rx_size=packet;
                continue;
            }
            if(kind==3 && mode==3 && packet<=64 && d[6]) a->control=iface;
            else if(kind==2 && a->frame && iface==a->video &&
                    ((mode==1 && alt && d[6] && d[6]<=16) || (mode==2 && !alt))){
                if(mode==1){
                    if(a->choices<32){
                        unsigned ix=a->choices++;
                        a->choices_by_alt[ix].packet=packet;
                        a->choices_by_alt[ix].burst=burst;
                        a->choices_by_alt[ix].period=d[6];
                        a->choices_by_alt[ix].ep=2*(d[2]&15)+1;
                        a->choices_by_alt[ix].alt=alt;
                    }
                    continue;
                }
                a->bulk=1;
            }else continue;
            a->ep=2*(d[2]&15)+1; a->packet=packet; a->period=d[6]; a->alt=alt;
        }else if(kind==3 && d[1]==5 && n>=7 && d[2] && d[2]<16 &&
                 (d[3]&3)==2 && av16(d+4) && av16(d+4)<=512){
            a->tx=d[2]*2; a->tx_size=av16(d+4);
        }
    }
    if(!bt && !a->bulk) av_choose(a,0);
    return bt?a->ep!=0:a->version>=0x0100;
}

/* Count distinct advertisers within a local scan. Do not save addresses. */
typedef struct { unsigned count; uint8_t addr[32][7]; } LeSeen;
static int le_event(LeSeen *seen,const uint8_t *p,unsigned n){
    if(n<4 || p[0]!=62 || p[1]+2u!=n || p[2]!=2) return 0;
    unsigned k=4;
    for(unsigned i=0;i<p[3];i++){
        if(n-k<10 || p[k+8]>31 || n-k<10u+p[k+8]) return 0;
        k+=10+p[k+8];
    }
    if(k!=n) return 0;
    k=4;
    for(unsigned i=0;i<p[3];i++){
        unsigned j=0;
        while(j<seen->count && memcmp(seen->addr[j],p+k+1,7)) ++j;
        if(j==seen->count && j<32){ memcpy(seen->addr[j],p+k+1,7); ++seen->count; }
        k+=10+p[k+8];
    }
    return k==n;
}

typedef struct { unsigned length,fid,started; } VideoFrame;
static int av_packet(VideoFrame *f,uint8_t *dest,unsigned limit,const uint8_t *p,unsigned n){
    if(!n) return 0;
    if(n<2 || p[0]<2 || p[0]>n || (p[1]&64)){ f->started=0; return 0; }
    unsigned fid=p[1]&1,bytes=n-p[0];
    if(!f->started || f->fid!=fid){
        f->length=0; f->fid=fid; f->started=1;
    }
    if(bytes>limit-f->length){ f->started=0; return 0; }
    memcpy(dest+f->length,p+p[0],bytes);
    f->length+=bytes;
    if(!(p[1]&2)) return 0;
    f->started=0;
    unsigned len=f->length;
    return len>=4 && dest[0]==255 && dest[1]==216 &&
           dest[len-2]==255 && dest[len-1]==217 ? (int)len:0;
}
#endif
