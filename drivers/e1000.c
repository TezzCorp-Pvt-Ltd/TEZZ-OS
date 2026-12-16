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
static int nic_is_i219;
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

static void delay_ms(int64_t ms) {
    int64_t end = pit__uptime_ms() + ms;
    while (pit__uptime_ms() < end) __asm__ volatile("pause");
}

static int acquire_swflag(void) {
    for (unsigned i = 0; i < 25; ++i) {
        uint32_t v = REG(EXTCNF_CTRL);
        if (v == 0xFFFFFFFFu) return 0;
        if (!(v & (1u << 5))) {
            REG(EXTCNF_CTRL) = v | (1u << 5);
            if (REG(EXTCNF_CTRL) & (1u << 5)) return 1;
        }
        delay_ms(1);
    }
    return 0;
}

static void release_swflag(void) {
    REG(EXTCNF_CTRL) &= ~(1u << 5);
}

static void ensure_pci_d0(int b, int d, int f) {
    uint32_t st = (uint32_t)pci__read_32(b, d, f, 4);
    if (!((st >> 16) & (1u << 4))) return;
    unsigned cap = (unsigned)pci__read_32(b, d, f, 0x34) & 0xFCu;
    for (unsigned guard = 0; cap >= 0x40u && cap < 0xFCu && guard < 16; ++guard) {
        uint32_t hdr = (uint32_t)pci__read_32(b, d, f, cap);
        if ((hdr & 0xFFu) == 0x01u) {
            uint32_t pmcsr = (uint32_t)pci__read_32(b, d, f, cap + 4);
            if ((pmcsr & 3u) != 0) {
                pci__write_32(b, d, f, cap + 4, pmcsr & ~3u);
                delay_ms(10);
            }
            return;
        }
        cap = (hdr >> 8) & 0xFCu;
    }
}

int tezz_nic_start(void) {
    if (regs) return 1;
    for (int i = 0; i < pci__get_count(); i++) {
        int b = pci__get_bus(i), d = pci__get_dev(i), f = pci__get_func(i);
        uint32_t id = (uint32_t)pci__read_32(b, d, f, 0);
        int is_i219 = 0;
        const char *label = "None";
        if (!match_device(id, &is_i219, &label)) continue;

        uint32_t bar = (uint32_t)pci__read_32(b, d, f, 16);
        if ((bar & 1u) || (bar & 6u) == 2u || (bar & 6u) == 6u) continue;
        uint64_t mmio_phys = bar & ~15u;
        if ((bar & 6u) == 4u) mmio_phys |= (uint64_t)(uint32_t)pci__read_32(b, d, f, 20) << 32;
        if (!mmio_phys || mmio_phys > 0x000fffffffff0000ULL) continue;

        uint32_t mmio_size = is_i219 ? 0x20000u : 0x6000u;
        volatile uint32_t *mmio = (void *)(uintptr_t)vmem__map_mmio((int64_t)mmio_phys, (int64_t)mmio_size);
        if (!mmio) continue;

        int64_t phys = pmem__alloc_n(PAGES);
        if (phys <= 0) return 0;

        ensure_pci_d0(b, d, f);
        uint16_t command = (uint16_t)pci__read_32(b, d, f, 4);
        pci__write_32(b, d, f, 4, command | 6u | (1u << 10));
        regs = mmio;

        if (REG(CTRL) == 0xFFFFFFFFu || REG(STATUS) == 0xFFFFFFFFu) {
            pci__write_32(b, d, f, 4, command);
            pmem__free_n(phys, PAGES);
            regs = NULL;
            continue;
        }

        uint32_t saved_ral = REG(RAL);
        uint32_t saved_rah = REG(RAH);

        REG(IMC) = ~0u;
        REG(RXCTL) = 0;
        REG(TXCTL) = 0;

        int have_sw = is_i219 ? acquire_swflag() : 0;
        REG(CTRL) |= (1u << 26);
        int reset_ok = 0;
        int64_t rdeadline = pit__uptime_ms() + 50;
        do {
            if (!(REG(CTRL) & (1u << 26))) { reset_ok = 1; break; }
            __asm__ volatile("pause");
        } while (pit__uptime_ms() < rdeadline);
        if (have_sw) release_swflag();
        if (is_i219) delay_ms(12);
        REG(IMC) = ~0u;

        uint32_t low = REG(RAL), high = REG(RAH);
        if ((low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
            if (!(saved_ral & 1u) && (saved_rah >> 31) && (saved_ral | (saved_rah & 0xFFFFu))) {
                low = saved_ral;
                high = saved_rah;
                REG(RAL) = low;
                REG(RAH) = high;
            }
        }
        if (!reset_ok || (low & 1u) || !(high >> 31) || !(low | (high & 0xFFFFu))) {
            pci__write_32(b, d, f, 4, command);
            pmem__free_n(phys, PAGES);
            regs = NULL;
            return 0;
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

        for (unsigned m = 0; m < 128; m++) REG(MTA + m * 4) = 0;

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

        nic_is_i219 = is_i219;
        nic_vid = (uint16_t)(id & 0xFFFFu);
        nic_did = (uint16_t)(id >> 16);
        nic_label = label;
        serial__log("Ethernet", label);
        return 1;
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
int tezz_nic_link_up(void) { return regs && (REG(STATUS) & 2u) != 0; }
const char *tezz_nic_name(void) { return nic_label; }
uint16_t tezz_nic_vid(void) { return nic_vid; }
uint16_t tezz_nic_did(void) { return nic_did; }

void tezz_nic_mac(uint8_t out[6]) {
    for (int i = 0; i < 6; ++i) out[i] = nic_mac[i];
}

int tezz_nic_send(const uint8_t *frame, unsigned len) {
    if (!regs || !frame || len < 14 || len > 1514) return -1;
    unsigned slot = tx_tail;
    for (unsigned wait = 0; wait < 100000 && !(tx[slot].status & 1); ++wait) __asm__ volatile("pause");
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
