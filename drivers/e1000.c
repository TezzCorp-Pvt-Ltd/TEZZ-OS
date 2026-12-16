/* Intel 82540EM (QEMU) and Intel I219-LM/V (e1000e PCH) L2 NIC driver.
 * Single-threaded polling from the kernel/desktop loop. */
#include <stddef.h>
#include <stdint.h>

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

/* A non-advancing timer must not strand the desktop in the NIC probe. */
static int delay_ms(unsigned ms) {
    uint64_t start = pit__uptime_ms();
    for (unsigned i = 0; i < 100000u * ms; ++i) {
        if ((uint64_t)pit__uptime_ms() - start >= ms) return 1;
        __asm__ volatile("pause");
    }
    return 0;
}

static void report_failure(const char *reason) {
    nic_label = reason;
    serial__log("Ethernet", reason);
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
    for (unsigned i = 0; i < 25; ++i) {
        uint32_t v = REG(EXTCNF_CTRL);
        if (v == 0xFFFFFFFFu) return 0;
        if (!(v & (1u << 5))) {
            REG(EXTCNF_CTRL) = v | (1u << 5);
            v = REG(EXTCNF_CTRL);
            if (v == UINT32_MAX) return 0;
            if (v & (1u << 5)) return 1;
        }
        if (!delay_ms(1)) break;
    }
    return 0;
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
                if (!delay_ms(10)) return 0;
                return !(pci__read_32(b, d, f, cap + 4) & 3u);
            }
            return 1;
        }
        cap = (hdr >> 8) & 0xFCu;
    }
    return cap == 0;
}

/* Inventory only. PCH LAN reset and DMA must wait for an explicit Connect. */
int64_t tezz_nic_manual(void) {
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

int tezz_nic_start(void) {
    if (regs) return 1;
    for (int i = 0; i < pci__get_count(); i++) {
        int b = pci__get_bus(i), d = pci__get_dev(i), f = pci__get_func(i);
        uint32_t id = (uint32_t)pci__read_32(b, d, f, 0);
        int is_i219 = 0;
        const char *label = "None";
        if (!match_device(id, &is_i219, &label)) continue;
        nic_vid = (uint16_t)id;
        nic_did = (uint16_t)(id >> 16);

        uint32_t bar = (uint32_t)pci__read_32(b, d, f, 16);
        if ((bar & 7u) != 0 && (bar & 7u) != 4u) {
            report_failure("Invalid Ethernet memory BAR");
            continue;
        }
        uint64_t mmio_phys = bar & ~15u;
        if ((bar & 6u) == 4u) mmio_phys |= (uint64_t)(uint32_t)pci__read_32(b, d, f, 20) << 32;
        uint32_t mmio_size = 0x6000u; /* highest register used is 0x5BBC */
        if (!mmio_phys || (mmio_phys & 4095) || mmio_phys > (1ULL << 52) - mmio_size) {
            report_failure("Ethernet BAR unassigned or out of range");
            continue;
        }
        if (!ensure_pci_d0(b,d,f)) {
            report_failure("Ethernet power state unavailable");
            continue;
        }
        volatile uint32_t *mmio = (void *)(uintptr_t)vmem__map_mmio((int64_t)mmio_phys, (int64_t)mmio_size);
        if (!mmio) {
            report_failure("Ethernet MMIO mapping failed");
            continue;
        }

        int64_t phys = pmem__alloc_n(PAGES);
        if (phys <= 0) {
            report_failure("No Ethernet DMA memory");
            return 0;
        }

        uint16_t command = (uint16_t)pci__read_32(b, d, f, 4);
        if (command == UINT16_MAX) {
            pmem__free_n(phys, PAGES);
            report_failure("Ethernet PCI device unavailable");
            continue;
        }
        pci__write_32(b, d, f, 4, command | 6u | (1u << 10));
        regs = mmio;
        const char *failure = "Ethernet MMIO inaccessible";
        uint32_t enabled = (uint32_t)pci__read_32(b, d, f, 4);
        if (enabled == UINT32_MAX || (enabled & 6u) != 6u ||
            REG(CTRL) == UINT32_MAX || REG(STATUS) == UINT32_MAX) goto failed;
        if (is_i219 && !acquire_swflag()) {
            failure = "Intel I219 busy with firmware";
            goto failed;
        }

        uint32_t saved_ral = REG(RAL);
        uint32_t saved_rah = REG(RAH);

        REG(IMC) = ~0u;
        REG(RXCTL) = 0;
        REG(TXCTL) = 0;

        REG(CTRL) |= (1u << 26);
        int reset_ok = 0;
        uint64_t reset_start = pit__uptime_ms();
        for (unsigned n = 0; n < 100000; ++n) {
            uint32_t ctrl = REG(CTRL);
            if (ctrl == UINT32_MAX) break;
            if (!(ctrl & (1u << 26))) { reset_ok = 1; break; }
            if ((uint64_t)pit__uptime_ms() - reset_start >= 50) break;
            __asm__ volatile("pause");
        }
        if (is_i219) release_swflag();
        if (!reset_ok || (is_i219 && !delay_ms(12)) || REG(STATUS) == UINT32_MAX) {
            failure = "Ethernet reset timed out";
            goto failed;
        }
        REG(IMC) = ~0u;

        uint32_t low = REG(RAL), high = REG(RAH);
        if ((low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
            if (!(saved_ral & 1u) && (saved_rah >> 31) && (saved_ral | (saved_rah & 0xFFFFu))) {
                low = saved_ral;
                high = saved_rah;
                REG(RAL) = low;
                (void)REG(STATUS);
                REG(RAH) = high;
                (void)REG(STATUS);
            }
        }
        if ((low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
            failure = "Ethernet has no valid MAC address";
            goto failed;
        }

        for (int j = 0; j < 6; j++) nic_mac[j] = (uint8_t)((j < 4 ? low : high) >> (8 * (j % 4)));

        uint8_t *base = (void *)(uintptr_t)vmem__phys_to_virt(phys);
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

        REG(TIPG) = is_i219 ? (8u | (8u << 10) | (6u << 20)) : (10u | (8u << 10) | (6u << 20));
        REG(TXCTL) = 2u | 8u | (15u << 4) | (64u << 12) | (is_i219 ? (1u << 22) : 0u);
        REG(RXCTL) = 2u | (1u << 15) | (1u << 26);

        nic_label = label;
        serial__log("Ethernet", label);
        return 1;
failed:
        regs = NULL;
        pci__write_32(b, d, f, 4, command);
        pmem__free_n(phys, PAGES);
        report_failure(failure);
    }
    return 0;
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

int tezz_nic_present(void) { return regs != NULL; }
int tezz_nic_link_up(void) {
    if (!regs) return 0;
    uint32_t status = REG(STATUS);
    return status != UINT32_MAX && (status & 2u) != 0;
}
const char *tezz_nic_name(void) { return nic_label; }
uint16_t tezz_nic_vid(void) { return nic_vid; }
uint16_t tezz_nic_did(void) { return nic_did; }

void tezz_nic_mac(uint8_t out[6]) {
    for (int i = 0; i < 6; ++i) out[i] = nic_mac[i];
}

int tezz_nic_send(const uint8_t *frame, unsigned len) {
    if (!regs || !frame || len < 14 || len > 1514) return -1;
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

int tezz_nic_recv(uint8_t *out, unsigned max_len) {
    if (!regs || !out) return 0;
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
