/* Little-endian PCM RIFF. Never read past the declared container or chunk. */
#ifndef TEZZ_WAV_H
#define TEZZ_WAV_H
#include <stdint.h>
typedef struct {
    const uint8_t *data;
    unsigned rate,channels,bits,frames,index,phase;
} Wave;
static unsigned wav16(const uint8_t *p){return p[0]|(unsigned)p[1]<<8;}
static unsigned wav32(const uint8_t *p){return wav16(p)|wav16(p+2)<<16;}
static int wav_parse(Wave *w,const uint8_t *p,unsigned n){
    *w=(Wave){0};
    if(!p || n<12 || wav32(p)!=0x46464952 || wav32(p+8)!=0x45564157 ||
       wav32(p+4)>n-8 || wav32(p+4)<4) return 0;
    n=wav32(p+4)+8;
    unsigned stride=0;
    for(unsigned i=12;n-i>=8;){
        unsigned tag=wav32(p+i),length=wav32(p+i+4);
        i+=8;
        if(length>n-i) return 0;
        if(tag==0x20746d66){
            if(stride || length<16 || wav16(p+i)!=1) return 0;
            w->channels=wav16(p+i+2);
            w->rate=wav32(p+i+4);
            w->bits=wav16(p+i+14);
            stride=w->channels*w->bits/8;
            if(w->channels<1 || w->channels>2 || (w->bits!=8 && w->bits!=16) ||
               w->rate<8000 || w->rate>96000 || stride!=wav16(p+i+12) ||
               w->rate*stride!=wav32(p+i+8)) return 0;
        }else if(tag==0x61746164){
            if(!stride || !length || length%stride) return 0;
            w->data=p+i;
            w->frames=length/stride;
            return 1;
        }
        i+=length;
        if(i==n) break;
        i+=length&1;
    }
    return 0;
}
static int wav_sample(const uint8_t *p,unsigned bytes){
    return bytes==1?((int)*p-128)*256:(int16_t)wav16(p);
}
static unsigned wav_render(Wave *w,volatile uint32_t *out,unsigned count,unsigned gain){
    unsigned bytes=w->bits/8,step=bytes*w->channels,i=0;
    for(;i<count && w->index<w->frames;i++){
        const uint8_t *p=w->data+w->index*step;
        unsigned next=w->index+1<w->frames?step:0;
        uint32_t pair=0;
        for(unsigned c=0;c<w->channels;c++,p+=bytes){
            int x=wav_sample(p,bytes),y=wav_sample(p+next,bytes);
            int sample=(x*(48000-(int)w->phase)+y*(int)w->phase)/48000;
            pair|=(unsigned)(uint16_t)(sample*(int)gain/100)<<(16*c);
        }
        out[i]=w->channels==1?pair|(pair<<16):pair;
        w->phase+=w->rate;
        w->index+=w->phase/48000;
        w->phase%=48000;
    }
    unsigned filled=i;
    while(i<count) out[i++]=0;
    return filled;
}
#endif
