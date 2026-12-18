#include <stddef.h>
#include <stdint.h>
#include "usb_ether.h"
#include "usb_rndis.h"
#include "usb_ncm.h"
#include "msc_sync.h"

#define TEZZ_ABI __attribute__((ms_abi))
extern int64_t TEZZ_ABI pci__get_count(void);
extern int64_t TEZZ_ABI pci__get_bus(int64_t);
extern int64_t TEZZ_ABI pci__get_dev(int64_t);
extern int64_t TEZZ_ABI pci__get_func(int64_t);
extern int64_t TEZZ_ABI pci__read_32(int64_t, int64_t, int64_t, int64_t);
extern int64_t TEZZ_ABI pci__write_32(int64_t, int64_t, int64_t, int64_t, int64_t);
extern int64_t TEZZ_ABI pmem__alloc_n(int64_t);
extern int64_t TEZZ_ABI pmem__free_n(int64_t, int64_t);
extern int64_t TEZZ_ABI vmem__phys_to_virt(int64_t);
extern int64_t TEZZ_ABI vmem__map_mmio(int64_t, int64_t);
extern int64_t TEZZ_ABI pit__uptime_ms(void);
extern int64_t TEZZ_ABI serial__log(const char *, const char *);
extern int64_t TEZZ_ABI keyboard__inject_scan(int64_t);
extern int64_t TEZZ_ABI mouse__inject_relative(int64_t, int64_t, int64_t, int64_t);
extern int memcmp(const void *,const void *,size_t);
extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);

#include "usb_av.h"
enum { MMIO_SIZE = 65536, PAGE = 4096, RING_SIZE = 64, DEVICES = 12, SCRATCH_LIMIT = 64,
       MSC_DMA_PAGES = 8, MSC_CHUNK_SECTORS = 64 };
enum { CYCLE = 1, TYPE_SHIFT = 10, IOC = 32, IDT = 64 };
enum { RNDIS = 0x51, MEDIA_DEVICE = 0x52, NCM = 0x53, TETHER_QUEUE = 8, TETHER_PAGES = 1 + TETHER_QUEUE/2 };
enum { NORMAL = 1, SETUP = 2, DATA = 3, STATUS = 4, LINK = 6, ENABLE_SLOT = 9,
       DISABLE_SLOT = 10, ADDRESS_DEVICE = 11, CONFIGURE_EP = 12, EVALUATE = 13, STOP_EP = 15,
       TRANSFER_EVENT = 32, COMMAND_EVENT = 33, PORT_EVENT = 34 };
enum { PORT_CONNECTED = 1, PORT_ENABLED = 2, PORT_RESET = 16, PORT_POWER = 512,
       PORT_CONNECT_CHANGE = 1u << 17, PORT_CHANGES = 0xfe0000,
       PORT_WRITABLE = PORT_POWER | (3u << 14) | (7u << 25),
       SUCCESS = 1, SHORT_PACKET = 13 };

typedef struct { uint64_t parameter; uint32_t status, control; } Trb;
typedef struct { uint64_t base; uint32_t length, pad; } Segment;
typedef struct { Trb *trbs; unsigned index, cycle; } Ring;
typedef struct {
    _Alignas(PAGE) uint32_t input[33 * 16];
    _Alignas(PAGE) uint32_t output[32 * 16];
    _Alignas(1024) Trb command[RING_SIZE], interrupt[RING_SIZE], bulk_out[RING_SIZE], notify[RING_SIZE];
    _Alignas(64) uint8_t descriptor[2048], report[64];
    _Alignas(PAGE) uint8_t av_pages[12][PAGE];
} DeviceMemory;
typedef struct {
    _Alignas(64) uint64_t dcbaa[256], scratch[SCRATCH_LIMIT];
    _Alignas(1024) Trb commands[RING_SIZE], events[RING_SIZE];
    _Alignas(64) Segment segment;
    DeviceMemory device[DEVICES];
} Dma;
typedef struct {
    Ring command, interrupt, bulk_out, notify;
    DeviceMemory *memory;
    uint64_t transfer;
    unsigned slot, port, speed, endpoint, packet, interval, protocol, interface;
    unsigned bulk_out_ep, bulk_out_packet, boot_proto;
    unsigned notify_ep, notify_packet, notify_interval;
    uint64_t notify_transfer;
    uint64_t msc_sectors;
    MscSync sync;
    int udisk;
    uint8_t keyboard[8];
    int buttons;
    int active, quarantined, stopping, parked, mtp;
    UsbNcm ncm;
    uint64_t net_phys;
    uint8_t *net_dma;
    uint64_t net_tx[TETHER_QUEUE];
    unsigned reports;
    UsbAV av;
    struct { uint64_t trb; unsigned bytes,code; } hci_rx[2];
    int64_t first_check;
} Device;

static int usb_network(const Device *dev){
    return dev->protocol == RNDIS || dev->protocol == NCM;
}

static uint8_t *registers, *operational, *interrupter, *doorbells;
static Dma *dma;
static uint64_t dma_base;
static size_t dma_pages;
static Ring commands;
static Device devices[DEVICES];
static unsigned entry_size, event_index, event_cycle, port_count, slot_count, port_power_control;
static int ports_dirty;
static int hid_only;
static unsigned controller_stage, mouse_reports;
static uint8_t probe_stage[256], retries[256];
static uint8_t mouse_port[256], last_error[256], recoveries[256];
static unsigned rescan_requested;
static int boot_scan;
static uint32_t device_ids[256];
static uint32_t first_interface[256], rndis_status[256];
static uint8_t rndis_stage[256];
/* A phone which falls back to MTP after a failed tether attempt clears
   the live port record. Keep its last network-mode result until replaced. */
static struct {
    unsigned port, id, mode, step, status, stage, cc;
} last_network;

static void record_network(const Device *dev){
    unsigned port = dev->port;
    last_network.port = port;
    last_network.id = device_ids[port];
    last_network.mode = dev->protocol == NCM ? 2 : 1;
    last_network.step = rndis_stage[port];
    last_network.status = rndis_status[port];
    last_network.stage = probe_stage[port];
    last_network.cc = last_error[port];
}

/* One cooperative root-hub worker. Only the foreground dispatches events.
   Boot and explicit filesystem requests may still wait synchronously. */
extern void tezz_usb_switch(uintptr_t *save, uintptr_t next);
static _Alignas(16) uintptr_t hub_stack[4096];
static uintptr_t hub_sp, caller_sp;
static int in_hub, hub_pending;
static int64_t next_scan_allowed, wake_at, peak_poll_ms;
static unsigned port_events, timeouts, slow_polls, ignored_reports, poll_slices;
static unsigned ring_recoveries;
static struct {
    uint64_t command;
    int stopped;
    Trb late;
} aborting;
static struct { uint64_t setup, data, status; unsigned port; } ep0;
static struct {
    unsigned type;
    uint64_t parameter;
    int ready;
    Trb reply;
} pending;

static void hub_yield(int64_t when){
    wake_at = when;
    tezz_usb_switch(&hub_sp,caller_sp);
}

// Some physical host controllers cannot service MMIO immediately after reset.
// Delay by the clock with a second bound if the platform clock stops.
static void settle(unsigned ms){
    int64_t start = pit__uptime_ms();
    if(in_hub){
        hub_yield(start + ms);
        return;
    }
    for(unsigned i = 0; i < ms * 50000u && pit__uptime_ms() - start < ms; ++i)
        __asm__ volatile("pause");
}
static uint8_t attempted_port[256], held_keys[384];
static int64_t next_port_check, settle_until[256];
static unsigned mouse_changes, mouse_attaches;
static unsigned mouse_detaches, last_mouse_port;
static uint8_t *msc_dma;
static uint64_t msc_dma_phys;
static unsigned msc_tag, msc_probe_idx;
static int msc_active_dev = -1;

static void dispatch_event(const Trb *message);
static unsigned root_port(unsigned port);

_Static_assert(sizeof(Trb) == 16 && sizeof(Segment) == 16, "xHCI ring layout");

static uint32_t read32(const uint8_t *base, unsigned offset){
    return *(const volatile uint32_t *)(base + offset);
}

static int connection_changed(unsigned port){
    uint32_t status = read32(operational,root_port(port));
    return (status & (PORT_CONNECTED | PORT_CONNECT_CHANGE)) != PORT_CONNECTED;
}

static void write32(uint8_t *base, unsigned offset, uint32_t value){
    *(volatile uint32_t *)(base + offset) = value;
}

static void write64(uint8_t *base, unsigned offset, uint64_t value){
    write32(base,offset,(uint32_t)value);
    write32(base,offset + 4,(uint32_t)(value >> 32));
}

static uint64_t physical(const void *ptr){
    return dma_base + (uintptr_t)ptr - (uintptr_t)dma;
}

static int wait_bits(const uint8_t *base, unsigned offset, uint32_t mask, uint32_t value, int ms){
    int64_t deadline = pit__uptime_ms() + ms;
    unsigned budget = (unsigned)ms * 50000u;
    do {
        uint32_t state = read32(base,offset);
        if(state == UINT32_MAX) return 0;
        if((state & mask) == value) return 1;
        if(in_hub) hub_yield(pit__uptime_ms() + 1);
        else __asm__ volatile("pause");
    } while(--budget && pit__uptime_ms() < deadline);
    ++timeouts;
    return 0;
}

static void reset_ring(Ring *ring, Trb *trbs){
    memset(trbs,0,RING_SIZE * sizeof(*trbs));
    *ring = (Ring){trbs,0,1};
}

static void store_trb(Trb *entry, uint64_t parameter, unsigned status, unsigned control){
    entry->parameter = parameter;
    entry->status = status;
    __atomic_store_n(&entry->control,control,__ATOMIC_RELEASE);
}

static uint64_t enqueue(Ring *ring, uint64_t parameter, unsigned status, unsigned control){
    Trb *entry = &ring->trbs[ring->index++];
    store_trb(entry,parameter,status,control | ring->cycle);
    if(ring->index == RING_SIZE - 1){
        unsigned chain = control & (1u << 4);
        store_trb(entry + 1,physical(ring->trbs),0,(LINK << TYPE_SHIFT) | 2 | chain | ring->cycle);
        ring->index = 0;
        ring->cycle ^= 1;
    }
    return physical(entry);
}

static void ring_doorbell(unsigned slot, unsigned endpoint){
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    write32(doorbells,slot * 4,endpoint);
}

static int event(Trb *out){
    const volatile Trb *entry = &dma->events[event_index];
    uint32_t control = __atomic_load_n(&entry->control,__ATOMIC_ACQUIRE);
    if((control & CYCLE) != event_cycle) return 0;
    *out = (Trb){entry->parameter,entry->status,control};
    if(++event_index == RING_SIZE){
        event_index = 0;
        event_cycle ^= 1;
    }
    write64(interrupter,0x18,physical(&dma->events[event_index]) | 8);
    return 1;
}

