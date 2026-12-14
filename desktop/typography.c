// Hosted-C GUI provider. The terminal uses its own fixed-cell console font.
#include <stdint.h>
#include <stddef.h>
#include <limits.h>

#define ABI __attribute__((ms_abi))
struct Glyph { uint32_t offset; uint8_t w,h; int8_t x,y; uint16_t advance; };
struct Face { int size; struct Glyph glyph[95]; };
#include "ui_font.inc"

static uint32_t blend(uint32_t bg,uint32_t fg,unsigned a){
    unsigned b=15-a;
    uint32_t r=((bg>>16&255)*b+(fg>>16&255)*a+7)/15;
    uint32_t g=((bg>>8&255)*b+(fg>>8&255)*a+7)/15;
    uint32_t blue=((bg&255)*b+(fg&255)*a+7)/15;
    return 0xff000000u|(r<<16)|(g<<8)|blue;
}

// Use exactly the same 26.6 advances for measurement, caret placement and paint.
long long ABI tn_fb_memory_text(uint32_t *pixels,long long width,long long height,
        long long stride,const char *text,const long long *style,long long *bounds){
    if(!style || !text || style[3]<1 || style[3]>512)return -1;
    if(pixels && (width<1 || width>8192 || height<1 || height>8192 ||
                  stride<width || stride>INT_MAX))return -1;
    const struct Face *face=faces;
    for(unsigned i=1;i<sizeof faces/sizeof *faces;i++){
        if(style[3]*2<faces[i].size+face->size)break;
        face=faces+i;
    }
    int64_t advance=0;
    for(const unsigned char *s=(const unsigned char *)text;*s;s++){
        if((*s&192)==128)continue;
        int ch=*s>=32 && *s<=126 ? *s : '?';
        const struct Glyph *g=&face->glyph[ch-32];
        if(pixels && style[0]>=INT_MIN && style[0]<=INT_MAX && style[1]>=INT_MIN && style[1]<=INT_MAX){
            int64_t x=style[0]+((advance+32)>>6)+g->x;
            int64_t y=style[1]+(style[3]-face->size)/2+g->y;
            for(int j=0;j<g->h;j++){
                int64_t py=y+j;
                if(py<0 || py>=height || py<style[6] || py>=style[8])continue;
                for(int i=0;i<g->w;i++){
                    int64_t px=x+i;
                    if(px<0 || px>=width || px<style[5] || px>=style[7])continue;
                    unsigned index=g->offset+j*g->w+i;
                    unsigned a=(alpha[index/2]>>((index&1)*4))&15;
                    uint32_t *dst=pixels+py*stride+px;
                    if(a)*dst=blend(*dst,style[2],a);
                }
            }
        }
        advance+=g->advance;
    }
    int64_t extent=(advance+32)>>6;
    if(bounds){bounds[0]=bounds[1]=0;bounds[2]=extent;bounds[3]=style[3];}
    return pixels?0:extent;
}

long long ABI len(const unsigned char *text){
    if(!text)return 0;
    const unsigned char *end=text;
    while(*end)end++;
    return end-text;
}
