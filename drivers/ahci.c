#include <stddef.h>
#include "ahci.h"
extern int memcmp(const void *, const void *, size_t);

#define TEZZ_ABI __attribute__((ms_abi))
extern int64_t TEZZ_ABI pci__get_count(void);
extern int64_t TEZZ_ABI pci__get_bus(int64_t);
extern int64_t TEZZ_ABI pci__get_dev(int64_t);
extern int64_t TEZZ_ABI pci__get_func(int64_t);
extern int64_t TEZZ_ABI pci__read_32(int64_t, int64_t, int64_t, int64_t);
extern int64_t TEZZ_ABI pci__write_32(int64_t, int64_t, int64_t, int64_t, int64_t);
extern int64_t TEZZ_ABI pmem__alloc_n(int64_t);
extern int64_t TEZZ_ABI vmem__phys_to_virt(int64_t);
extern int64_t TEZZ_ABI vmem__map_mmio(int64_t, int64_t);

extern void *memcpy(void *, const void *, size_t);
extern void *memset(void *, int, size_t);

enum {
    HBA_GHC = 0x04, HBA_PI = 0x0c, HBA_CAP2 = 0x24, HBA_BOHC = 0x28,
    PORT_CLB = 0x00, PORT_FB = 0x08, PORT_IS = 0x10, PORT_IE = 0x14,
    PORT_CMD = 0x18, PORT_TFD = 0x20, PORT_SIG = 0x24, PORT_SSTS = 0x28,
    PORT_SERR = 0x30, PORT_SACT = 0x34, PORT_CI = 0x38,
    CMD_ST = 1, CMD_FRE = 16, CMD_FR = 1 << 14, CMD_CR = 1 << 15,
    ATA_IDENTIFY = 0xec, ATA_READ_EXT = 0x25, ATA_WRITE_EXT = 0x35, ATA_FLUSH_EXT = 0xea,
    SECTOR_SIZE = 512, MAX_SECTORS = 128, DMA_PAGES = 17,
    FIS_OFFSET = 1024, COMMAND_OFFSET = 1280, DATA_OFFSET = 4096,
};

typedef struct {
    uint16_t flags, prdt_count;
    volatile uint32_t transferred;
    uint64_t table;
    uint32_t reserved[4];
} CommandHeader;

typedef struct {
    uint8_t cfis[64], acmd[16], reserved[48];
    uint64_t data;
    uint32_t zero, last_byte;
} CommandTable;

_Static_assert(sizeof(CommandHeader) == 32 && offsetof(CommandTable, data) == 128,
               "AHCI command structure layout");

static volatile uint32_t *hba, *port;
static uint8_t *dma;
static uint64_t dma_phys, sectors;
static unsigned pci_index, port_index, failed;
static SataDisk current;
static uint64_t read_sectors, written_sectors, flushes, command_errors;
int64_t TEZZ_ABI tezz_ahci_stat(int64_t field) {
    switch (field) {
        case 0: return read_sectors;
        case 1: return written_sectors;
        case 2: return flushes;
        case 3: return command_errors;
        default: return 0;
    }
}
static const char *error_message = "";
const SataDisk *tezz_ahci_current(void) { return &current; }
const char *tezz_ahci_error(void) { return error_message; }

static void ata_string(char *dst, const uint16_t *words, unsigned length) {
    for (unsigned i=0; i<length; ++i) {
        unsigned c=(words[i/2] >> (i&1 ? 0 : 8)) & 255;
        dst[i] = c>=32 && c<127 ? (char)c : ' ';
    }
    while (length && dst[length-1]==' ') --length;
    dst[length]=0;
}