static int matches_completion(const Trb *event, unsigned type, uint64_t parameter){
    if(((event->control >> TYPE_SHIFT) & 63) != type) return 0;
    if(event->parameter == parameter) return 1;
    /* A failed control transfer can terminate at setup or data without
       generating a status TRB completion. Short reads still need status. */
    unsigned cc = event->status >> 24;
    return type == TRANSFER_EVENT && ep0.status && ep0.status == parameter &&
           cc != SUCCESS && cc != SHORT_PACKET &&
           (ep0.setup == event->parameter || (ep0.data && ep0.data == event->parameter));
}

static int completion_ms(unsigned type, uint64_t parameter, Trb *result, int timeout_ms){
    int64_t deadline = pit__uptime_ms() + timeout_ms;
    if(in_hub){
        pending.type = type;
        pending.parameter = parameter;
        pending.ready = 0;
        hub_yield(deadline);
        pending.type = 0;
        if(!pending.ready){
            ++timeouts;
            return 0;
        }
        if(result) *result = pending.reply;
        return pending.reply.status >> 24;
    }
    unsigned budget = (unsigned)timeout_ms * 50000u;
    do {
        Trb entry;
        if(event(&entry)){
            if(matches_completion(&entry,type,parameter)){
                if(result) *result = entry;
                return entry.status >> 24;
            }
            dispatch_event(&entry);
        }
        __asm__ volatile("pause");
    } while(--budget && pit__uptime_ms() < deadline);
    ++timeouts;
    return 0;
}

/* xHCI 4.6.1.2. There is one command producer and at most one command
   outstanding. Abort only the command ring on timeout. Wait for both the
   hardware stop and its event before reusing command TRBs. Live endpoints
   (in particular boot input and mounted media) keep their rings. */
static int restart_commands(void){
    if(!aborting.stopped || (read32(operational,0x18) & 8)) return 0;
    reset_ring(&commands,dma->commands);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    write64(operational,0x18,physical(dma->commands) | CYCLE);
    aborting.command = 0;
    ++ring_recoveries;
    return 1;
}

static int submit_command(unsigned control, uint64_t parameter, Trb *result){
    if(aborting.command && !restart_commands()) return 0;
    uint64_t trb = enqueue(&commands,parameter,0,control);
    ring_doorbell(0,0);
    int code = completion_ms(COMMAND_EVENT,trb,result,600);
    if(code) return code;
    uint32_t crcr = read32(operational,0x18);
    if(crcr == UINT32_MAX || !(crcr & 8)) return 0;
    aborting.command = trb;
    aborting.stopped = 0;
    aborting.late = (Trb){0};
    write64(operational,0x18,physical(&commands.trbs[commands.index]) | 4);
    int64_t limit = pit__uptime_ms() + (in_hub ? 5000 : 250);
    unsigned budget = 250u * 50000u;
    do {
        if(restart_commands()) break;
        if(in_hub) hub_yield(pit__uptime_ms() + 1);
        else {
            Trb reply;
            if(event(&reply)) dispatch_event(&reply);
            __asm__ volatile("pause");
        }
    } while(--budget && pit__uptime_ms() < limit);
    if(aborting.command) return 0;
    if(result) *result = aborting.late;
    return aborting.late.status >> 24;
}

static int command(unsigned type, unsigned slot, uint64_t parameter, Trb *result){
    int code = submit_command((type << TYPE_SHIFT) | (slot << 24),parameter,result);
    if(code == SUCCESS || (type == DISABLE_SLOT && code == 11)) return 1;
    for(unsigned i = 0; slot && i < DEVICES; ++i){
        if(devices[i].slot == slot) last_error[devices[i].port] = code ? code : 255;
    }
    return 0;
}

static int control(Device *dev, unsigned type, unsigned request, unsigned value,
                   unsigned index, unsigned length){
    if(length > sizeof(dev->memory->descriptor)) return 0;
    unsigned read = length && (type & 0x80);
    uint64_t packet = type | (request << 8) | (value << 16) |
                      ((uint64_t)index << 32) | ((uint64_t)length << 48);
    ep0.setup = enqueue(&dev->command,packet,8,(SETUP << TYPE_SHIFT) | IDT | ((read ? 3u : length ? 2u : 0u) << 16));
    ep0.data = 0;
    if(length){
        if(read) memset(dev->memory->descriptor,0,sizeof(dev->memory->descriptor));
        ep0.data = enqueue(&dev->command,physical(dev->memory->descriptor),length,(DATA << TYPE_SHIFT) | (read << 16));
    }
    ep0.status = enqueue(&dev->command,0,0,(STATUS << TYPE_SHIFT) | IOC | (read ? 0 : (1u << 16)));
    ep0.port = dev->port;
    ring_doorbell(dev->slot,1);
    int code = completion_ms(TRANSFER_EVENT,ep0.status,0,600);
    ep0.status = 0;
    ep0.port = 0;
    if(code != SUCCESS) last_error[dev->port] = code ? code : 255;
    return code == SUCCESS;
}

static unsigned word(const uint8_t *ptr){ return ptr[0] | (unsigned)ptr[1] << 8; }

/* Android usually presents MTP/PTP, ADB or a vendor charging interface
   before the user switches to tethering. Select a configuration so the
   gadget sees a data host. Leave its data endpoints entirely untouched. */
static int media_configuration(const uint8_t *bytes, unsigned length, unsigned vendor){
    if(length < 9 || bytes[0] != 9 || bytes[1] != 2 || word(bytes + 2) != length ||
       !bytes[4] || !bytes[5]) return 0;
    int media = 0;
    unsigned interfaces = 0;
    for(unsigned pos = 9; pos < length;){
        const uint8_t *p = bytes + pos;
        if(length - pos < 2 || p[0] < 2 || p[0] > length - pos) return 0;
        if(p[1] == 4){
            if(p[0] < 9) return 0;
            if(!p[3]){
                ++interfaces;
                if(p[5] == 8 || p[5] == 9) return 0; /* storage or hub */
                if((p[5] == 6 && p[6] == 1 && p[7] == 1) ||
                   (p[5] == 0xff && ((p[6] == 0x42 && p[7] == 1) ||
                                      vendor == 0x2717 || vendor == 0x18d1)))
                    media = 1;
            }
        }
        pos += p[0];
    }
    return media && interfaces == bytes[4];
}

/* Select only an explicit still-image interface. Vendor charging and
   debugging functions stay parked even on a recognized phone. */
static int media_pipes(Device *dev, const uint8_t *bytes, unsigned length){
    unsigned in=0,out=0,ip=0,op=0,selected=0;
    for(unsigned i=9;i<length;){
        const uint8_t *p=bytes+i;
        if(length-i<2 || p[0]<2 || p[0]>length-i) return 0;
        if(p[1]==4){
            if(p[0]<9) return 0;
            if(selected) break;
            selected=!p[3] && p[5]==6 && p[6]==1 && p[7]==1;
        } else if(selected && p[1]==5){
            if(p[0]<7) return 0;
            if((p[3]&3)==2){
                unsigned packet=word(p+4),ep=p[2]&15;
                if(!ep || (p[2]&0x70) || !packet || packet>1024 || (packet&(packet-1))) return 0;
                if(p[2]&128){
                    if(in) return 0;
                    in=ep*2+1; ip=packet;
                } else {
                    if(out) return 0;
                    out=ep*2; op=packet;
                }
            }
        }
        i+=p[0];
    }
    if(!in || !out) return 0;
    dev->endpoint=in; dev->packet=ip;
    dev->bulk_out_ep=out; dev->bulk_out_packet=op;
    return 1;
}

static int configure_media(Device *dev, unsigned length){
    const uint8_t *bytes = dev->memory->descriptor;
    if(hid_only || !media_configuration(bytes,length,device_ids[dev->port] >> 16)) return 0;
    dev->protocol = MEDIA_DEVICE;
    dev->mtp = media_pipes(dev,bytes,length);
    probe_stage[dev->port] = 13;
    if(!control(dev,0,9,bytes[5],0,0)) return 0;
    /* Keep the USB address across polls. Android changes its USB identity
       by a logical disconnect and reconnect, handled by reconcile_ports. */
    dev->parked = 1;
    probe_stage[dev->port] = 12;
    serial__log("USB","Phone/media device configured");
    return 1;
}

static unsigned interrupt_interval(unsigned speed, unsigned value){
    if(speed >= 3) return value < 16 ? value - 1 : 15;
    unsigned interval = 0;
    for(unsigned units = value * 8u; units > 1; units >>= 1) ++interval;
    return interval;
}

static uint32_t interface_class(const uint8_t *config, unsigned length){
    for(unsigned i=0; i+2 <= length; i+=config[i]){
        const uint8_t *p = config+i;
        if(p[0] < 2 || p[0] > length-i) break;
        if(p[1] == 4 && p[0] >= 9 && !p[3])
            return (uint32_t)p[5]<<16 | (uint32_t)p[6]<<8 | p[7];
    }
    return 0;
}

static int find_endpoint(Device *dev, unsigned length){
    const uint8_t *bytes = dev->memory->descriptor;
    unsigned protocol = 0;
    unsigned msc_iface = 0;
    unsigned boot_proto = 0;
    dev->endpoint = 0;
    dev->bulk_out_ep = 0;
    dev->boot_proto = 0;
    RndisEndpoints net;
    dev->ncm = (UsbNcm){0};
    if(!hid_only && (rndis_endpoints(bytes,length,&net) ||
                     ncm_endpoints(bytes,length,&net,&dev->ncm))){
        dev->interface = net.control;
        dev->endpoint = net.in;
        dev->packet = net.in_size;
        dev->bulk_out_ep = net.out;
        dev->bulk_out_packet = net.out_size;
        if(net.notify){
            dev->notify_ep = net.notify;
            dev->notify_packet = net.notify_size;
            dev->notify_interval = interrupt_interval(dev->speed,net.notify_interval);
        }
        dev->protocol = dev->ncm.mac_index ? NCM : RNDIS;
        return 1;
    }
    for(unsigned pos = 0; pos + 2 <= length;){
        const uint8_t *record = bytes + pos;
        unsigned size = record[0];
        if(size < 2 || size > length - pos) break;
        if(record[1] == 4){
            protocol = 0;
            msc_iface = 0;
            boot_proto = 0;
            if(size >= 9 && record[3] == 0 && record[5] == 3 &&
               ((record[6] == 1 && (record[7] == 1 || record[7] == 2)) ||
                (record[6] == 0 && record[7] == 2))){
                protocol = record[7];
                boot_proto = record[6];
                dev->interface = record[2];
            }else if(!hid_only && size >= 9 && record[3] == 0 && record[5] == 8 && record[6] == 6 && record[7] == 0x50){
                msc_iface = 1;
                dev->interface = record[2];
            }
        }else if(protocol && record[1] == 5 && size >= 7 &&
                 (record[2] & 0x80) && (record[2] & 15) && (record[3] & 3) == 3){
            unsigned packet = word(record + 4);
            if(packet < (protocol == 1 ? 8u : 3u) || packet > sizeof(dev->memory->report) || !record[6]){
                protocol = 0;
                pos += size;
                continue;
            }
            dev->endpoint = (record[2] & 15) * 2 + 1;
            dev->packet = packet;
            dev->interval = interrupt_interval(dev->speed,record[6]);
            dev->protocol = protocol;
            dev->boot_proto = boot_proto;
            return 1;
        }else if(msc_iface && record[1] == 5 && size >= 7 && (record[2] & 15) && (record[3] & 3) == 2){
            unsigned packet = word(record + 4);
            if(packet < 8 || packet > 1024) return 0;
            if(record[2] & 0x80){
                dev->endpoint = (record[2] & 15) * 2 + 1;
                dev->packet = packet;
            }else{
                dev->bulk_out_ep = (record[2] & 15) * 2;
                dev->bulk_out_packet = packet;
            }
            if(dev->endpoint && dev->bulk_out_ep){
                dev->protocol = 0x50;
                return 1;
            }
        }
        pos += size;
    }
    return 0;
}

