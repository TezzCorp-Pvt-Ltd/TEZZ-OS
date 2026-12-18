/* Driver test with fake MMIO, DMA and time. Run on x86-64:
 * sed -n '/^.global tezz_usb_switch/,$p' boot/interrupts.s > build/switch.s
 * clang -std=c11 -O2 scratch/test_xhci.c build/switch.s boot/firmware.s -o build/test-xhci
 * build/test-xhci
 */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
extern void __attribute__((sysv_abi)) tezz_usb_switch(uintptr_t *, uintptr_t);
#include "../drivers/xhci.c"

static const TezzUsbEther *attached;
void tezz_nic_tether(const TezzUsbEther *adapter){ attached = adapter; }
static _Alignas(PAGE) uint8_t network_dma[TETHER_PAGES*PAGE];
static unsigned network_allocations;
static Dma mock;
static uint32_t mmio[1024], db[256], intr[16];
static int64_t now;
static unsigned clock_reads, moves, last_buttons;
int64_t TEZZ_ABI pit__uptime_ms(void){
    /* A busy wait with a frozen clock fails immediately. */
    assert(++clock_reads < 64);
    return now;
}
int64_t TEZZ_ABI pci__get_count(void){ return 0; }
int64_t TEZZ_ABI pci__get_bus(int64_t i){ return i; }
int64_t TEZZ_ABI pci__get_dev(int64_t i){ return i; }
int64_t TEZZ_ABI pci__get_func(int64_t i){ return i; }
int64_t TEZZ_ABI pci__read_32(int64_t a,int64_t b,int64_t c,int64_t d){ return 0; }
int64_t TEZZ_ABI pci__write_32(int64_t a,int64_t b,int64_t c,int64_t d,int64_t e){ return 0; }
int64_t TEZZ_ABI vmem__map_mmio(int64_t a,int64_t b){ return 0; }
int64_t TEZZ_ABI vmem__phys_to_virt(int64_t p){ return p; }
int64_t TEZZ_ABI pmem__alloc_n(int64_t n){
    if(n != TETHER_PAGES) return 0;
    assert(!network_allocations);
    ++network_allocations;
    return (uintptr_t)network_dma;
}
int64_t TEZZ_ABI pmem__free_n(int64_t p,int64_t n){
    assert(p == (int64_t)(uintptr_t)network_dma && n == TETHER_PAGES);
    assert(!attached && network_allocations == 1);
    --network_allocations;
    return 0;
}
int64_t TEZZ_ABI serial__log(const char *a,const char *b){ return 0; }
int64_t TEZZ_ABI keyboard__inject_scan(int64_t scan){ return 0; }
int64_t TEZZ_ABI mouse__inject_relative(int64_t x,int64_t y,int64_t buttons,int64_t wheel){
    moves++;
    last_buttons = (unsigned)buttons;
    return 0;
}

static void poll_at(int64_t ms){
    now = ms;
    clock_reads = 0;
    tezz_usb_poll();
}
static void report(int dx, int buttons){
    Device *mouse = devices + 1;
    mouse->memory->report[0] = buttons;
    mouse->memory->report[1] = dx;
    mock.events[event_index] = (Trb){mouse->transfer, SUCCESS << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | (mouse->slot << 24) | event_cycle};
}

