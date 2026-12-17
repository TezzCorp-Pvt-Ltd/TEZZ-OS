/* Isolated kernel driver test. All device memory, time and PCI I/O are fake.
 * cc -std=c11 -O2 scratch/test_e1000.c -o build/test-e1000 && build/test-e1000
 */
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include "../drivers/e1000.c"

static uint32_t config[64], device[0x6000/4];
static _Alignas(4096) unsigned char dma[PAGES * 4096];
static int allocations, frozen, stuck, ticks;

int64_t ABI pci__get_count(void) { return 1; }
int64_t ABI pci__get_bus(int64_t i) { return i; }
int64_t ABI pci__get_dev(int64_t i) { return i; }
int64_t ABI pci__get_func(int64_t i) { return i; }
int64_t ABI pci__read_32(int64_t b, int64_t d, int64_t f, int64_t offset) {
    assert(!b && !d && !f && offset >= 0 && offset < 256);
    return config[offset/4];
}
int64_t ABI pci__write_32(int64_t b, int64_t d, int64_t f, int64_t offset, int64_t word) {
    assert(!b && !d && !f && (offset == 4 || offset == 0x44));
    config[offset/4] = (uint32_t)word;
    return 0;
}
int64_t ABI vmem__map_mmio(int64_t address, int64_t bytes) {
    assert(address == 0xe0000000 && bytes == sizeof(device));
    return (intptr_t)device;
}
int64_t ABI vmem__phys_to_virt(int64_t p) { return p; }
int64_t ABI pmem__alloc_n(int64_t n) {
    assert(n == PAGES && !allocations);
    allocations++;
    return (intptr_t)dma;
}
int64_t ABI pmem__free_n(int64_t p, int64_t n) {
    assert(n == PAGES && allocations == 1 && p == (intptr_t)dma);
    allocations--;
    return 0;
}
int64_t ABI pit__uptime_ms(void) {
    if (!stuck) device[CTRL/4] &= ~(1u << 26);
    assert(++ticks < 150000);
    return frozen ? 0 : ticks;
}
int64_t ABI serial__log(const char *name, const char *text) {
    assert(!strcmp(name,"Ethernet") && *text);
    return 0;
}

static void fixture(uint32_t id) {
    probe = (struct Probe){0};
    regs = NULL;
    allocations = frozen = stuck = ticks = 0;
    memset(config, 0, sizeof(config));
    memset(device, 0, sizeof(device));
    config[0] = id;
    config[4] = 0xe0000000;
    device[STATUS/4] = 2;
    device[RAL/4] = 0x12340052;
    device[RAH/4] = 0x80005678;
}

static int run_probe(void) {
    for (int i = 0; i < 500; ++i) {
        int before = ticks;
        int state = tezz_nic_step(1);
        assert(ticks-before <= 2); // no busy wait in any service turn
        if (state < 0 || state == 1) return state == 1;
        assert(!tezz_nic_present() && !tezz_nic_link_up() && !allocations);
    }
    assert(0 && "startup did not return");
    return 0;
}

static int usb_send(const uint8_t *p, unsigned n) { return n == 64 && p[0] == 42 ? 0 : -1; }
static int usb_recv(uint8_t *p, unsigned n) {
    if (n < 64) return 0;
    p[0] = 43;
    return 64;
}