static uint32_t *context(uint32_t *base, unsigned index){ return base + entry_size * index; }

static void endpoint_context(uint32_t *entry, Ring *ring, unsigned type, unsigned packet, unsigned interval){
    entry[0] = interval << 16;
    entry[1] = packet << 16 | (type << 3) | (3 << 1);
    uint64_t dequeue = physical(ring->trbs) | 1;
    entry[2] = (uint32_t)dequeue;
    entry[3] = (uint32_t)(dequeue >> 32);
    entry[4] = type == 4 ? 8 : (type == 2 || type == 6) ? 512 : (packet | (packet << 16));
}

/* Only one network interface is routed by the desktop. TX owns separate
 * 2 KiB DMA buffers until each matching transfer event. RX is rearmed as
 * soon as complete frames have been copied to the bounded software queue. */
static Device *phone;
static TezzUsbEther tether;
static unsigned net_read, net_count, net_rx, net_tx, net_drops;
static struct { uint8_t data[1514]; unsigned len; } frames[TETHER_QUEUE];

static int tether_send(const uint8_t *frame, unsigned length){
    if(!phone || !phone->active || !frame || length < 14 || length > 1514) return -1;
    for(unsigned i = 0; i < TETHER_QUEUE; ++i){
        if(phone->net_tx[i]) continue;
        unsigned offset = PAGE + i * 2048;
        uint8_t *buf = phone->net_dma + offset;
        unsigned size;
        if(phone->protocol == NCM){
            size = ncm_encode(&phone->ncm,buf,phone->bulk_out_packet,frame,length);
            if(!size) return -1;
        }else{
            size = length + 44;
            memset(buf,0,44);
            rndis_put(buf,1);
            rndis_put(buf+8,36);
            rndis_put(buf+12,length);
            memcpy(buf+44,frame,length);
            /* Include optional USB padding in MessageLength only. Leaving the
             * trailing byte unaccounted for can desynchronize the next message. */
            if(!(size % phone->bulk_out_packet)) buf[size++] = 0;
            rndis_put(buf+4,size);
        }
        phone->net_tx[i] = enqueue(&phone->bulk_out,phone->net_phys + offset,
                                   size,(NORMAL << TYPE_SHIFT) | IOC);
        ring_doorbell(phone->slot,phone->bulk_out_ep);
        ++net_tx;
        return 0;
    }
    ++net_drops;
    return -1;
}

static int tether_recv(uint8_t *out, unsigned capacity){
    if(!out || !phone || !net_count) return 0;
    unsigned n = frames[net_read].len;
    if(n <= capacity) memcpy(out,frames[net_read].data,n);
    else { ++net_drops; n = 0; }
    net_read = (net_read+1)%TETHER_QUEUE;
    --net_count;
    return (int)n;
}

static void queue_frame(const uint8_t *frame, unsigned length){
    if(net_count == TETHER_QUEUE){ ++net_drops; return; }
    unsigned i = (net_read+net_count)%TETHER_QUEUE;
    memcpy(frames[i].data,frame,length);
    frames[i].len = length;
    ++net_count;
    ++net_rx;
}

static void tether_receive(const uint8_t *p, unsigned n){
    if(!n) return;
    if(phone && phone->protocol == NCM){
        NcmSpan packet[64];
        unsigned count = ncm_decode(p,n,packet,64);
        if(!count) ++net_drops;
        for(unsigned i=0; i<count; ++i) queue_frame(p+packet[i].start,packet[i].len);
        return;
    }
    while(n >= 44){
        unsigned start, length;
        unsigned span = rndis_packet(p,n,&start,&length);
        if(!span){ ++net_drops; break; }
        queue_frame(p+start,length);
        p += span;
        n -= span;
    }
}

/* Some gadgets expect the host to consume RESPONSE_AVAILABLE before
   issuing GET_ENCAPSULATED_RESPONSE. Keep at most one interrupt IN in
   flight and fall back to polling on devices that never notify. */
static void arm_notification(Device *dev){
    if(!dev->notify_ep || dev->notify_transfer) return;
    dev->notify_transfer = enqueue(&dev->notify,physical(dev->memory->report),
                                  dev->notify_packet,(NORMAL << TYPE_SHIFT) | IOC | 4);
    ring_doorbell(dev->slot,dev->notify_ep);
}

/* The control exchange runs in the cooperative hotplug worker. Each
 * transaction yields to input and rendering. Ignore unrelated indications
 * while waiting for the matching completion. */
static int rndis_request(Device *dev, unsigned type, unsigned id, unsigned length, unsigned min){
    uint8_t *buf = dev->memory->descriptor;
    rndis_put(buf,type);
    rndis_put(buf+4,length);
    rndis_put(buf+8,id);
    rndis_status[dev->port] = UINT32_MAX;
    arm_notification(dev);
    if(!control(dev,0x21,0,0,dev->interface,length)) return 0;
    for(unsigned tries = 0; tries < 8; ++tries){
        if(tries) arm_notification(dev);
        if(dev->notify_ep){
            for(unsigned i = 0; dev->notify_transfer && i<32; ++i) settle(1);
        }else settle(4);
        if(connection_changed(dev->port)) return 0;
        if(!control(dev,0xa1,1,0,dev->interface,sizeof(dev->memory->descriptor))) return 0;
        if(rndis_get(buf) != (type | 0x80000000u) || rndis_get(buf+8) != id) continue;
        unsigned size = rndis_get(buf+4);
        if(size < 16 || size > sizeof(dev->memory->descriptor)) return 0;
        rndis_status[dev->port] = rndis_get(buf+12);
        return size >= min && !rndis_status[dev->port];
    }
    return 0;
}

static int init_ncm(Device *dev){
    UsbNcm *mode = &dev->ncm;
    uint8_t *p = dev->memory->descriptor;
    unsigned iface = dev->interface;
    if(!control(dev,0x80,6,0x300,0,4) || p[0]<4 || p[1]!=3) return 0;
    unsigned lang = word(p+2);
    if(!control(dev,0x80,6,0x300+mode->mac_index,lang,26) || !ncm_address(p,tether.mac)) return 0;
    if(!control(dev,0xa1,0x80,0,iface,28) || !ncm_parameters(mode,p)) return 0;
    if((p[2]&2) && !control(dev,0x21,0x84,0,iface,0)) return 0;
    if((mode->capabilities&16) && !control(dev,0x21,0x8a,0,iface,0)) return 0;
    rndis_put(p,mode->rx_size);
    if(!control(dev,0x21,0x86,0,iface,4) ||
       !control(dev,1,11,mode->alt,mode->data,0)) return 0;
    return !(mode->capabilities&1) || control(dev,0x21,0x43,14,iface,0);
}

static int rndis_address(Device *dev, unsigned id, unsigned oid, unsigned payload){
    uint8_t *p = dev->memory->descriptor;
    memset(p,0,28+payload);
    rndis_put(p+12,oid);
    if(payload){
        rndis_put(p+16,payload);
        rndis_put(p+20,20); /* Offset from RequestID to the query payload. */
    }
    if(!rndis_request(dev,4,id,28+payload,30)) return 0;
    unsigned offset = rndis_get(p+20);
    if(rndis_get(p+16) != 6 || offset < 16 || offset > rndis_get(p+4)-14) return 0;
    const uint8_t *mac = p+8+offset;
    if((mac[0]&1) || (!rndis_get(mac) && !word(mac+4))) return 0;
    memcpy(tether.mac,mac,6);
    return 1;
}

static int init_rndis(Device *dev){
    uint8_t *p = dev->memory->descriptor;
    rndis_stage[dev->port] = 1;
    memset(p,0,24);
    rndis_put(p+12,1); /* Remote NDIS 1.0 */
    rndis_put(p+20,PAGE);
    if(!rndis_request(dev,2,1,24,52) || rndis_get(p+28) || rndis_get(p+36) < 1558){
        serial__log("USB","RNDIS initialization failed");
        return 0;
    }
    /* Match the Linux host query shape used with Android gadgets. If the
       permanent MAC OID is unsupported, try the current address instead.
       Never queue a second command on a failed EP0 transfer. */
    unsigned id = 3;
    rndis_stage[dev->port] = 2;
    if(!rndis_address(dev,2,0x01010101,48)){
        if(last_error[dev->port]) return 0;
        rndis_stage[dev->port] = 3;
        if(!rndis_address(dev,id++,0x01010102,0)) return 0;
    }
    rndis_stage[dev->port] = 4;
    memset(p,0,32);
    rndis_put(p+12,0x0001010e); /* OID_GEN_CURRENT_PACKET_FILTER */
    rndis_put(p+16,4);
    rndis_put(p+20,20);
    rndis_put(p+28,13); /* directed, all multicast and broadcast */
    if(!rndis_request(dev,5,id,32,16)) return 0;
    rndis_stage[dev->port] = 5;
    return 1;
}

static int init_tether(Device *dev){
    tether.ncm = dev->protocol == NCM;
    if(!(tether.ncm ? init_ncm(dev) : init_rndis(dev))){
        probe_stage[dev->port] = tether.ncm ? 14 : 15;
        return 0;
    }
    int64_t base = pmem__alloc_n(TETHER_PAGES);
    if(base <= 0) return 0;
    dev->net_phys = base;
    dev->net_dma = (uint8_t *)(uintptr_t)vmem__phys_to_virt(base);
    tether.vendor = device_ids[dev->port]>>16;
    tether.product = device_ids[dev->port]&65535;
    tether.send = tether_send;
    tether.recv = tether_recv;
    net_read = net_count = net_rx = net_tx = net_drops = 0;
    phone = dev;
    tezz_nic_tether(&tether);
    return 1;
}

static unsigned receive_limit(Device *dev){
    return dev->protocol == NCM ? dev->ncm.rx_size : PAGE;
}

