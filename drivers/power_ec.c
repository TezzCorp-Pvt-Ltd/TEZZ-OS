/* Dell Latitude 5480 / CBX3 ACPI EC. ACPI 6.6 sections 5.2.10 and 12.
 * Only BAT0's telemetry bank selector can be written. No charger
 * settings, query events, burst toggles or SMI calls.
 * Layout reference: linuxhw/ACPI, Latitude 5480, 3A39526FD3E9.
 */
#include <stdint.h>
#include <stddef.h>

#define ABI __attribute__((ms_abi))
extern int64_t ABI sys_inb(int64_t), ABI sys_inw(int64_t), ABI sys_rdtsc(void);
extern int64_t ABI sys_outb(int64_t, int64_t), ABI sys_outw(int64_t, int64_t);

static volatile uint32_t *global_lock;
static uint64_t ticks_per_ms = 2000000;
enum { DATA = 0x930, COMMAND = 0x934, PM1_CNT = 0x1804 };

static int same(const uint8_t *p, const char *s, size_t length) {
    for (size_t i = 0; i < length; ++i)
        if (p[i] != (uint8_t)s[i]) return 0;
    return 1;
}

/* Require the actual AML register layout, not just the laptop model.
 * These are checks for opcodes/operands, never executed as AML. Verify
 * the EC resources, ByteAcc/Lock fields, primary pack methods and each
 * capacity offset before allowing any port access. */
#define MATCH(pos, bytes) same(p+(pos), bytes, sizeof(bytes)-1)
static int compatible(const uint8_t *table, size_t n) {
    const uint8_t *p = table;
    if (n < 256 || n > 524288 || !MATCH(0,"DSDT") ||
        !MATCH(10,"DELL  CBX3")) return 0;
    unsigned found = 0, selector = 0;
    for (size_t i = 40; i + 150 <= n; ++i) {
        p = table+i;
        if (*p == 'B' && MATCH(0,"BAT0\x08_HID\x0c\x41\xd0\x0c\x0a")
            && MATCH(34,"_STA\x00\x70" "ECG5\x60\x7b\x60\x0a\x02")
            && MATCH(61,"_BIF") && MATCH(74,"ECG9\x01" "BIF0")
            && MATCH(90,"_BST") && MATCH(103,"ECG6\x01" "BST0"))
            found |= 1;
        if (*p != 'E' || p[1] != 'C') continue;
        if (MATCH(0,"ECDV\x08_HID\x0c\x41\xd0\x0c\x09")
            && MATCH(60,"_CRS") && MATCH(109,"\x70\x0b\x30\x09\x60\x70\x60" "DMIN")
            && MATCH(126,"\x70\x0b\x34\x09\x60\x70\x60" "CMIN"))
            found |= 2;
        if (MATCH(-2,"\x5b\x80" "ECOR\x03\x00\x0a\xff\x5b\x81")
            && MATCH(12,"ECOR\x11" "EC00\x08" "EC01\x08" "EC02\x08" "EC03\x08"))
            selector |= 1;
        /* Trace the firmware's primary selector through ECWB to EC03.
         * Check that both byte helpers actually access that same field. */
        if (MATCH(0,"ECR1\x01\xa0\x13\x93" "ECRD\x00")
            && MATCH(70,"\xa0\x0b\x93\x68\x0a\x03\x70" "EC03\x60"))
            selector |= 2;
        if (MATCH(0,"ECW1\x02\xa0\x11\x93" "ECRD\x00")
            && MATCH(65,"\xa0\x0b\x93\x68\x0a\x03\x70\x69" "EC03"))
            selector |= 4;
        if (MATCH(0,"ECRB\x01\xa4\x5c\x2f\x05_SB_PCI0LPCBECDVECR1\x68")
            && MATCH(32,"ECRW\x01\xa4\x5c\x2f\x05_SB_PCI0LPCBECDVECR2\x68")
            && MATCH(64,"ECWB\x02\x5c\x2f\x05_SB_PCI0LPCBECDVECW1\x68\x69"))
            found |= 8;
        if (MATCH(0,"ECG5\x00\x70" "ECRB\x0a\x06")) found |= 16;
        if (MATCH(0,"ECG6\x02") && MATCH(19,"ECWB\x0a\x03\x68")
            && MATCH(27,"ECRB\x0a\x10") && MATCH(103,"ECRW\x0a\x16")
            && MATCH(118,"ECRW\x0a\x14"))
            found |= 32;
        if (MATCH(0,"ECG9\x02") && MATCH(13,"ECWB\x0a\x03\x68")
            && MATCH(27,"ECRW\x0a\x20") && MATCH(41,"ECRW\x0a\x1e")
            && MATCH(63,"ECRW\x0a\x22"))
            found |= 64;
    }
    if (selector == 7) found |= 4;
    return found;
}