int main(void) {
    const uint32_t i219 = 0x15D78086, em = 0x100E8086;
    fixture(i219);
    assert(tezz_nic_manual() && tezz_nic_did() == 0x15D7);
    assert(!tezz_nic_present() && !allocations && !ticks && !config[1]);
    TezzUsbEther usb = {{0x52,0x54,0x00,0x12,0x34,0x57}, 0x0525, 0xa4a2, usb_send, usb_recv};
    uint8_t buf[64] = {0};
    tezz_nic_tether(&usb);
    assert(tezz_nic_step(0) == 4 && !tezz_nic_step(0));
    assert(!tezz_nic_present() && !tezz_nic_link_up() && !tezz_nic_manual());
    assert(tezz_nic_step(1) == 1 && tezz_nic_present() && tezz_nic_link_up());
    assert(tezz_nic_vid() == usb.vendor && tezz_nic_did() == usb.product);
    tezz_nic_mac(buf);
    assert(!memcmp(buf,usb.mac,6));
    buf[0] = 42;
    assert(!tezz_nic_send(buf,64) && tezz_nic_recv(buf,64) == 64 && buf[0] == 43);
    tezz_nic_tether(NULL);
    TezzUsbEther wifi = {{2,1,2,3,4,5},0x8086,0x24fd,usb_send,usb_recv,0};
    tezz_nic_tether(&usb);
    tezz_nic_wifi(&wifi);
    assert(tezz_nic_step(1)==4 && tezz_nic_step(1)==1 && tezz_nic_did()==0x24fd);
    tezz_nic_wifi(NULL);
    assert(tezz_nic_step(1)==4 && tezz_nic_step(1)==1 && tezz_nic_did()==usb.product);
    tezz_nic_tether(NULL);
    /* Detaching from the phone must not implicitly probe the onboard PCH. */
    assert(tezz_nic_step(1) == 5 && !tezz_nic_present() && tezz_nic_manual());
    assert(!allocations && !ticks && !config[1] && !device[CTRL/4]);
    device[EXTCNF_CTRL/4] = 32;
    device[RXCTL/4] = 0x1234;
    assert(!run_probe() && !allocations && !tezz_nic_present());
    assert(!config[1] && device[RXCTL/4] == 0x1234 && !device[CTRL/4]);
    assert(device[EXTCNF_CTRL/4] == 32 && tezz_nic_did() == 0x15D7);

    fixture(i219);
    device[STATUS/4] = 0;
    for (unsigned i = 0; i < 750; ++i) {
        assert(tezz_nic_step(1) >= 2);
        assert(!allocations && !device[CTRL/4] && !(config[1] & 4));
    }
    assert(probe.phase == LINK && !device[EXTCNF_CTRL/4]);
    assert(tezz_nic_step(0) == 0 && !config[1]);
    device[STATUS/4] = 2;
    stuck = 1;
    for (int i = 0; probe.phase != RESET_WAIT; ++i) assert(i < 50 && tezz_nic_step(1) >= 2);
    int time_at_reset = ticks;
    for (int i = 1; i <= 20; ++i) {
        assert(tezz_nic_step(0) == 3);
        assert(probe.phase == RESET_WAIT && device[EXTCNF_CTRL/4] == 32);
        assert(!tezz_nic_link_up() && !tezz_nic_present() && ticks == time_at_reset+i);
    }
    stuck = 0;
    assert(tezz_nic_step(0) == 0 && !allocations && !config[1]);

    fixture(i219);
    device[STATUS/4] |= 0x80000;
    assert(!run_probe() && !allocations && probe.phase == FAILED);
    assert(!tezz_nic_step(0));
    device[STATUS/4] = 2;
    assert(run_probe());

    fixture(i219);
    frozen = 1;
    for (int i = 0; i < 60; ++i) assert(tezz_nic_step(1) >= 2);
    assert(probe.phase == SETTLE && !allocations && !tezz_nic_step(0));

    fixture(i219);
    stuck = 1;
    assert(!run_probe() && !allocations && ticks > 0);
    assert(!device[EXTCNF_CTRL/4] && !(device[TXCTL/4] & 2) && !config[1]);

    fixture(i219);
    device[STATUS/4] = UINT32_MAX;
    assert(!run_probe() && !allocations);
    fixture(i219);
    device[RAH/4] = 0;
    assert(!run_probe() && !allocations);
    fixture(i219);
    config[1] = 1u << 20;
    config[0x34/4] = 0x40;
    config[0x40/4] = 0x4002;  /* circular PCI capability list */
    assert(!run_probe() && !allocations);

    fixture(i219);
    config[1] = 1u << 20;
    config[0x34/4] = 0x40;
    config[0x40/4] = 1;
    config[0x44/4] = 0x8003;
    device[MTA/4+32] = 0xabcdef;
    assert(run_probe() && tezz_nic_link_up() && !config[0x44/4]);
    assert(!device[EXTCNF_CTRL/4] && device[MTA/4+32] == 0xabcdef);
    assert(device[MTA/4] == (1u << 4));
    assert(device[MTA/4+10] == (1u << 25)); /* 0x5678 >> 6 */
    device[STATUS/4] = UINT32_MAX;
    assert(!tezz_nic_link_up());

    fixture(em);
    assert(!tezz_nic_manual() && !allocations && !ticks);
    assert(run_probe() && tezz_nic_link_up());
    assert(device[MTA/4] == (1u << 16));
    assert(device[MTA/4+43] == (1u << 7)); /* 0x5678 >> 4 */
    unsigned char packet[64] = {0};
    assert(!tezz_nic_step(0) && !tezz_nic_present() && !tezz_nic_link_up());
    assert(!device[RXCTL/4] && !(device[TXCTL/4] & 2));
    assert(tezz_nic_send(packet, sizeof(packet)) < 0 && allocations == 1);
    assert(tezz_nic_step(1) == 1 && tezz_nic_present() && allocations == 1);
    assert(device[RXCTL/4] && (device[TXCTL/4] & 2));
    int64_t before_tx = tezz_nic_tx_frames();
    for (unsigned i = 0; i < COUNT; ++i) assert(!tezz_nic_send(packet, sizeof(packet)));
    assert(tezz_nic_send(packet, sizeof(packet)) < 0);
    assert(tezz_nic_tx_frames() == before_tx + COUNT);
    tezz_nic_tether(&usb);
    assert(tezz_nic_step(1) == 4 && tezz_nic_step(1) == 1);
    assert(!device[RXCTL/4] && !(device[TXCTL/4] & 2));
    tezz_nic_tether(NULL);
    assert(tezz_nic_step(1) == 4 && tezz_nic_step(1) == 1);
    assert(device[RXCTL/4] && (device[TXCTL/4] & 2) && allocations == 1);
    puts("Ethernet controller checks passed");
    return 0;
}
