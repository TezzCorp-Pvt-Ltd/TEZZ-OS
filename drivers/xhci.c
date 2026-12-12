#include <stddef.h>
#include <stdint.h>

#define NOVA_ABI __attribute__((ms_abi))
extern int64_t NOVA_ABI pci__get_count(void);
extern int64_t NOVA_ABI pci__get_bus(int64_t);
extern int64_t NOVA_ABI pci__get_dev(int64_t);
extern int64_t NOVA_ABI pci__get_func(int64_t);
extern int64_t NOVA_ABI pci__read_32(int64_t, int64_t, int64_t, int64_t);
extern int64_t NOVA_ABI pci__write_32(int64_t, int64_t, int64_t, int64_t, int64_t);
extern int64_t NOVA_ABI pmem__alloc_n(int64_t);
extern int64_t NOVA_ABI pmem__free_n(int64_t, int64_t);
extern int64_t NOVA_ABI vmem__phys_to_virt(int64_t);
extern int64_t NOVA_ABI vmem__map_mmio(int64_t, int64_t);
extern int64_t NOVA_ABI pit__uptime_ms(void);
extern int64_t NOVA_ABI serial__log(const char *, const char *);
extern int64_t NOVA_ABI keyboard__inject_scan(int64_t);
extern int64_t NOVA_ABI mouse__inject_relative(int64_t, int64_t, int64_t, int64_t);
extern void *memset(void *, int, size_t);

enum { MMIO_SIZE = 65536, PAGE = 4096, RING_SIZE = 64, DEVICES = 4, SCRATCH_LIMIT = 64 };
enum { CYCLE = 1, TYPE_SHIFT = 10, IOC = 32, IDT = 64 };
enum { NORMAL = 1, SETUP = 2, DATA = 3, STATUS = 4, LINK = 6, ENABLE_SLOT = 9,
       DISABLE_SLOT = 10, ADDRESS_DEVICE = 11, CONFIGURE_EP = 12, EVALUATE = 13,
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
    _Alignas(1024) Trb command[RING_SIZE], interrupt[RING_SIZE];
    _Alignas(64) uint8_t descriptor[512], report[64];
} DeviceMemory;
typedef struct {
    _Alignas(64) uint64_t dcbaa[256], scratch[SCRATCH_LIMIT];
    _Alignas(1024) Trb commands[RING_SIZE], events[RING_SIZE];
    _Alignas(64) Segment segment;
    DeviceMemory device[DEVICES];
} Dma;
typedef struct {
    Ring command, interrupt;
    DeviceMemory *memory;
    uint64_t transfer;
    unsigned slot, port, speed, endpoint, packet, interval, protocol, interface;
    uint8_t keyboard[8];
    int buttons;
    int active;
} Device;

static uint8_t *registers, *operational, *interrupter, *doorbells;
static Dma *dma;
static uint64_t dma_base;
static size_t dma_pages;
static Ring commands;
static Device devices[DEVICES];
static unsigned entry_size, event_index, event_cycle, port_count, slot_count, port_power_control;
static int ports_dirty;
static uint8_t attempted_port[256], held_keys[384];

static void dispatch_event(const Trb *message);

_Static_assert(sizeof(Trb) == 16 && sizeof(Segment) == 16, "xHCI ring layout");