static int wait_clear(volatile uint32_t *reg, uint32_t mask) {
    for (unsigned attempt = 0; attempt < 2000000; ++attempt) {
        if (!(*reg & mask)) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

static int stop_port(volatile uint32_t *registers) {
    registers[PORT_CMD / 4] &= ~CMD_ST;
    if (wait_clear(&registers[PORT_CMD / 4], CMD_CR)) return -1;
    registers[PORT_CMD / 4] &= ~CMD_FRE;
    return wait_clear(&registers[PORT_CMD / 4], CMD_FR);
}

static int command(unsigned opcode, uint64_t lba, unsigned count, void *buffer, unsigned write) {
    if (!port || failed) return -1;
    if (opcode!=ATA_IDENTIFY && (!sectors || (port[PORT_SSTS/4]&15)!=3 ||
        (port[PORT_IS/4]&((1u<<6)|(1u<<22))))) {
        error_message="SATA link changed";
        sectors=0;
        return -1;
    }
    CommandHeader *header = (void *)dma;
    CommandTable *table = (void *)(dma + COMMAND_OFFSET);
    uint8_t *data = dma + DATA_OFFSET;
    unsigned bytes = count * SECTOR_SIZE;
    if (port[PORT_CI / 4] || port[PORT_SACT / 4] || wait_clear(&port[PORT_TFD / 4], 0x88)) goto error;
    memset(header, 0, sizeof(*header));
    memset(table, 0, sizeof(*table));
    if (write && bytes) memcpy(data, buffer, bytes);
    header->flags = 5 | (write ? 64 : 0);
    header->prdt_count = bytes != 0;
    header->table = dma_phys + COMMAND_OFFSET;
    table->data = dma_phys + DATA_OFFSET;
    if (bytes) table->last_byte = bytes - 1;
    uint8_t *fis = table->cfis;
    fis[0] = 0x27;
    fis[1] = 0x80;
    fis[2] = (uint8_t)opcode;
    if (opcode == ATA_READ_EXT || opcode == ATA_WRITE_EXT) {
        fis[4] = (uint8_t)lba;
        fis[5] = (uint8_t)(lba >> 8);
        fis[6] = (uint8_t)(lba >> 16);
        fis[7] = 0x40;
        fis[8] = (uint8_t)(lba >> 24);
        fis[9] = (uint8_t)(lba >> 32);
        fis[10] = (uint8_t)(lba >> 40);
        fis[12] = (uint8_t)count;
    }
    port[PORT_IS / 4] = UINT32_MAX;
    __asm__ volatile("mfence" ::: "memory");
    port[PORT_CI / 4] = 1;
    for (unsigned attempt = 0; attempt < 2000000; ++attempt) {
        if (port[PORT_IS / 4] & 0x7d000000u) break;
        if (!(port[PORT_CI / 4] & 1)) {
            __asm__ volatile("mfence" ::: "memory");
            if ((port[PORT_TFD / 4] & 0xa9) || header->transferred != bytes) break;
            if (opcode==ATA_READ_EXT) read_sectors+=count;
            if (opcode==ATA_WRITE_EXT) written_sectors+=count;
            if (opcode==ATA_FLUSH_EXT) ++flushes;
            if (!write && bytes && buffer) memcpy(buffer, data, bytes);
            return 0;
        }
        __asm__ volatile("pause");
    }
error:
    ++command_errors;
    error_message = opcode==ATA_IDENTIFY ? "IDENTIFY failed" :
                    opcode==ATA_FLUSH_EXT ? "ATA flush failed" :
                    write ? "ATA write failed" : "ATA read failed";
    /* An unfinished command may still own the DMA pages. Retire the port before reuse. */
    if (stop_port(port)) failed = 1;
    port = NULL;
    return -1;
}

static int configure_hba(unsigned index) {
    int64_t bus = pci__get_bus(index), device = pci__get_dev(index), fn = pci__get_func(index);
    uint32_t id = (uint32_t)pci__read_32(bus, device, fn, 8);
    if ((id >> 8) != 0x010601) return -1;
    uint32_t bar = (uint32_t)pci__read_32(bus, device, fn, 0x24);
    if (!bar || bar == UINT32_MAX || (bar & 7)) return -1;
    uint16_t pci_command = (uint16_t)pci__read_32(bus, device, fn, 4);
    pci__write_32(bus, device, fn, 4, pci_command | 6);
    volatile uint32_t *registers = (void *)(uintptr_t)vmem__map_mmio(bar & ~15u, 8192);
    if (registers) {
        if (registers[HBA_CAP2 / 4] & 1) {
            registers[HBA_BOHC / 4] |= 2; /* OS-owned semaphore */
            if (wait_clear(&registers[HBA_BOHC / 4], 0x11)) registers = NULL;
        }
    }
    if (!registers) {
        pci__write_32(bus, device, fn, 4, pci_command);
        return -1;
    }
    registers[HBA_GHC / 4] = (registers[HBA_GHC / 4] | 0x80000000u) & ~2u;
    current.controller = (uint32_t)pci__read_32(bus,device,fn,0);
    hba = registers;
    return 0;
}

static int read_identity(void) {
    if (command(ATA_IDENTIFY, 0, 1, NULL, 0)) return -1;
    const uint16_t *w = (const void *)(dma + DATA_OFFSET);
    ata_string(current.model,w+27,40);
    ata_string(current.serial,w+10,20);
    current.rotation=w[217];
    current.logical=512;
    if ((w[106]&0xd000)==0x5000) {
        uint32_t words=w[117] | ((uint32_t)w[118]<<16);
        current.logical=words>=256 && words<=UINT32_MAX/2 ? words*2 : 0;
    }
    current.sectors=(uint64_t)w[100] | (uint64_t)w[101]<<16 |
                    (uint64_t)w[102]<<32 | (uint64_t)w[103]<<48;
    if (!current.sectors || current.sectors>(UINT64_C(1)<<48)) return -1;
    sectors = (w[83]&0xe400)==0x6400 && current.logical==512 ? current.sectors : 0;
    current.registers=port;
    return 0;
}

static int identify(volatile uint32_t *registers) {
    uint32_t link = registers[PORT_SSTS / 4];
    if ((link & 15) != 3) return -1;
    // A fast USB boot can leave a SATA device with no initial D2H FIS.
    // Only accept an ATA signature after our own receive area is live.
    uint32_t signature = registers[PORT_SIG / 4];
    if (signature != 0x00000101 && signature != UINT32_MAX && signature != 0) return -1;
    if (registers[PORT_CI / 4] || registers[PORT_SACT / 4] || stop_port(registers)) return -1;
    memset(dma, 0, DATA_OFFSET);
    registers[PORT_CLB / 4] = (uint32_t)dma_phys;
    registers[PORT_CLB / 4 + 1] = 0;
    registers[PORT_FB / 4] = (uint32_t)(dma_phys + FIS_OFFSET);
    registers[PORT_FB / 4 + 1] = 0;
    registers[PORT_IE / 4] = 0;
    registers[PORT_SERR / 4] = UINT32_MAX;
    registers[PORT_CMD / 4] |= CMD_FRE;
    port = registers;
    for (unsigned i = 0; i < 100000; ++i) {
        signature = registers[PORT_SIG / 4];
        if (signature != UINT32_MAX && signature != 0) break;
        __asm__ volatile("pause");
    }
    if (signature != 0x00000101) return -1;
    registers[PORT_CMD / 4] |= CMD_ST;
    return read_identity();
}

/* A write target is pinned to one physical port and the original ATA identity.
 * Never move it to another port after a disconnect or failed command. */
int tezz_ahci_verify(const SataDisk *target) {
    if (!port || failed || target->registers!=port || !target->serial[0] ||
        (port[PORT_SSTS/4]&15)!=3 || (port[PORT_IS/4]&((1u<<6)|(1u<<22))) ||
        read_identity() || !sectors || sectors!=target->sectors ||
        memcmp(current.serial,target->serial,20) || memcmp(current.model,target->model,40)) {
        error_message="SATA target changed or unavailable";
        sectors=0;
        return -1;
    }
    return 0;
}

int tezz_ahci_select(const SataDisk *target) {
    if (failed || port || !target->registers || !target->serial[0]) return -1;
    current=*target;
    if (identify(target->registers) || tezz_ahci_verify(target)) return -1;
    return 0;
}

int tezz_ahci_reselect(const SataDisk *target) {
    if (failed || (port && stop_port(port))) {
        failed=1;
        return -1;
    }
    port=NULL;
    sectors=0;
    return tezz_ahci_select(target);
}

int64_t TEZZ_ABI tezz_ahci_next(void) {
    if (failed || (port && stop_port(port))) {
        failed = 1;
        return 0;
    }
    port = NULL;
    sectors = 0;
    if (!dma) {
        int64_t address = pmem__alloc_n(DMA_PAGES);
        if (address <= 0 || (uint64_t)address > (UINT64_C(1)<<32)-DMA_PAGES*4096) return 0;
        dma_phys = (uint64_t)address;
        dma = (void *)(uintptr_t)vmem__phys_to_virt(address);
    }
    unsigned count = (unsigned)pci__get_count();
    while (pci_index < count && !failed) {
        if (hba || !configure_hba(pci_index)) {
            unsigned implemented = hba[HBA_PI / 4];
            while (port_index < 32 && !failed) {
                unsigned index = port_index++;
                if (!(implemented & (1u << index))) continue;
                volatile uint32_t *registers = hba + 0x100 / 4 + index * 0x80 / 4;
                current.port=index;
                if (!identify(registers)) return (int64_t)current.sectors;
                if (port && stop_port(port)) failed = 1;
                port = NULL;
            }
        }
        port_index = 0;
        hba = NULL;
        ++pci_index;
    }
    return 0;
}

static int transfer(int64_t lba, int64_t count, void *data, unsigned write) {
    if (!port || failed || !data || lba < 0 || count < 1 || (uint64_t)lba >= sectors ||
        (uint64_t)count > sectors - (uint64_t)lba) return -1;
    uint8_t *buffer = data;
    while (count) {
        unsigned chunk = count > MAX_SECTORS ? MAX_SECTORS : (unsigned)count;
        if (command(write ? ATA_WRITE_EXT : ATA_READ_EXT, (uint64_t)lba, chunk, buffer, write)) return -1;
        lba += chunk;
        count -= chunk;
        buffer += chunk * SECTOR_SIZE;
    }
    return 0;
}

int64_t TEZZ_ABI tezz_ahci_read(int64_t lba, int64_t count, void *buffer) {
    return transfer(lba, count, buffer, 0);
}

int64_t TEZZ_ABI tezz_ahci_write(int64_t lba, int64_t count, void *buffer) {
    return transfer(lba, count, buffer, 1);
}

int64_t TEZZ_ABI tezz_ahci_flush(void) {
    return command(ATA_FLUSH_EXT, 0, 0, NULL, 0);
}
