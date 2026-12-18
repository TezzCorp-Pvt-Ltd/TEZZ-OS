#include <assert.h>
#include <string.h>
#include <stdio.h>
#include "../desktop/web.h"

static void script(const char *code,const char *expect,int cap){
    uint8_t out[256]={0};
    int n=tezz_web_script((const uint8_t*)code,strlen(code),out,cap);
    if(!expect)assert(n<0);
    else assert(n==(int)strlen(expect)&&!memcmp(expect,out,n));
    assert(out[cap]==0);
}
#define RGB(s) tezz_web_rgb((const uint8_t*)(s),sizeof(s)-1)
int main(void){
    script("const n=2+5*8; let title='Result';document.writeln(title+': ',n); document.write((7-2)*3%4);","Result: 42\n3",200);
    script("document.write('a'+'b');","ab",2);
    script("document.write('abc');",NULL,2);
    script("document.write('abc');fetch('x')",NULL,100);
    script("document.write(n)",NULL,200);
    script("document.write('<b>')",NULL,200);
    script("document.write(2147483647+1)",NULL,200);
    script("document.write(5/0)",NULL,200);
    script("document.write((((((((((((((((((((((((((((((2))))))))))))))))))))))))))))))",NULL,200);
    assert(RGB("rgb(0, 50%, 255)")==0x008100);
    assert(RGB("RGB(255,255,255)")==0x1000000);
    assert(!RGB("rgb(256,255,0)")&&!RGB("rgb(0,0,0)X"));
    script("let k=40;k=k+2;document.write(`a${'b'+'c'} ${k}`);","abc 42",6);
    script("const k=0;k=1;",NULL,12);
    script("document.write(`a${1+2`)",NULL,12);
    assert(RGB("rgb(100% 0% 50%)")==0xff0081);
    assert(!RGB("rgb(1,2 3)")&&!RGB("rgb(1 2,3)"));
    assert(RGB("hsl(120deg 100% 50%)")==0x00ff01);
    assert(RGB("hsla(-120,100%,50%,1)")==0x000100);
    assert(RGB("hsl(390 100% 50% / 100%)")==0xff8001);
    assert(RGB("hsl(180 0% 50%)")==0x808081);
    assert(RGB("rgba(255,0,0,1)")==0xff0001);
    assert(!RGB("rgba(255,0,0,0)")&&!RGB("hsl(100 90 50%)"));
    puts("Web expressions, RGB and HSL passed");
}
