/* Driver test with fake MMIO, DMA and time. Run on x86-64:
 * sed -n '/^.global tezz_usb_switch/,$p' boot/interrupts.s > build/switch.s
 * clang -std=c11 -O2 scratch/test_xhci.c build/switch.s -o build/test-xhci
 * build/test-xhci
 */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include <string.h>
extern void __attribute__((sysv_abi)) tezz_usb_switch(uintptr_t *, uintptr_t);
#include "../drivers/xhci.c"

void tezz_nic_tether(const TezzUsbEther *adapter){ assert(!adapter); }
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
int64_t TEZZ_ABI pmem__alloc_n(int64_t n){ return 0; }
int64_t TEZZ_ABI pmem__free_n(int64_t p,int64_t n){ return 0; }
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
        (TRANSFER_EVENT << TYPE_SHIFT) | (2u << 24) | event_cycle};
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
    puts("PASS: bounded waits, interleaved IO, parked boot storage, mouse recovery without disconnect");
    return 0;
}
