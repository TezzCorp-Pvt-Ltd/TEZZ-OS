/* Intel 82540EM (QEMU) and Intel I219-LM/V (e1000e PCH) L2 NIC driver.
 * Single-threaded polling from the kernel/desktop loop. */
#include <stddef.h>
#include <stdint.h>
#include "usb_ether.h"

#define ABI __attribute__((ms_abi))

extern int64_t ABI pci__get_count(void), ABI pci__get_bus(int64_t), ABI pci__get_dev(int64_t), ABI pci__get_func(int64_t);
extern int64_t ABI pci__read_32(int64_t, int64_t, int64_t, int64_t);
extern int64_t ABI pci__write_32(int64_t, int64_t, int64_t, int64_t, int64_t);
extern int64_t ABI pmem__alloc_n(int64_t), ABI pmem__free_n(int64_t, int64_t);
extern int64_t ABI vmem__phys_to_virt(int64_t), ABI vmem__map_mmio(int64_t, int64_t);
extern int64_t ABI pit__uptime_ms(void), ABI serial__log(const char *, const char *);
extern void *memcpy(void *, const void *, size_t), *memset(void *, int, size_t);

enum {
    COUNT = 16, BUFFER = 2048, PAGES = 17,
    CTRL = 0x0000, STATUS = 0x0008, CTRL_EXT = 0x0018, MDIC = 0x0020,
    IMC = 0x00D8, RXCTL = 0x0100, TXCTL = 0x0400, TIPG = 0x0410,
    EXTCNF_CTRL = 0x0F00,
    RXBASE = 0x2800, RXDCTL = 0x2828,
    TXBASE = 0x3800, TXDCTL = 0x3828,
    RXCSUM = 0x5000, RFCTL = 0x5008, MTA = 0x5200,
    RAL = 0x5400, RAH = 0x5404, FEXTNVM11 = 0x5BBC
};

typedef struct {
    uint64_t addr;
    uint16_t length;
    uint8_t off, cmd, status, errors;
    uint16_t special;
} Desc;
_Static_assert(sizeof(Desc) == 16, "e1000 descriptor");

static volatile uint32_t *regs;
static volatile Desc *rx, *tx;
static uint8_t *buffers, nic_mac[6];
static unsigned rx_head, tx_tail;
static uint16_t nic_vid, nic_did;
static const char *nic_label = "None";
/* Both external links provide Ethernet frames. Keep the USB pointer
 * current while an explicitly joined Wi-Fi station owns the stack. */
static const TezzUsbEther *tether, *usb_link, *wifi_link;
static int tether_changed, tether_enabled;

static void select_link(void) {
    const TezzUsbEther *next = wifi_link ? wifi_link : usb_link;
    if (next == tether) return;
    tether = next;
    tether_enabled = 0;
    tether_changed = 1;
}

void tezz_nic_tether(const TezzUsbEther *adapter) {
    usb_link = adapter;
    select_link();
}

void tezz_nic_wifi(const TezzUsbEther *adapter) {
    wifi_link = adapter;
    select_link();
}

#define REG(offset) regs[(offset) / 4]

static int match_device(uint32_t id, int *is_i219, const char **label) {
    if (id == 0x100E8086u) { *is_i219 = 0; *label = "Intel 82540EM Ethernet"; return 1; }
    if (id == 0x15D78086u) { *is_i219 = 1; *label = "Intel I219-LM Ethernet"; return 1; }
    if (id == 0x15B78086u) { *is_i219 = 1; *label = "Intel I219-LM (2) Ethernet"; return 1; }
    if (id == 0x15B88086u) { *is_i219 = 1; *label = "Intel I219-V (2) Ethernet"; return 1; }
    if (id == 0x15D88086u) { *is_i219 = 1; *label = "Intel I219-V (5) Ethernet"; return 1; }
    if (id == 0x156F8086u) { *is_i219 = 1; *label = "Intel I219-LM Ethernet"; return 1; }
    if (id == 0x15708086u) { *is_i219 = 1; *label = "Intel I219-V Ethernet"; return 1; }
    if (id == 0x15E38086u) { *is_i219 = 1; *label = "Intel I219-LM Ethernet"; return 1; }
    return 0;
}