static void arm_report(Device *dev){
    if(dev->protocol == 0x50) return;
    if(usb_network(dev)){
        dev->transfer = enqueue(&dev->interrupt,dev->net_phys,receive_limit(dev),(NORMAL << TYPE_SHIFT) | IOC | 4);
        ring_doorbell(dev->slot,dev->endpoint);
        return;
    }
    if(dev->protocol == 2 && !dev->reports) dev->first_check = pit__uptime_ms() + 500;
    dev->transfer = enqueue(&dev->interrupt,physical(dev->memory->report),dev->packet,
                            (NORMAL << TYPE_SHIFT) | IOC | 4);
    ring_doorbell(dev->slot,dev->endpoint);
}

static int bulk_transfer_ms(Device *dev, unsigned ep, Ring *ring, uint64_t phys, unsigned len, unsigned *actual, int timeout_ms){
    uint64_t trb = enqueue(ring, phys, len, (NORMAL << TYPE_SHIFT) | IOC | ((ep & 1) ? 4u : 0u));
    ring_doorbell(dev->slot, ep);
    Trb res = {0};
    unsigned code = completion_ms(TRANSFER_EVENT, trb, &res, timeout_ms);
    unsigned residual = res.status & 0xffffffu;
    if(residual > len) return 0;
    if(actual) *actual = len - residual;
    return code == SUCCESS || code == SHORT_PACKET;
}

static unsigned msc_actual;
static const char *msc_issue="";
const char *TEZZ_ABI tezz_msc_issue(void){ return msc_issue; }

static int scsi_command_ms(Device *dev, const uint8_t *cdb, unsigned cdb_len, uint64_t data_phys, unsigned data_len, int dir_in, int timeout_ms){
    if(!msc_dma || cdb_len > 16) return -1;
    /* Per-slot DMA keeps a suspended storage probe independent of /home IO. */
    uint8_t *cbw = dev->memory->descriptor;
    uint8_t *csw = cbw + 64;
    memset(cbw, 0, 31);
    uint32_t tag = ++msc_tag;
    cbw[0] = 0x55; cbw[1] = 0x53; cbw[2] = 0x42; cbw[3] = 0x43;
    cbw[4] = (uint8_t)tag; cbw[5] = (uint8_t)(tag >> 8); cbw[6] = (uint8_t)(tag >> 16); cbw[7] = (uint8_t)(tag >> 24);
    cbw[8] = (uint8_t)data_len; cbw[9] = (uint8_t)(data_len >> 8);
    cbw[10] = (uint8_t)(data_len >> 16); cbw[11] = (uint8_t)(data_len >> 24);
    cbw[12] = dir_in ? 0x80 : 0x00;
    cbw[13] = 0;
    cbw[14] = (uint8_t)cdb_len;
    memcpy(cbw + 15, cdb, cdb_len);
    unsigned sent = 0, transferred = 0;
    if(!bulk_transfer_ms(dev, dev->bulk_out_ep, &dev->bulk_out, physical(cbw), 31, &sent, timeout_ms) || sent != 31) return -1;
    if(data_len){
        unsigned ep = dir_in ? dev->endpoint : dev->bulk_out_ep;
        Ring *ring = dir_in ? &dev->interrupt : &dev->bulk_out;
        if(!bulk_transfer_ms(dev, ep, ring, data_phys, data_len, &transferred, timeout_ms)) return -1;
    }
    memset(csw, 0, 16);
    unsigned got = 0;
    if(!bulk_transfer_ms(dev, dev->endpoint, &dev->interrupt, physical(csw), 13, &got, timeout_ms) || got < 13) return -1;
    if(csw[0] != 0x55 || csw[1] != 0x53 || csw[2] != 0x42 || csw[3] != 0x53) return -1;
    uint32_t rtag = (uint32_t)csw[4] | ((uint32_t)csw[5] << 8) | ((uint32_t)csw[6] << 16) | ((uint32_t)csw[7] << 24);
    if(rtag != tag) return -1;
    // A rejected WRITE often reports the full residue. Preserve its sense
    // information before checking byte counts for successful transfers.
    if(csw[12]==1) return MSC_REJECTED;
    if(csw[12]!=0) return -1;
    // Consume status even after a short data packet. Never use a partial
    // READ CAPACITY or block transfer as if the entire buffer was filled.
    if((cdb[0] == 0x25 || cdb[0] == 0x28 || cdb[0] == 0x2a) &&
       (transferred != data_len || csw[8] || csw[9] || csw[10] || csw[11])) return -1;
    if(cdb[0]==3 || cdb[0]==0x12 || cdb[0]==0x1a || cdb[0]==0x5a){
        uint32_t residue=(uint32_t)csw[8] | ((uint32_t)csw[9]<<8) |
                         ((uint32_t)csw[10]<<16) | ((uint32_t)csw[11]<<24);
        if(residue>data_len) return -1;
        if(transferred>data_len-residue) transferred=data_len-residue;
    }
    msc_actual=transferred;
    return 0;
}

static int msc_sense(Device *dev){
    uint8_t *reply=dev->memory->descriptor+128;
    uint8_t request[6]={3,0,0,0,18,0};
    memset(reply,0,18);
    if(scsi_command_ms(dev,request,6,physical(reply),18,1,2000)) return -1;
    return sense_code(reply,msc_actual);
}

static int scsi_command(Device *dev, const uint8_t *cdb, unsigned cdb_len, uint64_t data_phys, unsigned data_len, int dir_in){
    int result=scsi_command_ms(dev,cdb,cdb_len,data_phys,data_len,dir_in,2000);
    if(result==0) return 0;
    msc_issue=result==MSC_REJECTED ? msc_error(msc_sense(dev)) : "USB transport or short transfer";
    return -1;
}

static int msc_sync_run(void *context, const uint8_t *cmd, unsigned length, unsigned size, int *sense){
    Device *dev=context;
    uint8_t *reply=dev->memory->descriptor+128;
    if(size>sizeof(dev->memory->descriptor)-128) return -1;
    memset(reply,0,size);
    int rc=scsi_command_ms(dev,cmd,length,size ? physical(reply) : 0,size,size!=0,size ? 2000 : 10000);
    if(rc==MSC_REJECTED) *sense=msc_sense(dev);
    return rc ? rc : (int)msc_actual;
}

static int init_msc(Device *dev){
    const uint8_t *cap = dev->memory->descriptor + 128;
    if(!msc_dma){
        int64_t phys = pmem__alloc_n(MSC_DMA_PAGES);
        if(phys <= 0) return 0;
        msc_dma_phys = (uint64_t)phys;
        msc_dma = (uint8_t *)(uintptr_t)vmem__phys_to_virt(phys);
    }
    uint8_t cdb[16];
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x12; cdb[4] = 36;
    if(scsi_command_ms(dev, cdb, 6, physical(cap), 36, 1, 600) != 0) return 0;
    int candidate=general_udisk(device_ids[dev->port],cap,msc_actual);
    for(int attempt = 0; attempt < 2; ++attempt){
        memset(cdb, 0, sizeof(cdb));
        if(scsi_command_ms(dev, cdb, 6, 0, 0, 1, 500) == 0) break;
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x03; cdb[4] = 18;
        scsi_command_ms(dev, cdb, 6, physical(cap), 18, 1, 500);
        if(attempt == 1) return 0;
    }
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x25;
    if(scsi_command_ms(dev, cdb, 10, physical(cap), 8, 1, 600) != 0) return 0;
    uint32_t last_lba = ((uint32_t)cap[0] << 24) | ((uint32_t)cap[1] << 16) | ((uint32_t)cap[2] << 8) | cap[3];
    uint32_t blk_sz = ((uint32_t)cap[4] << 24) | ((uint32_t)cap[5] << 16) | ((uint32_t)cap[6] << 8) | cap[7];
    if(blk_sz != 512 || last_lba == 0 || last_lba == 0xffffffffu) return 0;
    dev->msc_sectors = (uint64_t)last_lba + 1;
    dev->udisk=candidate && dev->msc_sectors==15728640;
    return 1;
}

/* A composite gadget may advertise media first and a network function
   in another configuration. Read headers before requesting bounded bodies.
   Never bind HID or storage from a secondary phone configuration. */
static int read_config(Device *dev, unsigned index){
    uint8_t *p = dev->memory->descriptor;
    unsigned value = 0x200 | index;
    if(!control(dev,0x80,6,value,0,9) || p[0] != 9 || p[1] != 2) return -1;
    unsigned size = word(p+2);
    if(size < 9 || size > sizeof(dev->memory->descriptor)) return 0;
    if(!control(dev,0x80,6,value,0,size)) return -1;
    if(p[0] != 9 || p[1] != 2 || word(p+2) != size || !p[5]) return 0;
    return (int)size;
}

#include "xhci_av.h"

