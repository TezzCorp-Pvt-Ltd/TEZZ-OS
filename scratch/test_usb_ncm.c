#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/usb_ncm.h"

int main(void){
    uint8_t cfg[]={
        9,2,0,0,2,1,0,128,50,
        9,4,2,0,1,2,13,0,0,
        5,36,6,2,5,
        13,36,15,7,0,0,0,0,234,5,0,0,0,
        6,36,26,0,1,17,
        7,5,0x83,3,16,0,8,
        9,4,5,0,0,10,0,1,0,
        9,4,5,1,2,10,0,1,0,
        7,5,0x85,2,0,2,0,
        7,5,4,2,0,2,0
    };
    RndisEndpoints ep;
    UsbNcm mode;
    cfg[2]=sizeof(cfg);
    assert(!rndis_endpoints(cfg,sizeof(cfg),&ep));
    assert(ncm_endpoints(cfg,sizeof(cfg),&ep,&mode));
    assert(ep.control==2 && ep.in==11 && ep.out==8 && ep.out_size==512);
    assert(mode.mac_index==7 && mode.data==5 && mode.alt==1 && mode.capabilities==17);
    for(unsigned i=0;i<sizeof(cfg);i++){
        cfg[2]=i;
        assert(!ncm_endpoints(cfg,i,&ep,&mode));
    }
    cfg[2]=sizeof(cfg);
    cfg[22]=4;
    assert(!ncm_endpoints(cfg,sizeof(cfg),&ep,&mode));
    cfg[22]=5;
    cfg[65]=2; /* MBIM */
    assert(!ncm_endpoints(cfg,sizeof(cfg),&ep,&mode));
    uint8_t text[26]={26,3}, mac[6];
    for(unsigned i=0;i<12;i++) text[2+i*2]="0254Ef8712AB"[i];
    assert(ncm_address(text,mac) && mac[0]==2 && mac[2]==239 && mac[5]==171);
    text[4]='1';
    assert(!ncm_address(text,mac));
    uint8_t params[28]={28,0,3,0,0,64,0,0,4,0,0,0,4,0,0,0,0,64,0,0,4,0,0,0,4,0,0,0};
    assert(ncm_parameters(&mode,params) && mode.rx_size==4096);
    params[5]=8;
    assert(ncm_parameters(&mode,params) && mode.rx_size==2048);
    params[20]=0;
    assert(!ncm_parameters(&mode,params));
    params[20]=4;
    uint8_t frame[1514], p[4096];
    memset(frame,0xad,sizeof(frame));
    NcmSpan f[4];
    for(unsigned len=14;len<=1514;len++){
        unsigned size=ncm_encode(&mode,p,512,frame,len);
        assert(size && size%512 && size<=2048);
        assert(ncm_decode(p,size,f,4)==1 && f[0].len==len && (f[0].start+14)%4==0);
        assert(!memcmp(p+f[0].start,frame,len));
        assert(!ncm_decode(p,size-1,f,4));
    }
    ncm_encode(&mode,p,512,frame,14);
    ncm_put16(p+8,100);
    ncm_put16(p+18,48);
    memcpy(p+48,p+12,16);
    ncm_put16(p+54,0);
    ncm_put16(p+56,66);
    assert(ncm_decode(p,100,f,4)==2 && f[1].start==66);
    assert(!ncm_decode(p,100,f,1));
    ncm_put16(p+54,12);
    assert(!ncm_decode(p,100,f,4));
    ncm_put16(p+54,0);
    ncm_put16(p+56,30);
    assert(!ncm_decode(p,100,f,4));
    ncm_put16(p+56,48);
    assert(!ncm_decode(p,100,f,4));
    ncm_put16(p+56,99);
    assert(!ncm_decode(p,100,f,4));
    ncm_put16(p+56,66);
    p[51]='1';
    assert(!ncm_decode(p,100,f,4));
    assert(!rndis_packet(p,100,&f[0].start,&f[0].len));
    rndis_put(p,1);
    assert(rndis_get(p)==1);
    puts("CDC NCM descriptors, parameters, address, 1501 frame sizes, chains and malformed NTBs passed");
}