/* RCTL.MO=0 selects the upper bits of the last two octets. PCH has
 * 1024 hash bits rather than the 4096 on 82540EM. Leave MPE disabled. */
static void setup_multicast(int pch) {
    unsigned words = pch ? 32u : 128u;
    unsigned shift = pch ? 6u : 4u;
    unsigned all_nodes = 0x0100u >> shift;  /* 33:33:00:00:00:01 */
    unsigned solicited = ((nic_mac[5] << 8) | nic_mac[4]) >> shift;
    while (words) {
        unsigned i = --words;
        uint32_t bits = 0;
        if (i == all_nodes / 32) bits |= 1u << (all_nodes % 32);
        if (i == solicited / 32) bits |= 1u << (solicited % 32);
        REG(MTA + i * 4) = bits;
    }
}

static int acquire_swflag(void) {
    uint32_t v = REG(EXTCNF_CTRL);
    if (v & 32u) return 0;
    REG(EXTCNF_CTRL) = v | 32u;
    v = REG(EXTCNF_CTRL);
    return v != UINT32_MAX && (v & 32u);
}

static void release_swflag(void) {
    uint32_t v = REG(EXTCNF_CTRL);
    if (v != UINT32_MAX && (v & (1u << 5))) REG(EXTCNF_CTRL) = v & ~(1u << 5);
}

static int ensure_pci_d0(int b, int d, int f) {
    uint32_t st = (uint32_t)pci__read_32(b, d, f, 4);
    if (st == UINT32_MAX) return 0;
    if (!((st >> 16) & (1u << 4))) return 1;
    unsigned cap = (unsigned)pci__read_32(b, d, f, 0x34) & 0xFCu;
    for (unsigned guard = 0; cap >= 0x40u && cap < 0xFCu && guard < 16; ++guard) {
        uint32_t hdr = (uint32_t)pci__read_32(b, d, f, cap);
        if (hdr == UINT32_MAX) return 0;
        if ((hdr & 0xFFu) == 0x01u) {
            uint32_t pmcsr = (uint32_t)pci__read_32(b, d, f, cap + 4);
            if (pmcsr == UINT32_MAX) return 0;
            if ((pmcsr & 3u) != 0) {
                /* PME_Status is write-one-to-clear. Preserve pending events. */
                pci__write_32(b, d, f, cap + 4, pmcsr & ~0x8003u);
                return (int)cap + 4;
            }
            return 1;
        }
        cap = (hdr >> 8) & 0xFCu;
    }
    return cap == 0;
}

/* Inventory only. PCH LAN reset and DMA must wait for an explicit Connect. */
int64_t tezz_nic_manual(void) {
    if (tether) return 0;
    if (regs) return 0;
    for (int i = 0; i < pci__get_count(); ++i) {
        uint32_t id = (uint32_t)pci__read_32(pci__get_bus(i), pci__get_dev(i), pci__get_func(i), 0);
        int pch = 0;
        const char *label;
        if (!match_device(id, &pch, &label)) continue;
        nic_vid = (uint16_t)id;
        nic_did = (uint16_t)(id >> 16);
        nic_label = label;
        return pch;
    }
    return 0;
}

// Early startup runs cooperatively. Only READY publishes the rings to the stack.
// The desktop calls once per turn, including while a cancelled reset settles.
enum Phase { IDLE, POWER, MAP, LINK, OWN, DRAIN, SETTLE, RESET_WAIT, CONFIGURE, READY, FAILED };
static struct Probe {
    enum Phase phase;
    int b, d, f, pch, power, owned, changed, paused;
    uint32_t rxctl, txctl;
    const char *label;
    uint64_t bar, due, deadline, last;
    uint32_t saved_ral, saved_rah;
    uint16_t command;
    unsigned stagnant;
} probe;
static uint64_t cached_bar;
static volatile uint32_t *cached_window;