static uint32_t read32(const uint8_t *base, unsigned offset){
    return *(const volatile uint32_t *)(base + offset);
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
    do {
        if((read32(base,offset) & mask) == value) return 1;
        __asm__ volatile("pause");
    } while(pit__uptime_ms() < deadline);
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

static int completion(unsigned type, uint64_t parameter, Trb *result){
    int64_t deadline = pit__uptime_ms() + 700;
    do {
        Trb entry;
        if(event(&entry)){
            if(((entry.control >> TYPE_SHIFT) & 63) == type && entry.parameter == parameter){
                if(result) *result = entry;
                return entry.status >> 24;
            }
            dispatch_event(&entry);
        }
        __asm__ volatile("pause");
    } while(pit__uptime_ms() < deadline);
    return 0;
}

static int command(unsigned type, unsigned slot, uint64_t parameter, Trb *result){
    uint64_t trb = enqueue(&commands,parameter,0,(type << TYPE_SHIFT) | (slot << 24));
    ring_doorbell(0,0);
    return completion(COMMAND_EVENT,trb,result) == SUCCESS;
}

static int control(Device *dev, unsigned type, unsigned request, unsigned value,
                   unsigned index, unsigned length){
    uint64_t packet = type | (request << 8) | (value << 16) |
                      ((uint64_t)index << 32) | ((uint64_t)length << 48);
    enqueue(&dev->command,packet,8,(SETUP << TYPE_SHIFT) | IDT | (length ? (3u << 16) : 0));
    if(length){
        memset(dev->memory->descriptor,0,sizeof(dev->memory->descriptor));
        enqueue(&dev->command,physical(dev->memory->descriptor),length,(DATA << TYPE_SHIFT) | (1u << 16));
    }
    uint64_t status = enqueue(&dev->command,0,0,(STATUS << TYPE_SHIFT) | IOC | (length ? 0 : (1u << 16)));
    ring_doorbell(dev->slot,1);
    return completion(TRANSFER_EVENT,status,0) == SUCCESS;
}

static unsigned word(const uint8_t *ptr){ return ptr[0] | (unsigned)ptr[1] << 8; }

static int find_endpoint(Device *dev, unsigned length){
    const uint8_t *bytes = dev->memory->descriptor;
    unsigned protocol = 0;
    for(unsigned pos = 0; pos + 2 <= length;){
        const uint8_t *record = bytes + pos;
        unsigned size = record[0];
        if(size < 2 || size > length - pos) break;
        if(record[1] == 4){
            protocol = 0;
            if(size >= 9 && record[3] == 0 && record[5] == 3 && record[6] == 1 &&
               (record[7] == 1 || record[7] == 2)){
                protocol = record[7];
                dev->interface = record[2];
            }
        }else if(protocol && record[1] == 5 && size >= 7 &&
                 (record[2] & 0x80) && (record[2] & 15) && (record[3] & 3) == 3){
            unsigned packet = word(record + 4);
            if(packet < (protocol == 1 ? 8u : 3u) || packet > sizeof(dev->memory->report) || !record[6])
                return 0;
            dev->endpoint = (record[2] & 15) * 2 + 1;
            dev->packet = packet;
            dev->interval = 0;
            if(dev->speed == 3){
                dev->interval = record[6] < 16 ? record[6] - 1 : 15;
            }else{
                for(unsigned units = record[6] * 8u; units > 1; units >>= 1) ++dev->interval;
            }
            dev->protocol = protocol;
            return 1;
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
    entry[4] = type == 4 ? 8 : packet | (packet << 16);
}

static void arm_report(Device *dev){
    dev->transfer = enqueue(&dev->interrupt,physical(dev->memory->report),dev->packet,
                            (NORMAL << TYPE_SHIFT) | IOC | 4);
    ring_doorbell(dev->slot,dev->endpoint);
}

static int attach(Device *dev){
    DeviceMemory *memory = dev->memory;
    unsigned initial_packet = dev->speed == 3 ? 64 : 8;
    reset_ring(&dev->command,memory->command);
    reset_ring(&dev->interrupt,memory->interrupt);
    dma->dcbaa[dev->slot] = physical(memory->output);
    uint32_t *input = memory->input;
    input[1] = 3;
    uint32_t *slot = context(input,1);
    slot[0] = (dev->speed << 20) | (1u << 27);
    slot[1] = dev->port << 16;
    endpoint_context(context(input,2),&dev->command,4,initial_packet,0);
    if(!command(ADDRESS_DEVICE,dev->slot,physical(input),0) || !control(dev,0x80,6,0x100,0,8)) return 0;
    unsigned packet = memory->descriptor[7];
    if(packet != 8 && packet != 16 && packet != 32 && packet != 64) return 0;
    if(packet != initial_packet){
        memset(input,0,sizeof(memory->input));
        input[1] = 2;
        context(input,2)[1] = packet << 16;
        if(!command(EVALUATE,dev->slot,physical(input),0)) return 0;
    }
    if(!control(dev,0x80,6,0x200,0,9) || memory->descriptor[1] != 2) return 0;
    unsigned length = word(memory->descriptor + 2);
    if(length < 9 || length > sizeof(memory->descriptor) ||
       !control(dev,0x80,6,0x200,0,length) || !find_endpoint(dev,length)) return 0;
    unsigned configuration = memory->descriptor[5];
    memset(input,0,sizeof(memory->input));
    input[1] = 1u | (1u << dev->endpoint);
    slot[0] = (dev->speed << 20) | (dev->endpoint << 27);
    slot[1] = dev->port << 16;
    endpoint_context(context(input,dev->endpoint + 1),&dev->interrupt,7,dev->packet,dev->interval);
    if(!command(CONFIGURE_EP,dev->slot,physical(input),0) ||
       !control(dev,0,9,configuration,0,0) || !control(dev,0x21,11,0,dev->interface,0)) return 0;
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
    entry_size = capabilities & 4 ? 16 : 8;
    port_power_control = (capabilities >> 3) & 1;
    operational = registers + offset;
    doorbells = registers + doorbell;
    interrupter = registers + run + 0x20;
    write32(operational,0,0);
    if(!wait_bits(operational,4,1,1,100)) return 0;
    write32(operational,0,2);
    if(!wait_bits(operational,0,2,0,500) || !wait_bits(operational,4,1u << 11,0,500) ||
       !(read32(operational,8) & 1)) return 0;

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
    if(dev->protocol == 1){
        static const uint8_t empty[8];
        keyboard(dev,empty);
    }else if(buttons != mouse_buttons()){
        mouse__inject_relative(0,0,mouse_buttons(),0);
    }
    serial__log("USB","xHCI boot input detached");
}

static void detach(Device *dev){
    release_input(dev);
    /* A slot can still own DMA after a failed Disable Slot command. */
    if(command(DISABLE_SLOT,dev->slot,0,0)){
        dma->dcbaa[dev->slot] = 0;
        *dev = (Device){0};
        ports_dirty = 1;
    }
}

static void probe_port(unsigned port, unsigned index, uint32_t state){
    unsigned offset = root_port(port);
    attempted_port[port] = 1;
    write32(operational,offset,(state & PORT_WRITABLE) | PORT_RESET);
    if(!wait_bits(operational,offset,PORT_RESET | PORT_ENABLED,PORT_ENABLED,250)) return;
    state = read32(operational,offset);
    unsigned speed = (state >> 10) & 15;
    /* A disconnect during reset belongs to the next reconciliation. */
    if(!(state & PORT_CONNECTED) || (state & PORT_CONNECT_CHANGE)){
        ports_dirty = 1;
        return;
    }
    write32(operational,offset,state & (PORT_WRITABLE | PORT_CHANGES));
    if(speed < 1 || speed > 3) return;
    Trb result;
    if(!command(ENABLE_SLOT,0,0,&result)) return;
    unsigned slot = result.control >> 24;
    if(slot == 0 || slot > slot_count) return;
    Device *dev = &devices[index];
    *dev = (Device){.memory = &dma->device[index],.port = port,.slot = slot,.speed = speed};
    memset(dev->memory,0,sizeof(*dev->memory));
    if(!attach(dev)){
        detach(dev);
        return;
    }
    arm_report(dev);
    serial__log("USB",dev->protocol == 1 ? "xHCI boot keyboard attached" : "xHCI boot mouse attached");
}

static void reconcile_ports(void){
    ports_dirty = 0;
    for(unsigned port = 1; port <= port_count; ++port){
        unsigned offset = root_port(port);
        uint32_t state = read32(operational,offset);
        if(state & PORT_CHANGES) write32(operational,offset,state & (PORT_WRITABLE | PORT_CHANGES));
        int connected = (state & PORT_CONNECTED) != 0;
        int changed = (state & PORT_CONNECT_CHANGE) != 0;
        if(changed || !connected) attempted_port[port] = 0;
        Device *existing = 0;
        for(unsigned index = 0; index < DEVICES; ++index){
            if(devices[index].slot && devices[index].port == port){ existing = &devices[index]; break; }
        }
        if(existing && (!existing->active || !connected || changed)){
            detach(existing);
            if(existing->slot) continue;
            existing = 0;
        }
        if(existing || !connected || attempted_port[port] || ((state >> 10) & 15) > 3) continue;
        for(unsigned index = 0; index < DEVICES; ++index){
            if(!devices[index].slot){ probe_port(port,index,state); break; }
        }
    }
}

int64_t NOVA_ABI nova_usb_init(void){
    for(int64_t i = 0, count = pci__get_count(); i < count; ++i){
        int64_t bus = pci__get_bus(i), dev = pci__get_dev(i), fn = pci__get_func(i);
        uint32_t class = (uint32_t)pci__read_32(bus,dev,fn,8);
        if(class >> 8 != 0x0c0330) continue;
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
            power_ports();
            reconcile_ports();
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

int64_t NOVA_ABI nova_usb_has_mouse(void){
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
    if(type == PORT_EVENT) ports_dirty = 1;
    if(type != TRANSFER_EVENT) return;
    unsigned slot = message->control >> 24, code = message->status >> 24;
    unsigned residue = message->status & 0xffffff;
    for(unsigned index = 0; index < DEVICES; ++index){
        Device *dev = &devices[index];
        if(!dev->active || dev->slot != slot || dev->transfer != message->parameter) continue;
        if((code != SUCCESS && code != SHORT_PACKET) || residue > dev->packet ||
           !(read32(operational,root_port(dev->port)) & PORT_CONNECTED)){
            release_input(dev);
            ports_dirty = 1;
            return;
        }
        const uint8_t *report = dev->memory->report;
        unsigned length = dev->packet - residue;
        if(dev->protocol == 1 && length >= 8) keyboard(dev,report);
        else if(dev->protocol == 2 && length >= 3){
            dev->buttons = report[0] & 7;
            mouse__inject_relative((int8_t)report[1],(int8_t)report[2],mouse_buttons(),
                                   length >= 4 ? -(int8_t)report[3] : 0);
        }
        arm_report(dev);
        return;
    }
}

int64_t NOVA_ABI nova_usb_poll(void){
    if(!port_count) return 0;
    Trb message;
    for(unsigned i = 0; i < RING_SIZE && event(&message); ++i) dispatch_event(&message);
    if(ports_dirty) reconcile_ports();
    return 0;
}
