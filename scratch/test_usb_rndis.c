/* cc -std=c11 -O2 scratch/test_usb_rndis.c -o build/test-rndis */
#include <assert.h>
#include <stdio.h>
#include "../drivers/usb_rndis.h"

int main(void){
    uint8_t config[] = {
        9,2,46,0,2,1,0,128,50,
        9,4,4,0,0,0xe0,1,3,0,
        5,0x24,6,4,7,
        9,4,7,0,2,10,0,0,0,
        7,5,0x81,2,0,2,0,
        7,5,0x02,2,0,2,0
    };
    RndisEndpoints e;
    assert(rndis_endpoints(config,sizeof(config),&e));
    assert(e.control==4 && e.in==3 && e.out==4 && e.in_size==512 && e.out_size==512);
    assert(!e.notify);
    uint8_t notifications[] = {
        9,2,48,0,2,1,0,128,50,9,4,0,0,1,0xef,4,1,0,
        7,5,0x83,3,8,0,9,9,4,1,0,2,10,0,0,0,
        7,5,0x81,2,0,2,0,7,5,2,2,0,2,0
    };
    assert(rndis_endpoints(notifications,sizeof(notifications),&e));
    assert(e.notify==7 && e.notify_size==8 && e.notify_interval==9);
    notifications[20] = 0x81;
    assert(!rndis_endpoints(notifications,sizeof(notifications),&e));
    notifications[20] = 0x83;
    notifications[22] = 128;
    assert(rndis_endpoints(notifications,sizeof(notifications),&e) && !e.notify);
    notifications[2] = 47;
    assert(!rndis_endpoints(notifications,sizeof(notifications),&e));
    for(unsigned i=0; i<sizeof(config); ++i) assert(!rndis_endpoints(config,i,&e));
    config[14]=2;
    config[15]=2;
    config[16]=0xff;
    assert(rndis_endpoints(config,sizeof(config),&e));
    config[16]=1;
    assert(!rndis_endpoints(config,sizeof(config),&e));
    config[16]=0xff;
    config[22]=6;
    assert(!rndis_endpoints(config,sizeof(config),&e));
    config[22]=7;
    config[39]=0;
    assert(!rndis_endpoints(config,sizeof(config),&e));
    uint8_t frame[128]={0};
    unsigned at, n;
    rndis_put(frame,1);
    rndis_put(frame+4,64);
    rndis_put(frame+8,36);
    rndis_put(frame+12,20);
    assert(rndis_packet(frame,sizeof(frame),&at,&n)==64 && at==44 && n==20);
    for(unsigned i=0; i<64; ++i) assert(!rndis_packet(frame,i,&at,&n));
    rndis_put(frame+8,UINT32_MAX-3);
    assert(!rndis_packet(frame,sizeof(frame),&at,&n));
    rndis_put(frame+8,36);
    rndis_put(frame+12,21);
    assert(!rndis_packet(frame,sizeof(frame),&at,&n));
    rndis_put(frame+4,UINT32_MAX);
    assert(!rndis_packet(frame,sizeof(frame),&at,&n));
    puts("USB RNDIS descriptors and framing passed");
    return 0;
}
