#ifndef TEZZ_USB_RNDIS_H
#define TEZZ_USB_RNDIS_H
#include <stdint.h>

/* USB Remote NDIS on a CDC control interface and its associated data
 * interface. Do not bind arbitrary CDC serial, ADB or mass-storage pipes. */
typedef struct {
    unsigned control, in, out, in_size, out_size;
    unsigned notify, notify_size, notify_interval;
} RndisEndpoints;

static int rndis_endpoints(const uint8_t *cfg, unsigned n, RndisEndpoints *ep){
    unsigned owner = 256, data = 256;
    int control_iface = 0, data_iface = 0;
    if(n < 9 || cfg[0] < 9 || cfg[1] != 2 || !cfg[5] ||
       (cfg[2] | ((unsigned)cfg[3] << 8)) != n) return 0;
    *ep = (RndisEndpoints){0};
    for(unsigned i = 0; i < n;){
        const uint8_t *p = cfg + i;
        if(n - i < 2 || p[0] < 2 || p[0] > n - i) return 0;
        if(p[1] == 4){
            if(p[0] < 9) return 0;
            control_iface = !p[3] && ((p[5] == 0xe0 && p[6] == 1 && p[7] == 3) ||
                                       (p[5] == 2 && p[6] == 2 && p[7] == 0xff) ||
                                       (p[5] == 0xef && (p[6] == 1 || p[6] == 4) && p[7] == 1));
            if(control_iface){
                owner = p[2];
                data = owner + 1;
                *ep = (RndisEndpoints){.control = owner};
            }
            data_iface = !p[3] && p[5] == 10 && data == p[2] && owner < 256;
            if(data_iface) ep->in = ep->out = 0;
        }else if(control_iface && p[1] == 0x24 && p[0] >= 5 && p[2] == 6){
            if(p[3] != owner || p[4] == owner) return 0;
            data = p[4];
        }else if(control_iface && p[1] == 5 && p[0] >= 7 && (p[3] & 3) == 3 &&
                 (p[2] & 0xf0) == 0x80 && (p[2] & 15)){
            unsigned packet = p[4] | ((unsigned)p[5] << 8);
            if(packet >= 8 && packet <= 64 && p[6]){
                ep->notify = (p[2] & 15)*2 + 1;
                ep->notify_size = packet;
                ep->notify_interval = p[6];
            }
        }else if(data_iface && p[1] == 5 && p[0] >= 7 && (p[3] & 3) == 2){
            unsigned index = p[2] & 15;
            unsigned packet = p[4] | ((unsigned)p[5] << 8);
            if(!index || (p[2] & 0x70) || packet < 8 || packet > 1024 ||
               (packet & (packet-1))) return 0;
            if(p[2] & 0x80){
                ep->in = index*2 + 1;
                ep->in_size = packet;
            }else{
                ep->out = index*2;
                ep->out_size = packet;
            }
            if(ep->in && ep->out) return ep->notify != ep->in;
        }
        i += p[0];
    }
    return 0;
}

static uint32_t rndis_get(const uint8_t *p){
    return p[0] | (uint32_t)p[1]<<8 | (uint32_t)p[2]<<16 | (uint32_t)p[3]<<24;
}

static void rndis_put(uint8_t *p, uint32_t v){
    p[0] = v;
    p[1] = v>>8;
    p[2] = v>>16;
    p[3] = v>>24;
}

/* DataOffset is relative to itself. Check with subtraction so a large
 * offset cannot wrap back inside the DMA page. */
static unsigned rndis_packet(const uint8_t *p, unsigned n, unsigned *start, unsigned *len){
    if(n < 44 || rndis_get(p) != 1) return 0;
    unsigned span = rndis_get(p+4), offset = rndis_get(p+8), size = rndis_get(p+12);
    if(span < 44 || span > n || offset < 36 || offset > span-8 || (offset & 3) ||
       size < 14 || size > 1514 || size > span-8-offset) return 0;
    *start = offset+8;
    *len = size;
    return span;
}

#endif