static int next(enum Phase phase, const char *text) {
    probe.phase = phase;
    nic_label = text;
    serial__log("Ethernet", text);
    return phase == FAILED ? -1 : phase == LINK ? 2 : 3;
}

static int stop_probe(const char *why) {
    if (probe.owned) {
        if (probe.phase == DRAIN || probe.phase == SETTLE)
            REG(CTRL) &= ~4u;
        release_swflag();
    }
    if (probe.changed)
        pci__write_32(probe.b, probe.d, probe.f, 4, probe.command);
    regs = NULL;
    probe = (struct Probe){0};
    if (why) return next(FAILED, why);
    nic_label = "Ethernet off";
    return 0;
}

static int begin_probe(void) {
    for (int i = 0; i < pci__get_count(); ++i) {
        int b = pci__get_bus(i), d = pci__get_dev(i), f = pci__get_func(i);
        uint32_t id = pci__read_32(b,d,f,0);
        if (!match_device(id, &probe.pch, &probe.label)) continue;
        probe.b = b;
        probe.d = d;
        probe.f = f;
        nic_vid = (uint16_t)id;
        nic_did = id >> 16;
        uint32_t bar = pci__read_32(b,d,f,16);
        if ((bar & 7u) != 0 && (bar & 7u) != 4u)
            return stop_probe("Invalid Ethernet memory BAR");
        probe.bar = bar & ~15u;
        if (bar & 4u) probe.bar |= (uint64_t)(uint32_t)pci__read_32(b,d,f,20) << 32;
        if (!probe.bar || (probe.bar & 4095) || probe.bar > (1ULL << 52) - 0x6000)
            return stop_probe("Ethernet BAR unavailable");
        int power = ensure_pci_d0(b,d,f);
        if (!power) return stop_probe("Ethernet power unavailable");
        if (power > 1) {
            probe.power = power;
            probe.due = pit__uptime_ms() + 11;
            return next(POWER, "Waking Ethernet");
        }
        return next(MAP, "Mapping Ethernet");
    }
    return stop_probe("No supported Ethernet device");
}

static int configure_rings(void);
int tezz_nic_start(void) { return tether ? tether_enabled : probe.phase == READY && !probe.paused; }