static int attach(Device *dev){
    DeviceMemory *memory = dev->memory;
    unsigned initial_packet = (dev->speed >= 4) ? 512 : (dev->speed == 3 ? 64 : 8);
    reset_ring(&dev->command,memory->command);
    reset_ring(&dev->interrupt,memory->interrupt);
    reset_ring(&dev->bulk_out,memory->bulk_out);
    dma->dcbaa[dev->slot] = physical(memory->output);
    uint32_t *input = memory->input;
    input[1] = 3;
    uint32_t *slot = context(input,1);
    slot[0] = (dev->speed << 20) | (1u << 27);
    slot[1] = dev->port << 16;
    endpoint_context(context(input,2),&dev->command,4,initial_packet,0);
    probe_stage[dev->port] = 3;
    if(!command(ADDRESS_DEVICE,dev->slot,physical(input),0)) return 0;
    settle(3);
    probe_stage[dev->port] = 4;
    if(!control(dev,0x80,6,0x100,0,8)) return 0;
    unsigned packet = memory->descriptor[7];
    if(dev->speed >= 4){
        if(packet == 9) packet = 512;
        else return 0;
    }else{
        if(packet != 8 && packet != 16 && packet != 32 && packet != 64) return 0;
    }
    if(packet != initial_packet){
        memset(input,0,sizeof(memory->input));
        input[1] = 2;
        memcpy(context(input,2), context(memory->output,1), entry_size * 4u);
        context(input,2)[1] = (context(input,2)[1] & 0x0000FFFFu) | (packet << 16);
        if(!command(EVALUATE,dev->slot,physical(input),0)) return 0;
    }
    if(!control(dev,0x80,6,0x100,0,18) || memory->descriptor[1] != 1) return 0;
    device_ids[dev->port] = (uint32_t)word(memory->descriptor+8) << 16 | word(memory->descriptor+10);
    probe_stage[dev->port] = 5;
    unsigned configurations = memory->descriptor[17];
    int length = read_config(dev,0);
    if(length <= 0) return 0;
    first_interface[dev->port] = interface_class(memory->descriptor,length);
    probe_stage[dev->port] = 6;
    if(!hid_only && (first_interface[dev->port]==0xe00101 ||
                    (first_interface[dev->port]>>8)==0x0e01))
        return av_bind(dev,length,first_interface[dev->port]==0xe00101);
    if(!find_endpoint(dev,length)){
        if(hid_only || !media_configuration(memory->descriptor,length,device_ids[dev->port] >> 16)) return 0;
        unsigned media_length = length;
        unsigned media_value = memory->descriptor[5];
        for(unsigned i = 1; i < configurations && i < 8 && !phone; ++i){
            length = read_config(dev,i);
            if(length < 0) return 0;
            if(length && memory->descriptor[5] != media_value &&
               find_endpoint(dev,length) && usb_network(dev)) break;
        }
        if(!usb_network(dev)){
            if(configurations > 1 && !phone && read_config(dev,0) != (int)media_length) return 0;
            return configure_media(dev,media_length);
        }
    }
    if(usb_network(dev)){
        record_network(dev);
        if(boot_scan || phone) return 0;
    }
    probe_stage[dev->port] = 7;
    unsigned configuration = memory->descriptor[5];
    memset(input,0,sizeof(memory->input));
    if(dev->protocol == 0x50 || usb_network(dev)){
        unsigned max_ep = dev->endpoint > dev->bulk_out_ep ? dev->endpoint : dev->bulk_out_ep;
        input[1] = 1u | (1u << dev->endpoint) | (1u << dev->bulk_out_ep);
        if(dev->notify_ep){
            if(dev->notify_ep > max_ep) max_ep = dev->notify_ep;
            input[1] |= 1u << dev->notify_ep;
            reset_ring(&dev->notify,memory->notify);
            endpoint_context(context(input,dev->notify_ep+1),&dev->notify,7,
                             dev->notify_packet,dev->notify_interval);
        }
        slot[0] = (dev->speed << 20) | (max_ep << 27);
        slot[1] = dev->port << 16;
        endpoint_context(context(input,dev->endpoint + 1),&dev->interrupt,6,dev->packet,0);
        endpoint_context(context(input,dev->bulk_out_ep + 1),&dev->bulk_out,2,dev->bulk_out_packet,0);
        if(!command(CONFIGURE_EP,dev->slot,physical(input),0) ||
           !control(dev,0,9,configuration,0,0)) return 0;
        if(usb_network(dev) ? !init_tether(dev) : !init_msc(dev)) return 0;
        dev->active = 1;
        return 1;
    }
    input[1] = 1u | (1u << dev->endpoint);
    slot[0] = (dev->speed << 20) | (dev->endpoint << 27);
    slot[1] = dev->port << 16;
    endpoint_context(context(input,dev->endpoint + 1),&dev->interrupt,7,dev->packet,dev->interval);
    if(!command(CONFIGURE_EP,dev->slot,physical(input),0) ||
       !control(dev,0,9,configuration,0,0)) return 0;
    if(dev->boot_proto) control(dev,0x21,11,0,dev->interface,0);
    dev->active = 1;
    return 1;
}

static int take_ownership(uint32_t capabilities){
    unsigned offset = (capabilities >> 16) * 4;
    for(unsigned count = 0; offset && count < 64 && offset <= MMIO_SIZE - 8; ++count){
        uint32_t header = read32(registers,offset);
        if((header & 255) == 1){
            write32(registers,offset,header | (1u << 24));
            if(!wait_bits(registers,offset,1u << 16,0,1000)) return 0;
            write32(registers,offset + 4,0xe0000000u);
            return 1;
        }
        unsigned next = (header >> 8) & 255;
        if(!next) return 1;
        offset += next * 4;
    }
    return offset == 0;
}

static int controller(uint64_t bar, unsigned *ports, unsigned *slots){
    controller_stage = 2;
    registers = (void *)(uintptr_t)vmem__map_mmio(bar,MMIO_SIZE);
    if(!registers) return 0;
    uint32_t cap = read32(registers,0);
    unsigned offset = cap & 255, version = cap >> 16;
    uint32_t first = read32(registers,4), second = read32(registers,8), capabilities = read32(registers,0x10);
    *slots = first & 255;
    *ports = first >> 24;
    unsigned scratch = ((second >> 27) & 31) | (((second >> 21) & 31) << 5);
    unsigned run = read32(registers,0x18) & ~31u, doorbell = read32(registers,0x14) & ~3u;
    if(version < 0x100 || offset < 0x20 || !*slots || !*ports || scratch > SCRATCH_LIMIT ||
       offset + 0x400 + *ports * 16 > MMIO_SIZE || run < offset || run > MMIO_SIZE - 64 ||
       doorbell < offset || doorbell > MMIO_SIZE - 4u * (*slots + 1) || !take_ownership(capabilities)) return 0;
    controller_stage = 3;
    entry_size = capabilities & 4 ? 16 : 8;
    port_power_control = (capabilities >> 3) & 1;
    operational = registers + offset;
    doorbells = registers + doorbell;
    interrupter = registers + run + 0x20;
    write32(operational,0,0);
    if(!wait_bits(operational,4,1,1,100)) return 0;
    controller_stage = 4;
    write32(operational,0,2);
    settle(2);
    if(!wait_bits(operational,0,2,0,500) || !wait_bits(operational,4,1u << 11,0,500) ||
       !(read32(operational,8) & 1)) return 0;

    controller_stage = 5;
    size_t bytes = (sizeof(Dma) + PAGE - 1) & ~(size_t)(PAGE - 1);
    dma_pages = bytes / PAGE + scratch;
    int64_t address = pmem__alloc_n(dma_pages);
    if(address < 0) return 0;
    dma_base = (uint64_t)address;
    dma = (void *)(uintptr_t)vmem__phys_to_virt(address);
    memset(dma,0,bytes + scratch * PAGE);
    for(unsigned i = 0; i < scratch; ++i) dma->scratch[i] = dma_base + bytes + i * PAGE;
    if(scratch) dma->dcbaa[0] = physical(dma->scratch);
    reset_ring(&commands,dma->commands);
    event_index = 0;
    event_cycle = 1;
    dma->segment = (Segment){physical(dma->events),RING_SIZE,0};
    write32(operational,0x38,*slots);
    write64(operational,0x30,physical(dma->dcbaa));
    write64(operational,0x18,physical(dma->commands) | 1);
    write32(interrupter,0,1);
    write32(interrupter,8,1);
    write64(interrupter,0x18,physical(dma->events));
    write64(interrupter,0x10,physical(&dma->segment));
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    write32(operational,0,1);
    return wait_bits(operational,4,1,0,100);
}

static unsigned root_port(unsigned port){ return 0x400 + (port - 1u) * 16; }

static void power_ports(void){
    if(port_power_control){
        for(unsigned port = 1; port <= port_count; ++port){
            unsigned offset = root_port(port);
            uint32_t state = read32(operational,offset);
            if(!(state & PORT_POWER)) write32(operational,offset,(state & PORT_WRITABLE) | PORT_POWER);
        }
    }
}

static unsigned mouse_buttons(void){
    unsigned buttons = 0;
    for(unsigned index = 0; index < DEVICES; ++index){
        if(devices[index].active && devices[index].protocol == 2) buttons |= devices[index].buttons;
    }
    return buttons;
}

static void keyboard(Device *dev, const uint8_t *report);

static void release_input(Device *dev){
    if(!dev->active) return;
    unsigned buttons = mouse_buttons();
    dev->active = 0;
    if(usb_network(dev)){
        if(phone == dev){
            phone = NULL;
            net_count = 0;
            tezz_nic_tether(NULL);
            serial__log("USB",dev->protocol == NCM ? "NCM tether detached" : "RNDIS tether detached");
        }
        return;
    }
    if(dev->protocol == 0x50){
        if(msc_active_dev >= 0 && &devices[msc_active_dev] == dev) msc_active_dev = -1;
        serial__log("USB","xHCI mass storage detached");
        return;
    }
    if(dev->protocol == 1){
        static const uint8_t empty[8];
        keyboard(dev,empty);
    }else{
        ++mouse_changes;
        ++mouse_detaches;
        last_mouse_port = dev->port;
        if(buttons != mouse_buttons()) mouse__inject_relative(0,0,mouse_buttons(),0);
    }
    serial__log("USB","xHCI boot input detached");
}

static void retire_slot(Device *dev){
    dma->dcbaa[dev->slot] = 0;
    if(dev->net_phys) pmem__free_n(dev->net_phys,TETHER_PAGES);
    *dev = (Device){0};
}

static void detach(Device *dev, int mark_dirty){
    if(dev->quarantined) return;
    int was_active = dev->active;
    release_input(dev);
    /* A slot can still own DMA after a failed Disable Slot command. */
    if(command(DISABLE_SLOT,dev->slot,0,0)){
        retire_slot(dev);
        if(mark_dirty && was_active) ports_dirty = 1;
    }else{
        /* Never retry a wedged slot from every input poll or reuse its DMA. */
        dev->quarantined = 1;
        probe_stage[dev->port] = 11;
    }
}

/* Stop a live mouse endpoint before discarding its ring. A completion can
   race the stop command and must not submit another report in that window. */
static int stop_mouse(Device *dev){
    if(!dev->transfer) return 1;
    dev->stopping = 1;
    int code = submit_command((STOP_EP << TYPE_SHIFT) |
                            (dev->endpoint << 16) | (dev->slot << 24),0,0);
    unsigned state = *(volatile uint32_t *)context(dev->memory->output,dev->endpoint) & 7;
    if(code == SUCCESS || (code == 19 && (state == 2 || state == 3))) return 1;
    last_error[dev->port] = code ? code : 255;
    release_input(dev);
    dev->quarantined = 1;
    probe_stage[dev->port] = 11;
    return 0;
}

/* One bad interrupt transfer must not permanently strand a connected mouse.
   Keep the budget across successful enumeration until a real report arrives. */
static void retry_mouse(unsigned port){
    if(recoveries[port] >= 2) return;
    ++recoveries[port];
    attempted_port[port] = 0;
    settle_until[port] = pit__uptime_ms() + 125 * recoveries[port];
    if(next_port_check > settle_until[port]) next_port_check = settle_until[port];
}

static int retryable_stage(unsigned stage){
    return (stage >= 1 && stage <= 5) || (stage >= 13 && stage <= 15);
}

