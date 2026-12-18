#include <assert.h>
#include <stdio.h>
#include "../drivers/wav.h"
int main(void){
    uint8_t p[]={
        'R','I','F','F',50,0,0,0,'W','A','V','E',
        'f','m','t',' ',16,0,0,0,1,0,1,0,0xc0,0x5d,0,0,0xc0,0x5d,0,0,1,0,8,0,
        'J','U','N','K',1,0,0,0,3,0,
        'd','a','t','a',4,0,0,0,0,128,255,128
    };
    Wave w;
    for(unsigned i=0;i<sizeof p;i++) assert(!wav_parse(&w,p,i));
    assert(wav_parse(&w,p,sizeof p));
    uint32_t pair[10];
    assert(wav_render(&w,pair,3,100)==3 && pair[0]==0x80008000 && pair[1]==0xc000c000 && !pair[2]);
    assert(wav_render(&w,pair,10,50)==5 && pair[1]==0x3f803f80 && !pair[5] && !pair[9]);
    p[22]=2;p[24]=0x80;p[25]=0xbb;p[28]=0;p[29]=0xee;p[30]=2;p[32]=4;p[34]=16;
    assert(wav_parse(&w,p,sizeof p) && wav_render(&w,pair,2,100)==1);
    assert(pair[0]==0x80ff8000 && !pair[1]);
    p[50]=255;assert(!wav_parse(&w,p,sizeof p));
    p[50]=4;p[20]=3;assert(!wav_parse(&w,p,sizeof p));
    puts("PASS WAV framing, sample rate, gain, stereo and EOF");
}