static int64_t intel_step(int64_t want) {
    if (probe.phase == READY) {
        // Keep the DMA allocation pinned across disconnect. Never recycle
        // buffers that the controller can still address.
        if ((!want) != probe.paused) {
            if (want) {
                REG(TXCTL) = probe.txctl;
                REG(RXCTL) = probe.rxctl;
            } else {
                REG(RXCTL) = 0;
                REG(TXCTL) = 8;
            }
            (void)REG(STATUS);
            probe.paused = !want;
        }
        return want ? 1 : 0;
    }
    if (!want && probe.phase == IDLE) return 0;
    if (probe.phase == FAILED) return want ? -1 : stop_probe(NULL);
    if (probe.phase == IDLE) return begin_probe();

    uint64_t now = pit__uptime_ms();
    int b = probe.b, d = probe.d, f = probe.f;
    // Never touch device registers during the post-reset quiet period.
    // A stopped clock leaves the device quarantined, even on cancellation.
    if (probe.phase == RESET_WAIT && now < probe.due) return 3;
    if (!want && probe.phase != RESET_WAIT) return stop_probe(NULL);
    if (now != probe.last) probe.stagnant = 0;
    probe.last = now;
    if (++probe.stagnant > 100000 && probe.phase != LINK)
        return stop_probe("Ethernet clock stopped");
    if (now < probe.due) return 3;
    switch (probe.phase) {
    case POWER:
        if (pci__read_32(b,d,f,probe.power) & 3)
            return stop_probe("Ethernet failed to wake");
        return next(MAP, "Mapping Ethernet");
    case MAP: {
        if (!cached_window || cached_bar != probe.bar) {
            cached_window = (void *)(uintptr_t)vmem__map_mmio(probe.bar, 0x6000);
            cached_bar = probe.bar;
        }
        if (!cached_window) return stop_probe("Ethernet MMIO mapping failed");
        probe.command = pci__read_32(b,d,f,4);
        if (probe.command == UINT16_MAX) return stop_probe("PCI device unavailable");
        // Only enable memory decoding. Do not start DMA before rings are ready.
        if (!(probe.command & 2)) {
            pci__write_32(b,d,f,4,probe.command | 2);
            probe.changed = 1;
        }
        uint32_t enabled = pci__read_32(b,d,f,4);
        if (enabled == UINT32_MAX || !(enabled & 2)) return stop_probe("PCI memory unavailable");
        regs = cached_window;
        if (probe.pch) return next(LINK, "Checking wired link");
        probe.deadline = now + 100;
        return next(OWN, "Preparing Ethernet");
    }
    case LINK: {
        if (now < probe.deadline) return 2;
        uint32_t status = REG(STATUS);
        if (status == UINT32_MAX) return stop_probe("Ethernet MMIO inaccessible");
        if (!(status & 2)) {
            probe.deadline = now + 250;
            return 2;
        }
        probe.deadline = now + 100;
        return next(OWN, "Requesting Ethernet control");
    }
    case OWN: {
        uint32_t ctrl = REG(CTRL);
        if (ctrl == UINT32_MAX || REG(STATUS) == UINT32_MAX)
            return stop_probe("Ethernet MMIO inaccessible");
        if (probe.pch) {
            if (!acquire_swflag()) {
                if (now >= probe.deadline) return stop_probe("Intel I219 busy with firmware");
                probe.due = now + 1;
                return 3;
            }
            probe.owned = 1;
        }
        probe.saved_ral = REG(RAL);
        probe.saved_rah = REG(RAH);
        pci__write_32(b,d,f,4,probe.command | 2u | (1u << 10));
        probe.changed = 1;
        if (probe.pch) REG(CTRL) = ctrl | 4u;
        probe.deadline = now + 100;
        return next(DRAIN, "Draining Ethernet transfers");
    }
    case DRAIN:
        if (probe.pch && (REG(STATUS) & 0x80000u)) {
            if (now >= probe.deadline) return stop_probe("Ethernet DMA still busy");
            probe.due = now + 1;
            return 3;
        }
        REG(IMC) = ~0u;
        REG(RXCTL) = 0;
        REG(TXCTL) = 8;
        (void)REG(STATUS);
        probe.due = pit__uptime_ms() + 11;
        return next(SETTLE, "Stopping Ethernet queues");
    case SETTLE:
        if (probe.pch && !(REG(STATUS) & 2u)) return stop_probe("Wired link lost");
        REG(CTRL) |= 1u << 26;
        // Intel PCH can hang on an immediate readback. Use a full 20 ms
        // plus one tick for rounding. No flush and no busy wait.
        probe.due = pit__uptime_ms() + 21;
        probe.deadline = probe.due + 100;
        return next(RESET_WAIT, "Resetting Ethernet");
    case RESET_WAIT:
        if (REG(CTRL) & (1u << 26)) {
            if (now >= probe.deadline) return stop_probe("Ethernet reset timed out");
            probe.due = now + 1;
            return 3;
        }
        if (probe.owned) release_swflag();
        probe.owned = 0;
        if (!want) return stop_probe(NULL);
        return next(CONFIGURE, "Preparing Ethernet buffers");
    case CONFIGURE:
        return configure_rings();
    default:
        return stop_probe("Invalid Ethernet state");
    }
}