static void probe_port(unsigned port, unsigned index, uint32_t state){
    unsigned offset = root_port(port);
    int parked = probe_stage[port] == 10;
    attempted_port[port] = 1;
    last_error[port] = 0;
    first_interface[port] = rndis_stage[port] = rndis_status[port] = 0;
    probe_stage[port] = 1;
    device_ids[port] = 0;
    unsigned speed = (state >> 10) & 15;
    if(speed < 4 || !(state & PORT_ENABLED) || parked || retries[port]){
        write32(operational,offset,(state & PORT_WRITABLE) | PORT_RESET);
        if(!wait_bits(operational,offset,PORT_RESET | PORT_ENABLED,PORT_ENABLED,250)) return;
        settle(12);
        state = read32(operational,offset);
        speed = (state >> 10) & 15;
    }
    /* A disconnect during reset belongs to the next reconciliation. */
    if(!(state & PORT_CONNECTED) || (state & PORT_CONNECT_CHANGE)){
        /* Don't acknowledge a function change that occurred while waiting
           for reset. The next hub pass must debounce the new identity. */
        attempted_port[port] = 0;
        ports_dirty = 1;
        return;
    }
    write32(operational,offset,state & (PORT_WRITABLE | PORT_CHANGES));
    if(speed < 1 || speed > 5) return;
    probe_stage[port] = 2;
    Trb result;
    int code = submit_command(ENABLE_SLOT << TYPE_SHIFT,0,&result);
    if(code != SUCCESS){
        last_error[port] = code ? code : 255;
        return;
    }
    unsigned slot = result.control >> 24;
    if(slot == 0 || slot > slot_count) return;
    /* If Disable Slot completed after the timeout, Enable Slot can be
       the first proof this slot ID has been released. Drop the old owner
       now so a later port change cannot disable the new device. */
    for(unsigned i = 0; i < DEVICES; ++i){
        if(devices[i].slot != slot) continue;
        if(!devices[i].quarantined) return;
        unsigned old = devices[i].port;
        retire_slot(&devices[i]);
        probe_stage[old] = 0;
        attempted_port[old] = 0;
        ports_dirty = 1;
    }
    Device *dev = &devices[index];
    *dev = (Device){.memory = &dma->device[index],.port = port,.slot = slot,.speed = speed};
    memset(dev->memory,0,sizeof(*dev->memory));
    if(!attach(dev)){
        if(dev->protocol == 2) mouse_port[port] = 1;
        if(usb_network(dev)){
            if(boot_scan) attempted_port[port] = 0;
            else if(probe_stage[port] == 7) probe_stage[port] = dev->protocol == NCM ? 14 : 15;
            record_network(dev);
        }
        detach(dev, 0);
        return;
    }
    if(dev->parked) return;
    probe_stage[port] = 8;
    if(usb_network(dev)) record_network(dev);
    if(dev->protocol == 2) mouse_port[port] = 1;
    if(!boot_scan) arm_report(dev);
    if(dev->protocol == 2){ ++mouse_changes; ++mouse_attaches; last_mouse_port = dev->port; }
    serial__log("USB",dev->protocol == 1 ? "xHCI boot keyboard attached" :
                      dev->protocol == 2 ? "xHCI boot mouse attached" :
                      dev->protocol == NCM ? "NCM tether attached" :
                      dev->protocol == RNDIS ? "RNDIS tether attached" :
                                           "xHCI mass storage attached");
}

static void reconcile_ports(int initial){
    ports_dirty = 0;
    unsigned rescan = rescan_requested;
    rescan_requested = 0;
    int64_t now = pit__uptime_ms();
    next_port_check = now + 1000;
    int probed = 0;
    /* Give low/full-speed input devices first choice of slots, regardless
       of whether the boot stick occupies a lower numbered root port. */
    for(unsigned pass = initial ? 0 : 1; pass < 2; ++pass)
    for(unsigned port = 1; port <= port_count; ++port){
        if(!initial && port > 1 && (port - 1) % 4 == 0) hub_yield(0);
        now = pit__uptime_ms();
        unsigned offset = root_port(port);
        uint32_t state = read32(operational,offset);
        if(state == UINT32_MAX) continue;
        if(initial && (((state >> 10) & 15) <= 2) != (pass == 0)) continue;
        if(state & PORT_CHANGES){
            write32(operational,offset,state & (PORT_WRITABLE | PORT_CHANGES));
            // An enabled SuperSpeed port skips reset. Refresh its initial
            // snapshot so probe_port does not treat the acknowledged CSC
            // as an unplug and defer the boot volume until after mount.
            if(initial){
                state = read32(operational,offset);
                if(state == UINT32_MAX) continue;
            }
        }
        int connected = (state & PORT_CONNECTED) != 0;
        int changed = (state & PORT_CONNECT_CHANGE) != 0;
        if(!connected || changed){
            attempted_port[port] = 0;
            retries[port] = probe_stage[port] = 0;
            mouse_port[port] = last_error[port] = recoveries[port] = 0;
            device_ids[port] = 0;
            first_interface[port] = rndis_stage[port] = rndis_status[port] = 0;
            settle_until[port] = connected && !initial ? now + 100 : 0;
        }
        Device *existing = 0;
        for(unsigned index = 0; index < DEVICES; ++index){
            if(devices[index].slot && devices[index].port == port){ existing = &devices[index]; break; }
        }
        if(existing && existing->quarantined && (changed || rescan)){
            /* Retry Disable Slot once per physical change or explicit
               rescan. Keep the old DMA pinned on any uncertain result. */
            existing->quarantined = 0;
            detach(existing,0);
            if(!existing->slot){
                probe_stage[port] = attempted_port[port] = 0;
                settle_until[port] = pit__uptime_ms() + 100;
                ports_dirty = 1;
            }
            continue;
        }
        /* Some Android gadget switches leave the root port connected but
           disabled without a latched CSC. Re-enumerate a parked phone in
           that state even when a manual rescan hasn't been requested. */
        if((rescan || !(state & PORT_ENABLED)) && connected && !changed && existing && existing->parked &&
           existing->protocol == MEDIA_DEVICE && !existing->quarantined){
            detach(existing,0);
            if(!existing->slot){
                attempted_port[port] = retries[port] = probe_stage[port] = 0;
                device_ids[port] = 0;
                settle_until[port] = pit__uptime_ms() + 100;
                ports_dirty = 1;
            }
            continue;
        }
        if(connected && !changed && existing && existing->active && existing->protocol == 2){
            if(rescan || !(state & PORT_ENABLED)){
                if(rescan) recoveries[port] = 0;
                if(!stop_mouse(existing)) continue;
                detach(existing,1);
                if(!existing->slot) retry_mouse(port);
                continue;
            }
            /* A doorbell is a notification, not a second transfer. Never
               reset an idle mouse just because the user hasn't moved it. */
            if(existing->first_check && now >= existing->first_check && !existing->reports){
                existing->first_check = 0;
                ring_doorbell(existing->slot,existing->endpoint);
            }
        }
        if(existing && ((!existing->active && !existing->parked) || !connected || changed)){
            int av_retry=probe_stage[port]==18 && connected && !changed;
            detach(existing, 1);
            if(existing->slot) probe_stage[port] = 11;
            else if(av_retry){
                attempted_port[port]=0;
                settle_until[port]=pit__uptime_ms()+200;
                ports_dirty=1;
            }
            else if(connected && !changed && mouse_port[port]) retry_mouse(port);
            else if(connected && changed) ports_dirty = 1;
            /* Never probe from a PORTSC snapshot taken before a wait. */
            continue;
        }
        if(rescan && !existing && connected && !changed &&
           (mouse_port[port] || retryable_stage(probe_stage[port]))){
            attempted_port[port] = retries[port] = recoveries[port] = 0;
        }
        if(existing || !connected || attempted_port[port] || ((state >> 10) & 15) > 5) continue;
        if(!initial && probed){
            if(next_port_check > now + 20) next_port_check = now + 20;
            continue;
        }
        if(now < settle_until[port]){
            if(next_port_check > settle_until[port]) next_port_check = settle_until[port];
            continue;
        }
        for(unsigned index = 0; index < DEVICES; ++index){
            if(devices[index].slot) continue;
            probe_port(port,index,state);
            // One deferred retry for a slow port, descriptor or phone. Never retry
            // unsupported interfaces, live DMA slots or storage commands.
            if(!devices[index].slot && mouse_port[port]){
                retry_mouse(port);
            }else if(!devices[index].slot && retryable_stage(probe_stage[port]) && !retries[port]){
                retries[port] = 1;
                attempted_port[port] = 0;
                settle_until[port] = pit__uptime_ms() + 250;
                if(next_port_check > settle_until[port]) next_port_check = settle_until[port];
            }
            probed = 1;
            break;
        }
    }
}

/* The first probe can defer Enable Slot / Address Device until after the
   kernel's only home mount. Run those bounded retries before exposing /home.
   Never restart an outstanding transfer or reclaim a quarantined slot. */
int tezz_usb_wait_boot(void){
    if(!boot_scan || !port_count || hid_only || hub_pending) return 0;
    settle(300);
    reconcile_ports(1);
    return 1;
}

static _Noreturn void hub_worker(void){
    for(;;){
        reconcile_ports(0);
        next_scan_allowed = pit__uptime_ms() + 16;
        hub_pending = 0;
        hub_yield(0);
    }
}

/* xHCI 4.6.6. A still-connected stick is not a disconnect. Remove the bulk
   endpoints but reserve the slot/address until the physical port changes.
   The mounted home disk and input slots never enter this path. */
int64_t TEZZ_ABI tezz_usb_finish_boot(int64_t keep_home){
    for(unsigned i = 0; i < DEVICES; ++i){
        Device *dev = &devices[i];
        if(!dev->active || dev->protocol != 0x50 || (keep_home && (int)i == msc_active_dev)) continue;
        unsigned port = dev->port;
        uint32_t state = read32(operational,root_port(port));
        if((state & (PORT_CONNECTED|PORT_ENABLED|PORT_CONNECT_CHANGE)) !=
           (PORT_CONNECTED|PORT_ENABLED)) continue;
        if(msc_active_dev == (int)i) msc_active_dev = -1;
        dev->active = 0;
        int code = submit_command((CONFIGURE_EP << TYPE_SHIFT) | (1u << 9) |
                                  (dev->slot << 24),0,0);
        if(code != SUCCESS) last_error[port] = code ? code : 255;
        if(code == SUCCESS && control(dev,0,9,0,0,0)){
            dev->parked = 1;
            probe_stage[port] = 10;
            attempted_port[port] = 1;
            serial__log("USB","Unused storage parked");
        }else{
            /* Do not recycle DMA after an unconfirmed command. */
            dev->quarantined = 1;
            probe_stage[port] = 11;
        }
    }
    /* No HID transfer can complete during the boot disk probe, when the
       input queues are still being initialized or cleared. */
    boot_scan = 0;
    for(unsigned i = 0; i < DEVICES; ++i){
        Device *dev = &devices[i];
        if(dev->active && !dev->transfer) arm_report(dev);
    }
    ports_dirty = 1;
    return 0;
}

int64_t TEZZ_ABI tezz_usb_rescan(void){
    if(!port_count) return 0;
    rescan_requested = 1;
    ports_dirty = 1;
    return 1;
}

/* Explicit Setup retry or mkpersist can reclaim parked drives. Do not compete with a
   pending hub command, or act on a different stick after a port change. */
int64_t TEZZ_ABI tezz_usb_prepare_storage(void){
    if(hub_pending || ports_dirty) return -1;
    for(unsigned port = 1; port <= port_count; ++port){
        if(probe_stage[port] != 10) continue;
        uint32_t state = read32(operational,root_port(port));
        if(!(state & PORT_CONNECTED) || (state & PORT_CONNECT_CHANGE)) return -1;
        for(unsigned i = 0; i < DEVICES; ++i){
            if(!devices[i].parked || devices[i].port != port) continue;
            detach(&devices[i],0);
            if(devices[i].slot) return -1;
            state = read32(operational,root_port(port));
            if(!(state & PORT_CONNECTED) || (state & PORT_CONNECT_CHANGE)) return -1;
            probe_port(port,i,state);
            break;
        }
        if(probe_stage[port] != 8) return -1;
    }
    return 0;
}

