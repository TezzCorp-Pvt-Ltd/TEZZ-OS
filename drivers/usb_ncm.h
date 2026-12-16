#ifndef TEZZ_USB_NCM_H
#define TEZZ_USB_NCM_H
#include "usb_rndis.h"

/* USB CDC NCM 1.0, NTB16 without CRC. The host posts one page for IN and
 * reserves 2048 bytes per OUT transfer. Never advertise a larger buffer. */
typedef struct {
    unsigned data, alt, mac_index, capabilities;
    unsigned divisor, remainder, alignment, rx_size, sequence;
} UsbNcm;

static unsigned ncm_u16(const uint8_t *p){ return p[0] | (unsigned)p[1]<<8; }
static void ncm_put16(uint8_t *p, unsigned v){ p[0]=v; p[1]=v>>8; }

static int ncm_endpoints(const uint8_t *cfg, unsigned len, RndisEndpoints *ep, UsbNcm *out){
    if(len < 9 || cfg[0] < 9 || cfg[1] != 2 || ncm_u16(cfg+2) != len || !cfg[5]) return 0;
    UsbNcm mode = {0};
    RndisEndpoints pair = {0};
    int control = 0, bulk = 0, has_union = 0, has_ncm = 0;
    for(unsigned i=0; i<len; i+=cfg[i]){
        const uint8_t *p = cfg+i;
        if(len-i < 2 || p[0]<2 || p[0]>len-i) return 0;
        if(p[1]==4){
            if(p[0]<9) return 0;
            control = !p[3] && p[5]==2 && p[6]==13 && p[7]==0;
            if(control){
                mode = (UsbNcm){0};
                pair = (RndisEndpoints){.control=p[2]};
                has_union = has_ncm = 0;
            }
            bulk = has_union && has_ncm && mode.mac_index && p[2]==mode.data &&
                   p[3] && p[5]==10 && !p[6] && p[7]==1;
            if(bulk){
                mode.alt = p[3];
                pair.in = pair.out = 0;
            }
        }else if(control && p[1]==0x24 && p[0]>=3){
            if(p[2]==6 && p[0]>=5 && pair.control==p[3] && p[4]!=p[3]){
                mode.data=p[4];
                has_union=1;
            }else if(p[2]==15 && p[0]>=13 && ncm_u16(p+8)>=1514){
                mode.mac_index=p[3];
            }else if(p[2]==26 && p[0]>=6){
                mode.capabilities=p[5];
                has_ncm=1;
            }
        }else if(bulk && p[1]==5 && p[0]>=7 && (p[3]&3)==2){
            unsigned id=p[2]&15, size=ncm_u16(p+4);
            if(!id || (p[2]&0x70) || size<8 || size>1024 || (size&(size-1))) return 0;
            if(p[2]&128){ pair.in=id*2+1; pair.in_size=size; }
            else { pair.out=id*2; pair.out_size=size; }
            if(pair.in && pair.out){ *out=mode; *ep=pair; return 1; }
        }
    }
    return 0;
}

static int ncm_address(const uint8_t *p, uint8_t *mac){
    if(p[0]!=26 || p[1]!=3) return 0;
    unsigned any=0;
    for(unsigned i=0; i<12; ++i){
        unsigned c=p[2+2*i];
        if(p[3+2*i]) return 0;
        if(c>='0' && c<='9') c-='0';
        else if((c|32)>='a' && (c|32)<='f') c=(c|32)-'a'+10;
        else return 0;
        if(i&1) mac[i/2]|=c;
        else mac[i/2]=c<<4;
        any|=c;
    }
    return any && !(mac[0]&1);
}

static int ncm_parameters(UsbNcm *mode, const uint8_t *p){
    unsigned receive=rndis_get(p+4), divisor=ncm_u16(p+20), align=ncm_u16(p+24);
    if(ncm_u16(p)<28 || !(p[2]&1) || receive<2048 || rndis_get(p+16)<2048 ||
       divisor<4 || divisor>256 || (divisor&(divisor-1)) || ncm_u16(p+22)>=divisor ||
       align<4 || align>256 || (align&(align-1))) return 0;
    mode->rx_size=receive>=4096 ? 4096 : 2048;
    mode->divisor=divisor;
    mode->alignment=align;
    mode->remainder=ncm_u16(p+22);
    return 1;
}

static unsigned ncm_encode(UsbNcm *mode, uint8_t *p, unsigned packet,
                           const uint8_t *frame, unsigned len){
    if(!packet || !mode->divisor || !mode->alignment || len<14 || len>1514) return 0;
    unsigned table=(12+mode->alignment-1)&~(mode->alignment-1);
    unsigned start=table+16;
    /* The divisor applies to the IP payload after the Ethernet header. */
    start+=(mode->remainder-start-14)&(mode->divisor-1);
    unsigned size=start+len;
    if(size>=2048) return 0;
    if(!(size%packet)) ++size;
    for(unsigned i=0;i<start;++i) p[i]=0;
    rndis_put(p,0x484d434e);
    ncm_put16(p+4,12);
    ncm_put16(p+6,mode->sequence++);
    ncm_put16(p+8,size);
    ncm_put16(p+10,table);
    rndis_put(p+table,0x304d434e);
    ncm_put16(p+table+4,16);
    ncm_put16(p+table+8,start);
    ncm_put16(p+table+10,len);
    for(unsigned i=0;i<len;++i) p[start+i]=frame[i];
    if(size>start+len) p[size-1]=0;
    return size;
}

typedef struct { unsigned start, len; } NcmSpan;

/* Validate all datagrams and pointer tables before exposing the first frame.
 * Reject cycles, aliasing and missing terminators, including chained NDPs. */
static unsigned ncm_decode(const uint8_t *p, unsigned n, NcmSpan *frames_out, unsigned capacity){
    if(n<12 || n>4096 || rndis_get(p)!=0x484d434e || ncm_u16(p+4)!=12) return 0;
    unsigned size=ncm_u16(p+8), table=ncm_u16(p+10), count=0, tables=0;
    if(size>n || size<28) return 0;
    NcmSpan pointers[8];
    while(table){
        if(tables>=8 || (table&3) || table<12 || table>size-16 ||
           rndis_get(p+table)!=0x304d434e) return 0;
        unsigned len=ncm_u16(p+table+4);
        if(len<16 || (len&3) || len>size-table) return 0;
        for(unsigned j=0;j<tables;++j)
            if(table<pointers[j].start+pointers[j].len && table+len>pointers[j].start) return 0;
        pointers[tables++]=(NcmSpan){table,len};
        unsigned pos=table+8;
        for(;pos<table+len;pos+=4){
            unsigned start=ncm_u16(p+pos), bytes=ncm_u16(p+pos+2);
            if(!start && !bytes) break;
            if(start<12 || bytes<14 || bytes>1514 || start>size || bytes>size-start ||
               count>=capacity) return 0;
            for(unsigned j=0;j<count;++j)
                if(start<frames_out[j].start+frames_out[j].len && start+bytes>frames_out[j].start) return 0;
            frames_out[count++]=(NcmSpan){start,bytes};
        }
        if(pos==table+len) return 0;
        table=ncm_u16(p+table+6);
    }
    for(unsigned i=0;i<count;++i)
        for(unsigned j=0;j<tables;++j)
            if(frames_out[i].start<pointers[j].start+pointers[j].len &&
               frames_out[i].start+frames_out[i].len>pointers[j].start) return 0;
    return count;
}
#endif