static int configure_rings(void) {
    int is_i219 = probe.pch;
    if (REG(STATUS) == UINT32_MAX) return stop_probe("Ethernet MMIO inaccessible");
    REG(IMC) = ~0u;
    uint32_t low = REG(RAL), high = REG(RAH);
    if ((low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
        if (!(probe.saved_ral & 1u) && (probe.saved_rah >> 31) && (probe.saved_ral | (probe.saved_rah & 0xFFFFu))) {
            low = probe.saved_ral;
            high = probe.saved_rah;
            REG(RAL) = low;
            (void)REG(STATUS);
            REG(RAH) = high;
            (void)REG(STATUS);
        }
    }
    if ((low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
        return stop_probe("Ethernet has no valid MAC address");
    }

    for (int j = 0; j < 6; j++) nic_mac[j] = (uint8_t)((j < 4 ? low : high) >> (8 * (j % 4)));

    int64_t phys = pmem__alloc_n(PAGES);
    if (phys <= 0) return stop_probe("No Ethernet DMA memory");
    uint8_t *base = (void *)(uintptr_t)vmem__phys_to_virt(phys);
    if (!base) {
        pmem__free_n(phys, PAGES);
        return stop_probe("Ethernet buffers unavailable");
    }
    memset(base, 0, 4096);
    rx = (void *)base;
    tx = (void *)(base + 1024);
    buffers = base + 4096;
    rx_head = 0;
    tx_tail = 0;
    for (unsigned j = 0; j < COUNT; j++) {
        rx[j].addr = (uint64_t)phys + 4096 + j * BUFFER;
        tx[j].addr = (uint64_t)phys + 4096 + (j + COUNT) * BUFFER;
        tx[j].status = 1;
    }

    setup_multicast(is_i219);

    if (is_i219) {
        REG(FEXTNVM11) |= (1u << 13);
        REG(CTRL_EXT) |= (1u << 28);
        REG(CTRL) = (REG(CTRL) | (1u << 6) | (1u << 5)) &
                    ~((1u << 31) | (1u << 3) | (1u << 11) | (1u << 12));
        REG(RXCSUM) = 0;
        REG(RFCTL) = 0;
    } else {
        REG(CTRL) |= (1u << 6);
    }

    for (unsigned ring = 0; ring < 2; ring++) {
        unsigned off = ring ? TXBASE : RXBASE;
        uint64_t addr = (uint64_t)phys + ring * 1024;
        REG(off) = (uint32_t)addr;
        REG(off + 4) = (uint32_t)(addr >> 32);
        REG(off + 8) = COUNT * sizeof(Desc);
        REG(off + 16) = 0;
        REG(off + 24) = ring ? 0 : COUNT - 1;
    }

    if (is_i219) {
        REG(RXDCTL) = (1u << 16) | 1u;
        REG(TXDCTL) = (1u << 16) | (1u << 8) | 1u;
    }

    __asm__ volatile("sfence" ::: "memory");
    pci__write_32(probe.b, probe.d, probe.f, 4, probe.command | 6u | (1u << 10));
    uint32_t enabled = pci__read_32(probe.b, probe.d, probe.f, 4);
    if (enabled == UINT32_MAX || (enabled & 6u) != 6u) {
        pmem__free_n(phys, PAGES);
        return stop_probe("Ethernet DMA unavailable");
    }
    if (is_i219) REG(CTRL) &= ~4u;
    REG(TIPG) = is_i219 ? (8u | (8u << 10) | (6u << 20)) : (10u | (8u << 10) | (6u << 20));
    REG(TXCTL) = 2u | 8u | (15u << 4) | (64u << 12) | (is_i219 ? (1u << 22) : 0u);
    REG(RXCTL) = 2u | (1u << 15) | (1u << 26);

    probe.rxctl = REG(RXCTL);
    probe.txctl = REG(TXCTL);
    probe.phase = READY;
    nic_label = probe.label;
    serial__log("Ethernet", nic_label);
    return 1;
}

int64_t tezz_nic_step(int64_t want) {
    if (tether_changed) {
        tether_changed = 0;
        /* Invalidate the old DHCP, DAD, neighbor and TCP state before
         * exposing frames with a different local address. */
        if (!tether && tezz_nic_manual()) return 5;
        return 4;
    }
    if (!tether) return intel_step(want);
    /* Keep servicing a pending Intel reset, including its quiet period. */
    intel_step(0);
    tether_enabled = !!want;
    return tether_enabled;
}

int tezz_nic_is_pch(void) {
    for (int i = 0; i < pci__get_count(); i++) {
        int b = pci__get_bus(i), d = pci__get_dev(i), f = pci__get_func(i);
        uint32_t id = (uint32_t)pci__read_32(b, d, f, 0);
        int is_i219 = 0;
        const char *label = "None";
        if (match_device(id, &is_i219, &label)) return is_i219;
    }
    return 0;
}

int tezz_nic_present(void) { return tezz_nic_start(); }
int tezz_nic_link_up(void) {
    if (!tezz_nic_start()) return 0;
    if (tether) return 1;
    uint32_t status = REG(STATUS);
    return status != UINT32_MAX && (status & 2u) != 0;
}
const char *tezz_nic_name(void) { return wifi_link ? "Intel 8265 Wi-Fi" : tether ? (tether->ncm ? "USB tether (NCM)" : "USB tether (RNDIS)") : nic_label; }
uint16_t tezz_nic_vid(void) { return tether ? tether->vendor : nic_vid; }
uint16_t tezz_nic_did(void) { return tether ? tether->product : nic_did; }

void tezz_nic_mac(uint8_t out[6]) {
    if (tether) { memcpy(out, tether->mac, 6); return; }
    for (int i = 0; i < 6; ++i) out[i] = nic_mac[i];
}

static int nic_send(const uint8_t *frame, unsigned len) {
    if (!tezz_nic_start() || !frame || len < 14 || len > 1514) return -1;
    if (tether) return tether->send(frame, len);
    unsigned slot = tx_tail;
    /* A full ring applies backpressure. Never spin on the desktop thread. */
    if (!(tx[slot].status & 1)) return -1;
    uint8_t *dst = buffers + (COUNT + slot) * BUFFER;
    memcpy(dst, frame, len);
    memcpy(dst + 6, nic_mac, 6);
    tx[slot].length = (uint16_t)len;
    tx[slot].cmd = 11; /* EOP | IFCS | RS */
    tx[slot].status = 0;
    __asm__ volatile("sfence" ::: "memory");
    tx_tail = (slot + 1) % COUNT;
    REG(TXBASE + 24) = tx_tail;
    return 0;
}

/* Count accepted frames once, including SSH replies sent outside bare_net. */
static uint64_t sent_frames;

int tezz_nic_send(const uint8_t *frame, unsigned len) {
    int rc = nic_send(frame, len);
    if (!rc) ++sent_frames;
    return rc;
}

int64_t tezz_nic_tx_frames(void) { return (int64_t)sent_frames; }

static int nic_receive(uint8_t *out, unsigned max_len) {
    if (!tezz_nic_start() || !out) return 0;
    if (tether) return tether->recv(out, max_len);
    for (unsigned tries = 0; tries < COUNT; ++tries) {
        if (!(rx[rx_head].status & 1)) return 0;
        unsigned slot = rx_head;
        __asm__ volatile("lfence" ::: "memory");
        unsigned len = rx[slot].length;
        int ok = !rx[slot].errors && (rx[slot].status & 2) && len >= 14 && len <= max_len;
        if (ok) memcpy(out, buffers + slot * BUFFER, len);
        rx[slot].status = 0;
        __asm__ volatile("sfence" ::: "memory");
        REG(RXBASE + 24) = slot;
        rx_head = (slot + 1) % COUNT;
        if (ok) return (int)len;
    }
    return 0;
}

/* Optional local diagnostics listener. The regular stack still accounts
 * for the frame and ignores TCP ports outside its own client streams. */
void (*tezz_local_listener)(const uint8_t *, unsigned);
int tezz_nic_recv(uint8_t *out, unsigned max_len) {
    int n = nic_receive(out, max_len);
    if (n > 0 && tezz_local_listener) tezz_local_listener(out, (unsigned)n);
    return n;
}