int64_t TEZZ_ABI tezz_usb_init(int64_t input_only){
    hid_only = input_only != 0;
    for(int64_t i = 0, count = pci__get_count(); i < count; ++i){
        int64_t bus = pci__get_bus(i), dev = pci__get_dev(i), fn = pci__get_func(i);
        uint32_t class = (uint32_t)pci__read_32(bus,dev,fn,8);
        if(class >> 8 != 0x0c0330) continue;
        controller_stage = 1;
        uint32_t low = (uint32_t)pci__read_32(bus,dev,fn,0x10);
        if((low & 1) || (low & 6) == 2 || (low & 6) == 6) continue;
        uint64_t bar = low & ~15u;
        if((low & 6) == 4) bar |= (uint64_t)(uint32_t)pci__read_32(bus,dev,fn,0x14) << 32;
        if(!bar || bar > 0x000fffffffff0000ull) continue;
        unsigned pci_command = (unsigned)pci__read_32(bus,dev,fn,4) & 65535;
        pci__write_32(bus,dev,fn,4,pci_command | 6);
        unsigned ports, slots;
        if(controller(bar,&ports,&slots)){
            port_count = ports;
            slot_count = slots;
            controller_stage = 6;
            power_ports();
            settle(100);
            boot_scan = 1;
            reconcile_ports(1);
        }
        else{
            if(operational){
                write32(operational,0,0);
                if(wait_bits(operational,4,1,1,100) && dma) pmem__free_n(dma_base,dma_pages);
            }
            pci__write_32(bus,dev,fn,4,pci_command);
            serial__log("USB","xHCI initialization unavailable");
        }
        int attached = 0;
        for(unsigned i = 0; i < DEVICES; ++i) attached += devices[i].active;
        return attached;
    }
    return 0;
}

int64_t TEZZ_ABI tezz_usb_has_mouse(void){
    for(unsigned i = 0; i < DEVICES; ++i)
        if(devices[i].active && devices[i].protocol == 2) return 1;
    return 0;
}

static unsigned scan(unsigned usage){
    static const uint16_t keys[132] = {
        [4]=0x1e,0x30,0x2e,0x20,0x12,0x21,0x22,0x23,0x17,0x24,0x25,0x26,0x32,
        0x31,0x18,0x19,0x10,0x13,0x1f,0x14,0x16,0x2f,0x11,0x2d,0x15,0x2c,
        [30]=2,3,4,5,6,7,8,9,10,11,0x1c,1,0x0e,0x0f,0x39,0x0c,0x0d,0x1a,
        0x1b,0x2b,0x2b,0x27,0x28,0x29,0x33,0x34,0x35,0x3a,
        [58]=0x3b,0x3c,0x3d,0x3e,0x3f,0x40,0x41,0x42,0x43,0x44,0x57,0x58,
        [71]=0x46,[73]=0x152,0x147,0x149,0x153,0x14f,0x151,0x14d,0x14b,0x150,0x148,
        [83]=0x45,0x135,0x37,0x4a,0x4e,0x11c,0x4f,0x50,0x51,0x4b,0x4c,0x4d,0x47,0x48,0x49,0x52,0x53
    };
    return usage < sizeof(keys) / sizeof(keys[0]) ? keys[usage] : 0;
}

static void deliver_key(unsigned code, unsigned release){
    if(!code || code >= sizeof(held_keys)) return;
    if(release){
        if(held_keys[code] == 0 || --held_keys[code] != 0) return;
    }else if(held_keys[code]++ != 0){
        return;
    }
    if(code & 0x100) keyboard__inject_scan(0xe0);
    keyboard__inject_scan((code & 127) | (release ? 128 : 0));
}

static int contains_usage(const uint8_t *report, unsigned code){
    for(unsigned i = 2; i < 8; ++i) if(report[i] == code) return 1;
    return 0;
}

static void keyboard(Device *dev, const uint8_t *report){
    for(unsigned i = 2; i < 8; ++i) if(report[i] >= 1 && report[i] <= 3) return;
    static const uint16_t modifiers[] = {0x1d,0x2a,0x38,0x15b,0x11d,0x36,0x138,0x15c};
    for(unsigned key = 0; key < 8; ++key){
        unsigned bit = 1u << key;
        if((report[0] ^ dev->keyboard[0]) & bit) deliver_key(modifiers[key],!(report[0] & bit));
    }
    for(unsigned i = 2; i < 8; ++i){
        if(dev->keyboard[i] && !contains_usage(report,dev->keyboard[i])) deliver_key(scan(dev->keyboard[i]),1);
        if(report[i] && !contains_usage(dev->keyboard,report[i])) deliver_key(scan(report[i]),0);
    }
    for(unsigned i = 0; i < 8; ++i) dev->keyboard[i] = report[i];
}

static void dispatch_event(const Trb *message){
    unsigned type = (message->control >> TYPE_SHIFT) & 63;
    if(aborting.command && type == COMMAND_EVENT){
        if((message->status >> 24) == 24) aborting.stopped = 1;
        else if(message->parameter == aborting.command) aborting.late = *message;
        return;
    }
    if(pending.type && matches_completion(message,pending.type,pending.parameter)){
        pending.reply = *message;
        pending.ready = 1;
        return;
    }
    if(type == PORT_EVENT){
        ++port_events;
        ports_dirty = 1;
    }
    if(type != TRANSFER_EVENT) return;
    unsigned slot = message->control >> 24, code = message->status >> 24;
    unsigned residue = message->status & 0xffffff;
    for(unsigned index = 0; index < DEVICES; ++index){
        Device *dev = &devices[index];
        if(dev->slot==slot && dev->protocol==HCI_USB && message->parameter){
            for(unsigned j=0;j<2;j++){
                if(dev->hci_rx[j].trb!=message->parameter) continue;
                unsigned size=j?dev->av.rx_size:dev->av.packet;
                dev->hci_rx[j].trb=0;
                dev->hci_rx[j].bytes=residue>size?0:size-residue;
                dev->hci_rx[j].code=code;
                return;
            }
        }
        if(dev->slot == slot && dev->notify_transfer && dev->notify_transfer == message->parameter){
            dev->notify_transfer = 0;
            /* An optional notification stall must not tear down bulk data. */
            if(code != SUCCESS && code != SHORT_PACKET) dev->notify_ep = 0;
            return;
        }
        if(dev->active && usb_network(dev) && dev->slot == slot){
            if(code != SUCCESS && code != SHORT_PACKET){
                last_error[dev->port] = code;
                probe_stage[dev->port] = 9;
                record_network(dev);
                release_input(dev);
                ports_dirty = 1;
            }else if(dev->transfer == message->parameter){
                unsigned limit = receive_limit(dev);
                if(residue <= limit) tether_receive(dev->net_dma,limit-residue);
                arm_report(dev);
            }else{
                for(unsigned i = 0; i < TETHER_QUEUE; ++i)
                    if(dev->net_tx[i] == message->parameter) dev->net_tx[i] = 0;
            }
            return;
        }
        if(!dev->active || dev->protocol == 0x50 || dev->slot != slot || dev->transfer != message->parameter) continue;
        if(dev->stopping || !dev->transfer) return;
        if((code != SUCCESS && code != SHORT_PACKET) || residue > dev->packet ||
           !(read32(operational,root_port(dev->port)) & PORT_CONNECTED)){
            probe_stage[dev->port] = 9;
            last_error[dev->port] = code;
            release_input(dev);
            ports_dirty = 1;
            return;
        }
        const uint8_t *report = dev->memory->report;
        unsigned length = dev->packet - residue;
        if(dev->protocol == 1 && length >= 8) keyboard(dev,report);
        else if(dev->protocol == 2 && length >= 3){
            ++mouse_reports;
            ++dev->reports;
            recoveries[dev->port] = 0;
            int buttons = report[0] & 7, wheel = length >= 4 ? -(int8_t)report[3] : 0;
            if(buttons != dev->buttons || report[1] || report[2] || wheel){
                dev->buttons = buttons;
                mouse__inject_relative((int8_t)report[1],(int8_t)report[2],mouse_buttons(),wheel);
            }else ++ignored_reports;
        }
        arm_report(dev);
        return;
    }
}

int64_t TEZZ_ABI tezz_usb_poll(void){
    if(!port_count) return 0;
    int64_t start = pit__uptime_ms();
    unsigned before = mouse_attaches;
    Trb message;
    for(unsigned i = 0; i < 16 && event(&message); ++i){
        dispatch_event(&message);
        if((i & 3) == 3 && pit__uptime_ms() > start) break;
    }
    /* Android may change USB function during a descriptor/control read.
       Wake only the waiting EP0 owner, retaining all buffers until Disable
       Slot confirms teardown. 254 denotes a local disconnect, not timeout. */
    if(hub_pending && pending.type == TRANSFER_EVENT && !pending.ready && ep0.port &&
       pending.parameter == ep0.status && connection_changed(ep0.port)){
        pending.reply = (Trb){.status = 254u << 24};
        pending.ready = 1;
        ports_dirty = 1;
    }
    if(!hub_pending && start >= next_scan_allowed && (ports_dirty || start >= next_port_check)){
        if(!hub_sp){
            /* Six saved registers, return PC, then SysV entry alignment. */
            uintptr_t *frame = hub_stack + sizeof(hub_stack)/sizeof(*hub_stack) - 8;
            frame[6] = (uintptr_t)hub_worker;
            hub_sp = (uintptr_t)frame;
        }
        hub_pending = 1;
    }
    if(hub_pending && (start >= wake_at || (pending.type && pending.ready))){
        ++poll_slices;
        in_hub = 1;
        tezz_usb_switch(&caller_sp,hub_sp);
        in_hub = 0;
    }
    int64_t elapsed = pit__uptime_ms() - start;
    if(elapsed > peak_poll_ms) peak_poll_ms = elapsed;
    if(elapsed >= 8) ++slow_polls;
    return before != mouse_attaches;
}

/* The desktop runs on the same thread as the kernel poller. */
int64_t tezz_mouse_changes(void){ return mouse_changes; }
int64_t tezz_mouse_attaches(void){ return mouse_attaches; }

