#include "../desktop/web.h"
#include "worker.h"
__attribute__((section(".text.start"),noreturn))
void worker(long mode,long len,long cap){
    long result = -1;
    if(mode==1){
        volatile long *flag=(void *)OUTPUT;
        *flag=len;
        for(unsigned i=0;i<1000000 && *flag==len;i++)__asm__ volatile("pause");
        result=*flag;
    }else if(mode==2){
        result=*(volatile long *)0xffffffff80000000ULL;
    }else if(mode==3){
        __asm__ volatile("cli");
    }else if(mode==4){
        *(volatile unsigned char *)OUTPUT=0xc3;
        ((void (*)(void))OUTPUT)();
    }else if(!mode){
        result=tezz_web_script((void *)INPUT,len,(void *)OUTPUT,cap);
    }
    __asm__ volatile("int $0x80"::"a"(result):"memory");
    __builtin_unreachable();
}
