/* clang -Wall -Werror scratch/test_usb_av.c -o build/test_usb_av.exe */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/usb_av.h"
#include "../drivers/ibt.h"
static unsigned count[4],sends;
static int record(void *ctx,unsigned type,const uint8_t *buf,unsigned n){
    assert(type<4 && n && n<=252 && !(n&3));
    count[type]+=n;
    return ++sends==*(unsigned *)ctx;
}
static void firmware(void){
    uint8_t event[]={255,5,6,0,0x0e,0xfc,0};
    assert(ibt_result(event,7)==1 && !ibt_result(event,6));
    event[4]=9;
    assert(ibt_result(event,7)==1);
    event[3]=1;
    assert(ibt_result(event,7)<0);
    event[3]=0;event[6]=7;
    assert(ibt_result(event,7)<0);
    event[2]=2;
    assert(!ibt_result(event,7));
    static uint8_t image[584092];
    FILE *f=fopen("vendor/intel/ibt-12-16.sfi","rb");
    assert(f && fread(image,1,sizeof image,f)==sizeof image && fgetc(f)==EOF);
    fclose(f);
    uint32_t boot=0;
    unsigned fail=0;
    assert(!ibt_image(image,sizeof image,&boot,NULL,NULL));
    assert(!ibt_image(image,sizeof image,&boot,record,&fail));
    assert(count[0]==128 && count[2]==256 && count[3]==256 && count[1]==sizeof image-644);
    fail=sends+7;
    assert(ibt_image(image,sizeof image,&boot,record,&fail)<0 && sends==fail);
    assert(ibt_image(image,645,&boot,NULL,NULL)<0);
    puts("PASS Intel firmware framing and interrupted send");
}
int main(void){
    firmware();
    UsbAV a;
    uint8_t bt[]={9,4,0,0,3,224,1,1,0,7,5,129,3,16,0,1,7,5,130,2,64,0,0,7,5,2,2,64,0,0};
    assert(av_parse(&a,bt,sizeof bt,1) && a.ep==3 && a.packet==16);
    assert(a.rx==5 && a.tx==4 && a.rx_size==64 && a.tx_size==64);
    bt[13]=65;
    assert(!av_parse(&a,bt,sizeof bt,1));
    uint8_t cam[]={9,4,0,0,1,14,1,0,0,12,36,1,16,1,0,0,0,0,0,0,0,
        9,4,1,0,0,14,2,0,0,11,36,6,1,1,0,0,0,0,0,0,
        26,36,7,1,0,128,2,224,1,0,0,0,0,0,0,0,0,0,0,0,0,21,22,5,0,0,
        9,4,1,1,1,14,2,0,0,7,5,130,1,0,4,1};
    assert(av_parse(&a,cam,sizeof cam,0) && a.ep==5 && a.version==0x110 &&
        a.alt==1 && a.packet==1024 && a.width==640 && a.height==480 && a.interval==333333);
    assert(!av_parse(&a,cam,sizeof cam-1,0));
    uint8_t hd[sizeof cam+32];
    memcpy(hd,cam,sizeof cam);
    memcpy(hd+sizeof cam,cam+sizeof cam-16,16);
    memcpy(hd+sizeof cam+16,cam+sizeof cam-16,16);
    hd[sizeof cam+3]=2;hd[sizeof cam+14]=20;
    hd[sizeof cam+19]=3;hd[sizeof cam+30]=12;
    assert(av_parse(&a,hd,sizeof hd,0) && a.alt==2 && a.burst==2);
    assert(av_choose(&a,2048) && a.alt==3 && a.burst==1);
    assert(av_choose(&a,1024) && a.alt==1 && !a.burst);
    assert(av_choose(&a,3072) && a.alt==2 && a.burst==2);
    assert(!av_choose(&a,3073));
    cam[0]=0;
    assert(!av_parse(&a,cam,sizeof cam,0));
    LeSeen s={0};
    uint8_t adv[]={62,12,2,1,0,1,1,2,3,4,5,6,0,0xc1};
    assert(le_event(&s,adv,sizeof adv) && s.count==1);
    assert(le_event(&s,adv,sizeof adv) && s.count==1);
    adv[3]=2; adv[6]=33;
    assert(!le_event(&s,adv,sizeof adv) && s.count==1);
    adv[3]=1;
    adv[12]=31;
    assert(!le_event(&s,adv,sizeof adv));
    VideoFrame f={0};
    uint8_t out[4],x[]={2,0,255,216},y[]={2,2,255,217};
    assert(!av_packet(&f,out,4,x,4));
    assert(av_packet(&f,out,4,y,4)==4);
    assert(!av_packet(&f,out,4,x,4));
    assert(!av_packet(&f,out,3,y,4));
    assert(!av_packet(&f,out,4,x,4));
    y[1]=3;
    assert(!av_packet(&f,out,4,y,4));
    return 0;
}