int64_t TEZZ_ABI tezz_usb_info(int64_t field){
    if(field == 6) return controller_stage;
    if(field == 7) return mouse_reports;
    if(field == 8) return peak_poll_ms;
    if(field == 9) return slow_polls;
    if(field == 10) return port_events;
    if(field == 11) return timeouts;
    if(field == 12) return poll_slices;
    if(field == 13) return ignored_reports;
    if(field == 14) return phone && phone->active;
    if(field == 15) return net_rx;
    if(field == 16) return net_tx;
    if(field == 17) return net_drops;
    if(field == 20) return phone && phone->active && phone->protocol == NCM;
    if(field == 21) return last_network.port;
    if(field == 22) return last_network.id;
    if(field == 23) return last_network.mode;
    if(field == 24) return last_network.step;
    if(field == 25) return last_network.status;
    if(field == 26) return last_network.stage;
    if(field == 27) return last_network.cc;
    if(field == 19) return ring_recoveries;
    if(field == 18){
        unsigned count = 0;
        for(unsigned i = 0; i < DEVICES; ++i)
            if(devices[i].parked && !devices[i].quarantined && devices[i].protocol == MEDIA_DEVICE) ++count;
        return count;
    }
    if(field > 256 && field <= 256 + port_count) return probe_stage[field - 256];
    if(field > 512 && field <= 512 + port_count) return device_ids[field - 512];
    if(field > 768 && field <= 768 + port_count) return last_error[field - 768];
    if(field > 1280 && field <= 1280 + port_count) return first_interface[field - 1280];
    if(field > 1536 && field <= 1536 + port_count) return rndis_stage[field - 1536];
    if(field > 1792 && field <= 1792 + port_count) return rndis_status[field - 1792];
    if(field > 1024 && field <= 1024 + port_count){
        for(unsigned i = 0; i < DEVICES; ++i)
            if(devices[i].active && devices[i].port == field - 1024 && devices[i].protocol == 2)
                return devices[i].reports;
        return -1;
    }
    if(field == 0) return port_count;
    if(field == 3) return mouse_attaches;
    if(field == 4) return mouse_detaches;
    if(field == 5) return last_mouse_port;
    if(field != 1 && field != 2 && field != 0x50) return -1;
    int count = 0;
    for(unsigned i = 0; i < DEVICES; ++i)
        if(devices[i].active && devices[i].protocol == field) ++count;
    return count;
}

int64_t TEZZ_ABI tezz_usb_msc_next(void){
    if(!port_count || !msc_dma) return 0;
    while(msc_probe_idx < DEVICES){
        unsigned idx = msc_probe_idx++;
        if(devices[idx].active && devices[idx].protocol == 0x50 && devices[idx].msc_sectors > 0){
            msc_active_dev = (int)idx;
            return (int64_t)devices[idx].msc_sectors;
        }
    }
    return 0;
}

void TEZZ_ABI tezz_usb_msc_reset(void){
    msc_probe_idx = 0;
    msc_active_dev = -1;
}

static int msc_transfer_on(int index, int64_t lba, int64_t count, void *buffer, int write){
    if(index < 0 || !devices[index].active || !msc_dma || !buffer ||
       lba < 0 || count < 1 || (uint64_t)lba >= devices[index].msc_sectors ||
       (uint64_t)count > devices[index].msc_sectors - (uint64_t)lba || (uint64_t)lba > 0xffffffffu) return -1;
    Device *dev = &devices[index];
    uint8_t *ptr = (uint8_t *)buffer;
    // One normal TRB per data stage. Stop at the next 64 KiB boundary.
    unsigned limit = (65536u - ((msc_dma_phys + 4096) & 65535u)) / 512u;
    if(limit > MSC_CHUNK_SECTORS - 8) limit = MSC_CHUNK_SECTORS - 8;
    if(!limit) return -1;
    while(count > 0){
        unsigned chunk = count > limit ? limit : (unsigned)count;
        unsigned bytes = chunk * 512u;
        uint8_t *data = msc_dma + 4096;
        if(write) memcpy(data, ptr, bytes);
        uint8_t cdb[16];
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = write ? 0x2A : 0x28;
        cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16);
        cdb[4] = (uint8_t)(lba >> 8); cdb[5] = (uint8_t)lba;
        cdb[7] = (uint8_t)(chunk >> 8); cdb[8] = (uint8_t)chunk;
        if(scsi_command(dev, cdb, 10, msc_dma_phys + 4096, bytes, !write) != 0) return -1;
        if(write){
            msc_written(&dev->sync,(uint32_t)lba,chunk);
            if(dev->udisk){
                /* A successful CSW alone is insufficient on a bridge without
                 * cache controls. Compare every sector before proceeding. */
                cdb[0]=0x28;
                memset(data,0,bytes);
                if(scsi_command(dev,cdb,10,msc_dma_phys+4096,bytes,1)) return -1;
                if(memcmp(data,ptr,bytes)){
                    msc_issue="USB write readback mismatch";
                    return -1;
                }
            }
        } else memcpy(ptr, data, bytes);
        lba += chunk;
        count -= chunk;
        ptr += bytes;
    }
    return 0;
}

static int usb_msc_transfer(int64_t lba, int64_t count, void *buffer, int write){
    msc_issue="";
    if(msc_active_dev<0){
        msc_issue="USB home disconnected";
        return -1;
    }
    return msc_transfer_on(msc_active_dev,lba,count,buffer,write);
}

// Never switch the block device used by the persistent /home mount.
// The importer runs synchronously in the foreground, outside hub polling.
int64_t tezz_extra_drive(int *index){
    if(hub_pending || hid_only) return -1;
    *index=-1;
    for(unsigned i=0;i<DEVICES;i++){
        Device *d=&devices[i];
        if((int)i==msc_active_dev || !d->active || d->protocol!=0x50 ||
           !d->msc_sectors || d->quarantined) continue;
        if(*index>=0) return -2;
        *index=(int)i;
    }
    return *index<0?0:(int64_t)devices[*index].msc_sectors;
}

int tezz_extra_read_many(int index,uint32_t lba,unsigned count,void *dst){
    if(index<0 || index>=DEVICES || index==msc_active_dev || hub_pending) return -1;
    Device *d=&devices[index];
    if(!d->active || d->protocol!=0x50 || d->quarantined) return -1;
    unsigned flags=PORT_CONNECTED|PORT_ENABLED|PORT_CONNECT_CHANGE;
    if((read32(operational,root_port(d->port))&flags)!=(PORT_CONNECTED|PORT_ENABLED)) return -1;
    return msc_transfer_on(index,lba,count,dst,0);
}
int tezz_extra_read(int index,uint32_t lba,void *dst){
    return tezz_extra_read_many(index,lba,1,dst);
}

/* Configure bulk endpoints only for an explicit Phone import. No repeating
   transfers are armed. A failed pipe cannot be reused until re-enumeration. */
int tezz_mtp_open(void){
    if(hub_pending || hid_only) return -1;
    int found=-1;
    for(int i=0;i<DEVICES;i++){
        Device *d=&devices[i];
        if(!d->parked || d->protocol!=MEDIA_DEVICE || d->quarantined || d->mtp<=0) continue;
        if(found>=0) return -1;
        found=i;
    }
    if(found<0) return -1;
    Device *d=&devices[found];
    if(d->mtp==2) return found;
    uint32_t *input=d->memory->input;
    memset(input,0,sizeof(d->memory->input));
    input[1]=1u|(1u<<d->endpoint)|(1u<<d->bulk_out_ep);
    unsigned high=d->endpoint>d->bulk_out_ep?d->endpoint:d->bulk_out_ep;
    uint32_t *slot=context(input,1);
    slot[0]=(d->speed<<20)|(high<<27);
    slot[1]=d->port<<16;
    endpoint_context(context(input,d->endpoint+1),&d->interrupt,6,d->packet,0);
    endpoint_context(context(input,d->bulk_out_ep+1),&d->bulk_out,2,d->bulk_out_packet,0);
    d->mtp=-1;
    if(!command(CONFIGURE_EP,d->slot,physical(input),0)) return -1;
    d->mtp=2;
    return found;
}

void tezz_mtp_abort(int index){
    if(index>=0 && index<DEVICES) devices[index].mtp=-1;
}

int tezz_mtp_bulk(int index, int input, uint8_t *bytes, unsigned length){
    if(index<0 || index>=DEVICES || hub_pending || !bytes || !length) return -1;
    Device *d=&devices[index];
    if(d->mtp!=2 || !d->parked || d->quarantined || length>sizeof d->memory->descriptor) return -1;
    unsigned flags=PORT_CONNECTED|PORT_ENABLED|PORT_CONNECT_CHANGE;
    if((read32(operational,root_port(d->port))&flags)!=(PORT_CONNECTED|PORT_ENABLED)) return -1;
    uint8_t *buf=d->memory->descriptor;
    if(!input) memcpy(buf,bytes,length);
    unsigned actual=0;
    if(!bulk_transfer_ms(d,input?d->endpoint:d->bulk_out_ep,input?&d->interrupt:&d->bulk_out,
                        physical(buf),length,&actual,750)) return -1;
    if(input) memcpy(bytes,buf,actual);
    return (int)actual;
}

int64_t TEZZ_ABI tezz_usb_msc_read(int64_t lba, int64_t count, void *buffer){
    return usb_msc_transfer(lba, count, buffer, 0);
}

int64_t TEZZ_ABI tezz_usb_msc_write(int64_t lba, int64_t count, void *buffer){
    return usb_msc_transfer(lba, count, buffer, 1);
}

int64_t TEZZ_ABI tezz_usb_readback_only(void){
    return msc_active_dev>=0 && devices[msc_active_dev].active && devices[msc_active_dev].udisk;
}

static int flush_msc(int allow_readback){
    if(msc_active_dev < 0 || !devices[msc_active_dev].active) {
        msc_issue="USB home disconnected";
        return -1;
    }
    Device *dev=&devices[msc_active_dev];
    int rc=msc_sync(&dev->sync,msc_sync_run,dev,dev->memory->descriptor+128);
    if(rc==MSC_NO_BARRIER && allow_readback && dev->udisk && dev->sync.dirty){
        uint8_t ready[6]={0};
        if(scsi_command(dev,ready,6,0,0,1)){
            dev->sync.result=msc_issue;
            return -1;
        }
        dev->sync.result="Readback only (no USB flush)";
        dev->sync.dirty=0;
        rc=0;
    }
    msc_issue=rc ? dev->sync.result : "";
    return rc;
}

int64_t TEZZ_ABI tezz_usb_msc_flush(void){ return flush_msc(0); }

/* Only for redundant records whose caller also validates the complete
 * snapshot or boot record after this call. Not a durability guarantee. */
int tezz_usb_finish_redundant_write(void){ return flush_msc(1); }

/* Keep the last barrier report across subsequent reads and SSH queries. */
const char *TEZZ_ABI tezz_msc_barrier(void){
    if(msc_active_dev<0 || !devices[msc_active_dev].sync.attempts) return "";
    return devices[msc_active_dev].sync.result;
}

int64_t TEZZ_ABI tezz_msc_detail(int64_t field){
    if(msc_active_dev<0) return -1;
    const MscSync *s=&devices[msc_active_dev].sync;
    if(field==0) return s->initial;
    if(field==1) return s->opcode;
    if(field==2) return s->sense;
    return s->attempts;
}