static void test_media(void){
    Device *media = &devices[1];
    *media = (Device){.port=2,.slot=2,.memory=&mock.device[1]};
    uint8_t *config = media->memory->descriptor;
    const uint8_t mtp[] = {9,2,18,0,1,3,0,0x80,50,9,4,0,0,0,6,1,1,0};
    const uint8_t pipes[] = {9,2,32,0,1,3,0,0x80,50,9,4,0,0,2,6,1,1,0,
                              7,5,0x81,2,0,2,0,7,5,2,2,0,2,0};
    Device probe = {0};
    assert(media_pipes(&probe,pipes,sizeof pipes));
    assert(probe.endpoint==3 && probe.bulk_out_ep==4 && probe.packet==512);
    assert(!media_pipes(&probe,pipes,sizeof pipes-1));
    assert(!media_pipes(&probe,mtp,sizeof mtp));
    assert(media_configuration(mtp,sizeof(mtp),0));
    assert(!media_configuration(mtp,sizeof(mtp)-1,0));
    memcpy(config,mtp,sizeof(mtp));
    config[14] = 0xff;
    assert(!media_configuration(config,sizeof(mtp),0x9876));
    config[15] = 0x42;
    assert(media_configuration(config,sizeof(mtp),0x9876));
    config[15] = 0xff;
    config[16] = 0;
    device_ids[2] = 0x2717ff40;
    reset_ring(&media->command,media->memory->command);
    hid_only = 1;
    assert(!configure_media(media,sizeof(mtp)) && !media->command.index);
    hid_only = 0;
    /* A setup-stage STALL has no status event. Return its code immediately. */
    mock.events[event_index] = (Trb){physical(media->command.trbs),6u << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | event_cycle};
    assert(!configure_media(media,sizeof(mtp)) && probe_stage[2] == 13 && last_error[2] == 6);
    assert(!tezz_usb_info(18) && !media->parked);
    reset_ring(&media->command,media->memory->command);
    mock.events[event_index] = (Trb){physical(media->command.trbs+1),SUCCESS << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | event_cycle};
    assert(configure_media(media,sizeof(mtp)));
    assert(media->command.trbs[0].parameter == 0x030900);
    assert(media->parked && !media->active && probe_stage[2] == 12);
    assert(tezz_usb_info(18) == 1 && !tezz_usb_info(14));
    mmio[root_port(2)/4] = PORT_CONNECTED | PORT_ENABLED;
    ports_dirty = 1;
    poll_at(1600);
    assert(!hub_pending && media->parked);
    /* A gadget mode switch can disconnect and reconnect between polls. */
    mmio[root_port(2)/4] |= PORT_CONNECT_CHANGE;
    ports_dirty = 1;
    poll_at(1700);
    assert(pending.type == COMMAND_EVENT);
    mock.events[event_index] = (Trb){pending.parameter,SUCCESS << 24,
        (COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    poll_at(1701);
    assert(!media->slot && !attempted_port[2] && !tezz_usb_info(18));
}

static void test_abort(void){
    /* Retry a quarantined slot. Simulate a blocked command ring. */
    assert(devices[0].quarantined);
    mmio[root_port(1)/4] = PORT_CONNECT_CHANGE;
    mmio[root_port(2)/4] = 0;
    mmio[0x18/4] = 8;
    ports_dirty = 1;
    poll_at(1800);
    assert(pending.type == COMMAND_EVENT);
    uint64_t blocked = pending.parameter;
    poll_at(2400);
    assert(aborting.command == blocked && (mmio[0x18/4] & 4));
    /* Command Aborted alone cannot authorize DMA reuse. */
    mock.events[event_index] = (Trb){blocked,25u << 24,(COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    poll_at(2401);
    assert(devices[0].slot && !tezz_usb_info(19));
    mock.events[event_index] = (Trb){blocked+16,24u << 24,(COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    mmio[0x18/4] = 0;
    poll_at(2402);
    assert(devices[0].quarantined && !commands.index && tezz_usb_info(19) == 1);
    assert(!hub_pending && !aborting.command && devices[2].parked);
    tezz_usb_rescan();
    poll_at(2500);
    assert(pending.type == COMMAND_EVENT);
    mock.events[event_index] = (Trb){pending.parameter,11u << 24,
        (COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    poll_at(2501);
    assert(!devices[0].slot && devices[2].parked);
}

/* Accept only the expected sequence, including the default language,
   NTB16/no CRC, alternate data interface and packet filter requests. */
static void ncm_response(unsigned step, uint64_t setup, uint8_t *buf){
    static const uint16_t expected[][4] = {
        {0x0680,0x300,0,4}, {0x0680,0x304,0x409,26}, {0x80a1,0,0,28},
        {0x8421,0,0,0}, {0x8a21,0,0,0}, {0x8621,0,0,4},
        {0x0b01,1,1,0}, {0x4321,14,0,0}
    };
    assert(step < sizeof(expected)/sizeof(expected[0]));
    for(unsigned i=0;i<4;++i) assert(((setup >> (16*i)) & 65535) == expected[step][i]);
    if(!step){
        memcpy(buf,"\x04\x03\x09\x04",4);
    }else if(step == 1){
        buf[0] = 26;
        buf[1] = 3;
        for(unsigned i=0;i<12;++i) buf[2+i*2] = "0200000000aB"[i];
    }else if(step == 2){
        /* Gadget advertises 16 KiB buffers, both NTB formats and 4-byte alignment. */
        static const uint8_t params[] = {28,0,3,0,0,64,0,0,4,0,0,0,4,0,0,0,
                                         0,64,0,0,4,0,0,0,4,0,8,0};
        memcpy(buf,params,sizeof(params));
    }else if(step == 5) assert(rndis_get(buf) == PAGE);
}

/* Drive the actual cooperative port worker through Android USB identities.
   A synthetic gadget returns descriptors and RNDIS or NCM replies. */
enum { NEW_FUNCTION, RESCAN, DISABLED_PORT, REVERT_DURING_INIT };
static void enumerate_phone_configs(unsigned mode, unsigned multiple, unsigned scenario){
    const uint8_t desc[] = {18,1,0,2,0,0,0,64,0x17,0x27,0x40,0xff,0,1,1,2,3,1};
    const uint8_t media[] = {9,2,18,0,1,3,0,0x80,50,9,4,0,0,0,6,1,1,0};
    const uint8_t net[] = {9,2,48,0,2,4,0,0x80,50,9,4,0,0,1,0xe0,1,3,0,7,5,0x83,3,8,0,9,
                           9,4,1,0,2,10,0,0,0,7,5,0x81,2,0,2,0,7,5,2,2,0,2,0};
    const uint8_t ncm[] = {9,2,81,0,2,5,0,0x80,50,9,4,0,0,1,2,13,0,0,
        5,0x24,6,0,1,13,0x24,15,4,0,0,0,0,0xea,5,0,0,0,
        6,0x24,26,0,1,17,7,5,0x83,3,16,0,8,
        9,4,1,0,0,10,0,1,0,9,4,1,1,2,10,0,1,0,7,5,0x81,2,0,2,0,7,5,2,2,0,2,0};
    const uint8_t *config = mode == NCM ? ncm : mode == RNDIS ? net : media;
    unsigned size = mode == NCM ? sizeof(ncm) : mode == RNDIS ? sizeof(net) : sizeof(media);
    assert(size == word(config+2));
    uint32_t connected = PORT_CONNECTED | PORT_ENABLED | (3 << 10);
    uint32_t *port = &mmio[root_port(2)/4];
    *port = scenario == DISABLED_PORT ? connected & ~PORT_ENABLED :
            scenario == RESCAN ? connected : connected | PORT_CONNECT_CHANGE;
    if(scenario == RESCAN) assert(tezz_usb_rescan());
    ports_dirty = 1;
    unsigned configured = 0, request = 0, id = 0, notifications = 0;
    for(int elapsed=0; elapsed < 500; ++elapsed){
        poll_at(now+1);
        /* Keep CSC latched until the worker acknowledges PORTSC. */
        if(!(*port & PORT_CONNECTED)) *port = connected;
        if(pending.type == COMMAND_EVENT){
            mock.events[event_index] = (Trb){pending.parameter,SUCCESS << 24,
                (COMMAND_EVENT << TYPE_SHIFT) | (2u<<24) | event_cycle};
        }else if(pending.type == TRANSFER_EVENT){
            assert(ep0.status && pending.parameter == ep0.status);
            uint64_t setup = ((Trb *)(uintptr_t)ep0.setup)->parameter;
            unsigned code = setup & 65535, length = setup >> 48, value = setup >> 16 & 65535;
            uint8_t *buf = mock.device[0].descriptor;
            if(mode == NCM && configured){
                ncm_response(request++,setup,buf);
            }else if(code == 0x680){
                if(value == 0x100){
                    assert(length <= sizeof(desc));
                    memcpy(buf,desc,length);
                    if(length == 18 && multiple) buf[17] = 2;
                }else if(multiple && value == 0x200){
                    assert(length <= sizeof(media));
                    memcpy(buf,media,length);
                }else{
                    assert(value == 0x200 + multiple && length <= size);
                    memcpy(buf,config,length);
                }
            }else if(code == 0x900){
                assert(!configured && value == config[5]);
                configured = value;
            }else if(code == 0x21){
                assert(mode == RNDIS && configured == 4);
                request = rndis_get(buf);
                id = rndis_get(buf+8);
                if(scenario == REVERT_DURING_INIT){
                    assert(request == 2);
                    *port = connected | PORT_CONNECT_CHANGE;
                    continue; /* phone disappears before the control completion */
                }
                if(request == 4 && id == 2){
                    assert(length == 76 && rndis_get(buf+12) == 0x01010101);
                    assert(rndis_get(buf+16) == 48 && rndis_get(buf+20) == 20);
                }else if(request == 4){
                    assert(id == 3 && length == 28 && rndis_get(buf+12) == 0x01010102);
                    assert(!rndis_get(buf+16) && !rndis_get(buf+20));
                }
                if(multiple){
                    /* Report RESPONSE_AVAILABLE after the SEND completion. */
                    assert(devices[0].notify_ep == 7 && devices[0].notify_transfer);
                    unsigned next = event_index+1;
                    mock.events[next%RING_SIZE] = (Trb){devices[0].notify_transfer,SUCCESS<<24,
                        (TRANSFER_EVENT<<TYPE_SHIFT) | (2u<<24) | (7u<<16) | (event_cycle ^ (next/RING_SIZE))};
                    ++notifications;
                }
            }else{
                assert(code == 0x1a1 && request);
                if(multiple) assert(!devices[0].notify_transfer);
                rndis_put(buf,request|0x80000000u);
                rndis_put(buf+4,52);
                rndis_put(buf+8,id);
                if(request == 2) rndis_put(buf+36,PAGE);
                else if(request == 4 && multiple && id == 2){
                    rndis_put(buf+12,0xc00000bbu); /* permanent address unsupported */
                }else if(request == 4){
                    rndis_put(buf+16,6);
                    rndis_put(buf+20,16);
                    buf[24] = 2;
                    buf[29] = 1;
                }else assert(request == 5 && id == (multiple ? 4u : 3u));
            }
            mock.events[event_index] = (Trb){pending.parameter,SUCCESS << 24,
                (TRANSFER_EVENT << TYPE_SHIFT) | (2u << 24) | event_cycle};
        }
        if(configured && !hub_pending) break;
    }
    assert(configured && devices[2].parked && !hub_pending);
    if(scenario == REVERT_DURING_INIT){
        assert(!phone && !attached && !network_allocations && !devices[0].slot);
        assert(tezz_usb_info(24) == 1 && tezz_usb_info(25) == UINT32_MAX &&
               tezz_usb_info(26) == 15 && tezz_usb_info(27) == 254);
        return;
    }
    assert(tezz_usb_info(1282) == (multiple || mode == MEDIA_DEVICE ? 0x060101 :
                                   mode == NCM ? 0x020d00 : 0xe00103));
    if(mode == MEDIA_DEVICE){
        assert(tezz_usb_info(18) == 1 && !attached && probe_stage[2] == 12);
        assert(!network_allocations);
    }else{
        assert(!tezz_usb_info(18) && tezz_usb_info(14) && probe_stage[2] == 8);
        assert(attached && attached->vendor == 0x2717 && attached->mac[0] == 2);
        assert(phone->transfer && phone->port == 2);
        assert(phone->protocol == mode && network_allocations == 1);
        assert(attached->ncm == (mode == NCM) && tezz_usb_info(20) == (mode == NCM));
        if(mode == NCM) assert(request == 8 && attached->mac[5] == 0xab);
        if(mode == RNDIS){
            assert(notifications == (multiple ? 4u : 0u));
            assert(tezz_usb_info(1538) == 5 && tezz_usb_info(1794) == 0);
            assert(tezz_usb_info(21) == 2 && tezz_usb_info(22) == 0x2717ff40 &&
                   tezz_usb_info(23) == 1 && tezz_usb_info(24) == 5 &&
                   !tezz_usb_info(25) && tezz_usb_info(26) == 8 && !tezz_usb_info(27));
        }
    }
}

static void enumerate_phone(unsigned mode){
    enumerate_phone_configs(mode,0,NEW_FUNCTION);
}

static void test_ncm(void){
    /* A second interface on another port must stay live throughout the
       mode switch, DMA transfers and Disable Slot on phone disconnect. */
    Device *mouse = &devices[1];
    *mouse = (Device){.port=1,.slot=1,.active=1,.protocol=2,.packet=4,
                      .memory=&mock.device[1],.endpoint=3};
    mmio[root_port(1)/4] = PORT_CONNECTED | PORT_ENABLED;
    reset_ring(&mouse->interrupt,mouse->memory->interrupt);
    arm_report(mouse);
    uint64_t held = mouse->transfer;
    enumerate_phone(MEDIA_DEVICE);
    enumerate_phone(NCM);
    assert(mouse->active && mouse->transfer == held);

    /* Inject a hand-built NTB16 into the posted DMA page. A short packet
       must rearm IN and leave an independent copy in the receive queue. */
    const uint8_t header[] = {'N','C','M','H',12,0,42,0,90,0,12,0,
                              'N','C','M','0',16,0,0,0,30,0,60,0,0,0,0,0,0,0};
    uint8_t frame[60] = {2,0,0,0,0,0xab,2,0,0,0,0,7,8,0};
    for(unsigned i=14;i<sizeof(frame);++i) frame[i] = i;
    Trb *rx = (Trb *)(uintptr_t)phone->transfer;
    assert(rx->parameter == (uintptr_t)network_dma && rx->status == PAGE);
    memcpy(network_dma,header,sizeof(header));
    memcpy(network_dma+sizeof(header),frame,sizeof(frame));
    mock.events[event_index] = (Trb){phone->transfer,(SHORT_PACKET << 24) | (PAGE-90),
        (TRANSFER_EVENT << TYPE_SHIFT) | (2u<<24) | (3u<<16) | event_cycle};
    poll_at(now+1);
    assert(phone->transfer != (uintptr_t)rx && db[2] == 3 && tezz_usb_info(15) == 1);
    memset(network_dma,0,PAGE);
    uint8_t copy[60];
    assert(attached->recv(copy,sizeof(copy)) == 60 && !memcmp(copy,frame,60));
    assert(attached->recv(copy,sizeof(copy)) == 0);

    assert(!attached->send(frame,sizeof(frame)));
    Trb *tx = (Trb *)(uintptr_t)phone->net_tx[0];
    assert(tx && tx->parameter == (uintptr_t)network_dma+PAGE && tx->status == 90);
    assert(db[2] == 4 && tezz_usb_info(16) == 1 && !tezz_usb_info(17));
    uint8_t *out = network_dma+PAGE;
    assert(!memcmp(out,header,6) && !word(out+6) && !memcmp(out+8,header+8,sizeof(header)-8));
    assert(!memcmp(out+sizeof(header),frame,sizeof(frame)));
    mock.events[event_index] = (Trb){phone->net_tx[0],SUCCESS << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | (2u<<24) | (4u<<16) | event_cycle};
    poll_at(now+1);
    assert(!phone->net_tx[0]);

    /* Keep an OUT transfer in flight. Unpublish the NIC immediately but
       don't release its DMA pages before Disable Slot completes. */
    assert(!attached->send(frame,sizeof(frame)) && phone->net_tx[0]);
    mmio[root_port(2)/4] = PORT_CONNECT_CHANGE;
    ports_dirty = 1;
    poll_at(now+30);
    assert(!attached && !phone && network_allocations && pending.type == COMMAND_EVENT);
    assert((((Trb *)(uintptr_t)pending.parameter)->control >> TYPE_SHIFT & 63) == DISABLE_SLOT);
    report(2,0);
    poll_at(now+1);
    assert(mouse->active && mouse->reports == 1 && mouse->transfer != held);
    mock.events[event_index] = (Trb){pending.parameter,SUCCESS << 24,
        (COMMAND_EVENT << TYPE_SHIFT) | (2u<<24) | event_cycle};
    poll_at(now+1);
    assert(!network_allocations && !devices[0].slot && !tezz_usb_info(14) && !tezz_usb_info(20));
    assert(tezz_usb_info(23) == 2 && tezz_usb_info(26) == 8);
    assert(devices[2].parked && mouse->active && mouse->transfer);
}
int main(void){
    dma = &mock;
    dma_base = (uintptr_t)&mock;
    doorbells = (uint8_t *)db;
    operational = (uint8_t *)mmio;
    interrupter = (uint8_t *)intr;
    reset_ring(&commands,mock.commands);
    event_cycle = 1;
    slot_count = port_count = 3;
    devices[0] = (Device){.port=1,.slot=1,.active=1,.protocol=0x50};
    devices[1] = (Device){.port=2,.slot=2,.active=1,.protocol=2,.packet=4,
                          .memory=&mock.device[1],.endpoint=3};
    reset_ring(&devices[1].interrupt,mock.device[1].interrupt);
    arm_report(devices+1);
    mmio[root_port(2)/4] = PORT_CONNECTED | PORT_ENABLED;
    msc_active_dev = 0;
    tezz_usb_finish_boot(1);
    assert(devices[0].active && !commands.index);
    /* Simulate a disconnected stick whose Disable Slot never completes. */
    poll_at(0);
    assert(hub_pending && pending.type == COMMAND_EVENT && commands.index == 1);
    for(int t = 1; t <= 600; ++t){
        report(3,0);
        poll_at(t);
        assert(moves == (unsigned)t);
    }
    assert(timeouts == 1 && devices[0].quarantined && !hub_pending);
    assert(msc_active_dev < 0);
    report(0,0);
    poll_at(601);
    assert(moves == 600 && ignored_reports == 1);
    report(0,1);
    poll_at(602);
    assert(moves == 601 && last_buttons == 1);
    /* Port 3 never finishes reset. Keep delivering reports on port 2. */
    mmio[root_port(3)/4] = PORT_CONNECTED | (2 << 10);
    for(int t = 1000; t <= 1250; ++t){
        report(1,0);
        poll_at(t);
    }
    assert(moves == 852 && !last_buttons && timeouts == 2);
    assert(commands.index == 1 && !hub_pending);
    /* A burst must leave room for keyboard input on the same poll. */
    unsigned old = event_index;
    for(unsigned j = 0; j < 32; ++j){
        unsigned index = old+j;
        mock.events[index%RING_SIZE] = (Trb){0,0,(PORT_EVENT << TYPE_SHIFT) |
                                                 (event_cycle ^ (index/RING_SIZE))};
    }
    poll_at(1260);
    assert(port_events == 16);
    poll_at(1261);
    assert(port_events == 32 && commands.index == 1);
    /* A foreground disk operation can encounter the worker's reply first. */
    mmio[root_port(2)/4] = 0;
    poll_at(1270);
    assert(hub_pending && pending.type == COMMAND_EVENT);
    mock.events[event_index] = (Trb){pending.parameter, SUCCESS << 24,
        (COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    unsigned next = event_index + 1;
    mock.events[next%RING_SIZE] = (Trb){0x1234, SUCCESS << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | (event_cycle ^ (next/RING_SIZE))};
    assert(completion_ms(TRANSFER_EVENT,0x1234,0,2000) == SUCCESS);
    assert(pending.ready);
    poll_at(1271);
    assert(!hub_pending && !devices[1].slot && timeouts == 2);

    /* The boot stick stays connected and addressed on port 3. The mouse
       starts polling only after the stick has dropped its bulk endpoints. */
    Device *disk = &devices[2], *mouse = &devices[1];
    *disk = (Device){.port=3,.slot=3,.protocol=0x50,.memory=&mock.device[2],.active=1};
    *mouse = (Device){.port=2,.slot=2,.protocol=2,.endpoint=3,.packet=4,
                      .memory=&mock.device[1],.active=1};
    reset_ring(&disk->command,disk->memory->command);
    reset_ring(&mouse->interrupt,mouse->memory->interrupt);
    mmio[root_port(2)/4] = mmio[root_port(3)/4] = PORT_CONNECTED | PORT_ENABLED;
    attempted_port[2] = mouse_port[2] = 1;
    msc_active_dev = 2;
    boot_scan = 1;
    unsigned cmd = commands.index;
    mock.events[event_index] = (Trb){physical(&mock.commands[cmd]),SUCCESS << 24,
                                      (COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    next = event_index + 1;
    mock.events[next%RING_SIZE] = (Trb){physical(&disk->memory->command[1]),SUCCESS << 24,
        (TRANSFER_EVENT << TYPE_SHIFT) | (event_cycle ^ (next/RING_SIZE))};
    tezz_usb_finish_boot(0);
    assert((mock.commands[cmd].control & (1u << 9)) && (mock.commands[cmd].control >> 24) == 3);
    assert(disk->parked && !disk->active && disk->slot == 3 && msc_active_dev == -1);
    assert(mouse->transfer && !boot_scan);
    report(1,0);
    poll_at(1400);
    assert(mouse->reports == 1 && tezz_usb_info(1026) == 1);
    /* A transaction error with no disconnect must trigger a bounded retry. */
    report(0,0);
    mock.events[event_index].status = 4u << 24;
    poll_at(1430);
    assert(pending.type == COMMAND_EVENT && !mouse->active && last_error[2] == 4);
    mock.events[event_index] = (Trb){pending.parameter,SUCCESS << 24,
                                      (COMMAND_EVENT << TYPE_SHIFT) | event_cycle};
    poll_at(1431);
    assert(!mouse->slot && !attempted_port[2] && recoveries[2] == 1);
    assert(disk->parked && disk->slot == 3 && probe_stage[3] == 10);
    assert(settle_until[2] > now && !hub_pending);
    test_media();
    test_abort();
    entry_size = 8;
    enumerate_phone(MEDIA_DEVICE);
    enumerate_phone_configs(RNDIS,0,REVERT_DURING_INIT);
    enumerate_phone_configs(MEDIA_DEVICE,1,NEW_FUNCTION);
    assert(tezz_usb_info(27) == 254 && !tezz_usb_info(1538));
    enumerate_phone_configs(RNDIS,1,RESCAN);
    enumerate_phone(MEDIA_DEVICE);
    assert(tezz_usb_info(24) == 5 && !tezz_usb_info(1538));
    enumerate_phone_configs(RNDIS,0,DISABLED_PORT);
    test_ncm();
    /* Replies can arrive on either pipe while a control OUT is pending. */
    Device *bt=&devices[10];
    *bt=(Device){.port=7,.slot=10,.memory=&mock.device[10],.protocol=HCI_USB,
        .av={.ep=3,.rx=5,.packet=16,.rx_size=64}};
    reset_ring(&bt->interrupt,bt->memory->interrupt);
    reset_ring(&bt->notify,bt->memory->notify);
    Hci h={.d=bt,.dual=1};
    clock_reads=event_index=0;
    event_cycle=1;
    memset(mock.events,0,sizeof mock.events);
    hci_arm(&h,0);
    hci_arm(&h,1);
    const uint8_t v[]={14,13,1,5,252,0,55,12,0,6,0,0,0,0,0};
    memcpy(bt->memory->av_pages[1],v,sizeof v);
    mock.events[0]=(Trb){bt->hci_rx[1].trb,(SHORT_PACKET<<24)|(64-sizeof v),
                        (10u<<24)|(TRANSFER_EVENT<<TYPE_SHIFT)|1};
    assert(!hci_wait(&h,0xfc05,100) && h.n==15 && h.response[9]==6);
    assert(hci_decode(&h,v,sizeof v,0x1001)==0);
    const uint8_t reject[]={14,4,1,3,12,1};
    assert(hci_decode(&h,reject,sizeof reject,0xc03)==-2 && av_diag[0].status==1);
    const uint8_t secure[]={255,5,6,0,9,252,0};
    const uint8_t started[]={255,7,2,0,1,0,0,0,0};
    assert(!hci_decode(&h,secure,7,WAIT_SECURE) && h.secure);
    assert(!hci_decode(&h,started,9,WAIT_BOOT) && h.booted);
    Device *cam=&devices[11];
    *cam=(Device){.port=5,.slot=11,.memory=&mock.device[11],.protocol=UVC_USB,
                  .av={.ep=3,.packet=1024,.burst=2}};
    reset_ring(&cam->interrupt,cam->memory->interrupt);
    uint8_t jpg[8];
    for(unsigned j=0;j<2;j++){
        uint8_t payload[]={2,2*j,255,216+j};
        memcpy(cam->memory->av_pages[j],payload,4);
        mock.events[1+j]=(Trb){physical(cam->memory->interrupt+j),(SHORT_PACKET<<24)|3068,
                               (11u<<24)|(TRANSFER_EVENT<<TYPE_SHIFT)|1};
    }
    assert(capture(cam,jpg,sizeof jpg)==4 && jpg[1]==216 && jpg[3]==217);
    assert(cam->interrupt.index==13 && cam->memory->interrupt[0].status==3072);
    assert(((cam->memory->interrupt[0].control>>16)&15)==2);
    puts("PASS HCI dual transport, rejection, secure boot events and high bandwidth MJPEG queue");
    puts("PASS: bounded waits, interleaved IO, parked storage, mouse recovery, Android media/RNDIS/NCM, NCM RX/TX and detach, slot recovery");
    return 0;
}
