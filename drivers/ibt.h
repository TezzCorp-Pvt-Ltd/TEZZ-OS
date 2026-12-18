/* Intel WsP secure firmware transport. Keep the signed container intact.
 * Only parse HCI command framing and the documented boot parameter. */
#ifndef TEZZ_IBT_H
#define TEZZ_IBT_H
#include <stdint.h>
/* Intel vendor event 06 carries result, diagnostic opcode and status.
 * The opcode can refer to a command within the signed image. Only
 * consume this event during the download, never as a command ACK. */
static int ibt_result(const uint8_t *p,unsigned n){
    if(n!=7 || p[0]!=255 || p[1]!=5 || p[2]!=6) return 0;
    return p[3] || p[6] ? -1 : 1;
}
typedef int (*IbtSend)(void *,unsigned,const uint8_t *,unsigned);
static int ibt_fragment(IbtSend send,void *ctx,unsigned type,const uint8_t *buf,unsigned n){
    while(n){
        unsigned chunk=n>252?252:n;
        if(send(ctx,type,buf,chunk)) return -1;
        buf+=chunk;
        n-=chunk;
    }
    return 0;
}
static int ibt_image(const uint8_t *image,unsigned size,uint32_t *boot,IbtSend send,void *ctx){
    if(size<=644 || size%4) return -1;
    unsigned start=644,found=0;
    if(send && (ibt_fragment(send,ctx,0,image,128) ||
                ibt_fragment(send,ctx,3,image+128,256) ||
                ibt_fragment(send,ctx,2,image+388,256))) return -1;
    for(unsigned pos=start;pos<size;){
        if(size-pos<3 || size-pos-3<image[pos+2]) return -1;
        if(image[pos]==0x0e && image[pos+1]==0xfc){
            if(image[pos+2]<4 || found++) return -1;
            memcpy(boot,image+pos+3,4);
        }
        pos+=3+image[pos+2];
        if(!(pos%4)){
            if(send && ibt_fragment(send,ctx,1,image+start,pos-start)) return -1;
            start=pos;
        }
    }
    return found==1 && start==size?0:-1;
}
#endif