int64_t ABI power_ec_start(const uint8_t *table, int64_t bytes, volatile uint32_t *lock,
                           int64_t cycles_per_ms) {
    global_lock = NULL;
    ticks_per_ms = cycles_per_ms >= 100000 && cycles_per_ms <= 10000000
                 ? (uint64_t)cycles_per_ms : 2000000;
    if (!lock || ((uintptr_t)lock & 3) || !table) return 0;
    int match = compatible(table, bytes);
    if (match == 127) global_lock = lock;
    return match;
}

/* Nonblocking global-lock try-acquire. Never contend for firmware's
 * pending bit. If firmware requests ownership, signal it on release. */
static int try_lock(void) {
    uint32_t old = __atomic_load_n(global_lock, __ATOMIC_RELAXED);
    return !(old & 3u) && __atomic_compare_exchange_n(global_lock, &old, old | 2,
            0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
}

static void unlock(void) {
    uint32_t old = __atomic_fetch_and(global_lock, ~3u, __ATOMIC_RELEASE);
    if (old & 1u) {
        uint16_t pm1 = (uint16_t)sys_inw(PM1_CNT);
        if (pm1 != 0xffff) sys_outw(PM1_CNT,(pm1 & ~0x2000u) | 4u);
    }
}

static unsigned last_status;
int64_t ABI power_ec_status(void) { return last_status; }

/* Time each handshake from the port access that started it. Bound the
 * number of polls independently in case the counter stops advancing. */
static int wait_status(unsigned expected, unsigned timeout_ms) {
    uint64_t start = sys_rdtsc();
    for (unsigned i = 0; i < 65536; ++i) {
        unsigned status = last_status = sys_inb(COMMAND);
        if (status == 0xff) return 0;
        if ((status & 3u) == expected) return 1;
        if ((uint64_t)sys_rdtsc() - start >= ticks_per_ms * timeout_ms) break;
#if defined(__x86_64__)
        __asm__ volatile("pause");
#endif
    }
    return 0;
}

/* Allow a previous command to finish. At a new sample boundary only,
 * discard one persistently pending reply under the firmware lock. Never
 * drain while input is busy, in burst mode or during a firmware event. */
static int idle(int first) {
    uint64_t start = sys_rdtsc();
    for (unsigned i = 0; i < 64; ++i) {
        last_status = sys_inb(COMMAND);
        if (last_status == 0xff) return 0;
        if (!(last_status & 3u)) return 1;
        if (!first || (last_status & 0x73u) != 1u) return wait_status(0,4);
        if ((uint64_t)sys_rdtsc() - start >= ticks_per_ms / 2) return 0;
    }
    (void)sys_inb(DATA);
    return wait_status(0,4);
}

static int read_locked(uint8_t address, int first) {
    if (!idle(first)) return -3;
    sys_outb(COMMAND,0x80);
    if (!wait_status(0,4)) return -4;
    sys_outb(DATA,address);
    if (!wait_status(1,4)) return -5;
    return sys_inb(DATA) & 255;
}

/* Dell's BAT0._BST and _BIF both do ECWB(3, One) before reading.
 * Recheck primary-only presence under the same global lock as the write.
 * Never send a caller-supplied address or value to WR_EC. */
static int select_primary(void) {
    int result = read_locked(6,0);
    if (result < 0) return result;
    if ((result & 10) != 2) return -10;
    if (!wait_status(0,4) || (last_status & 0x70u) ||
        (__atomic_load_n(global_lock, __ATOMIC_RELAXED) & 1u)) return -6;
    // Keep the lock through WR_EC. Never replay a partial transaction or
    // advance to the next byte while the input buffer is still full.
    sys_outb(COMMAND,0x81);
    if (!wait_status(0,10)) return -7;
    sys_outb(DATA,3);
    if (!wait_status(0,10)) return -8;
    sys_outb(DATA,1);
    if (!wait_status(0,20)) return -9;
    // EC03 is a selector input. Neither Dell method reads it back.
    // Return the observed presence byte for the sample consistency check.
    return result;
}

/* A slot is a sample index, never a caller-supplied EC offset. Slot 12
 * carries the full present voltage word. Slot 14 rechecks full capacity. */
int64_t ABI power_ec_read(int64_t slot) {
    static const uint8_t offsets[] = {
        6, 6, 0x10, 0x17, 0x16, 0x17, 0x1e, 0x1f,
        0x20, 0x21, 0x22, 0x23, 0x14, 0x10, 0x1e, 6
    };
    if (!global_lock || (uint64_t)slot >= sizeof(offsets)) return -1;
    if (!try_lock()) return -2;
    // Select BAT0 even when a prior reader left another bank active.
    // End with a second full-capacity word to detect a torn sample.
    int result = slot == 1 ? select_primary() :
                 read_locked(offsets[slot],slot == 0);
    if ((slot == 12 || slot == 14) && result >= 0) {
        int high = read_locked(offsets[slot]+1,0);
        result = high < 0 ? high : result + high * 256;
    }
    unlock();
    return result;
}
