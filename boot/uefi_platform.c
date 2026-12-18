#include "uefi/gui_firmware.h"

#ifdef TEZZ_EFI_EMBED_KERNEL
extern const uint8_t tezz_kernel_start[], tezz_kernel_end[];
#else
typedef struct EfiFile EfiFile;
struct EfiFile {
    uint64_t revision;
    EfiStatus (*open)(EfiFile *, EfiFile **, const uint16_t *, uint64_t, uint64_t);
    EfiStatus (*close)(EfiFile *);
    EfiReserved remove;
    EfiStatus (*read)(EfiFile *, size_t *, void *);
};

typedef struct EfiVolume EfiVolume;
struct EfiVolume {
    uint64_t revision;
    EfiStatus (*open_volume)(EfiVolume *, EfiFile **);
};

#endif
typedef struct {
    uint32_t revision;
    EfiHandle parent;
    EfiSystemTable *system;
    EfiHandle device;
} EfiLoadedImage;

static const EfiGuid loaded_id = {0x5b1b31a1, 0x9562, 0x11d2, {0x8e,0x3f,0,0xa0,0xc9,0x69,0x72,0x3b}};
#ifndef TEZZ_EFI_EMBED_KERNEL
static const EfiGuid volume_id = {0x964e5b22, 0x6459, 0x11d2, {0x8e,0x39,0,0xa0,0xc9,0x69,0x72,0x3b}};
static const uint16_t kernel_name[] = {'\\','K','E','R','N','A','L','.','E','L','F',0};
#endif
static const EfiGuid gop_id = {0x9042a9de, 0x23dc, 0x4a38, {0x96,0xfb,0x7a,0xde,0xd0,0x80,0x51,0x6a}};
static const EfiGuid global_id = {0x8be4df61, 0x93ca, 0x11d2, {0xaa,0x0d,0,0xe0,0x98,0x03,0x2b,0x8c}};
static const uint16_t secure_name[] = {'S','e','c','u','r','e','B','o','o','t',0};

typedef struct {
    EfiTableHeader header;
    EfiReserved time_and_address_services[6];
    EfiStatus (*get_variable)(const uint16_t *, const EfiGuid *, uint32_t *, size_t *, void *);
} RuntimeServices;

typedef EfiStatus (*AllocatePages)(uint32_t, uint32_t, size_t, uint64_t *);
typedef EfiStatus (*FreePages)(uint64_t, size_t);
static EfiHandle image;
static EfiBootServices *boot;
#include "uefi_disks.h"
static const EfiSystemTable *firmware;
static EfiTextOut *console;
static EfiTextIn *keyboard;
static EfiHandle output_handle;

int64_t efi_read_choice(void) {
    EfiKey key;
    if (keyboard && !keyboard->read(keyboard, &key)) return key.character;
    boot->stall(20000);
    return 0;
}
static struct { uint64_t address; size_t pages; } allocations[96];
static size_t allocation_count;
static int exit_attempted;

extern int64_t tezz_uefi_main(void);
extern const uint8_t *const tezz_switch_vector;

void *memset(void *dst, int value, size_t bytes) {
    uint8_t *out = dst;
    for (size_t i = 0; i < bytes; ++i) out[i] = (uint8_t)value;
    return dst;
}

void *memcpy(void *dst, const void *src, size_t bytes) {
    uint8_t *out = dst;
    const uint8_t *in = src;
    for (size_t i = 0; i < bytes; ++i) out[i] = in[i];
    return dst;
}

int64_t efi_message(const char *text) {
    uint16_t buffer[160];
    size_t i = 0;
    if (exit_attempted || !console) return -1;
    while (*text && i + 2 < sizeof(buffer) / sizeof(buffer[0])) buffer[i++] = (uint8_t)*text++;
    buffer[i++] = '\r';
    buffer[i++] = '\n';
    buffer[i] = 0;
    console->write(console, buffer);
    return 0;
}

int64_t efi_pages(int64_t pages) {
    uint64_t address = UINT32_MAX;
    if (pages <= 0 || allocation_count == sizeof(allocations) / sizeof(allocations[0])) return 0;
    if (((AllocatePages)boot->page_services[2])(1, 2, (size_t)pages, &address)) return 0;
    allocations[allocation_count].address = address;
    allocations[allocation_count++].pages = (size_t)pages;
    memset((void *)(uintptr_t)address, 0, (size_t)pages * 4096);
    return (int64_t)address;
}

int64_t efi_release(int64_t address) {
    for (size_t i = 0; i < allocation_count; ++i) {
        if (allocations[i].address != (uint64_t)address) continue;
        if (((FreePages)boot->page_services[3])((uint64_t)address, allocations[i].pages)) return -1;
        allocations[i] = allocations[--allocation_count];
        return 0;
    }
    return -1;
}

#ifdef TEZZ_AB
#include "uefi_update.h"
#endif
int64_t efi_boot_selection(int64_t address) {
#ifdef TEZZ_AB
    memcpy((void *)(uintptr_t)address,&selection,sizeof selection);
#else
    memset((void *)(uintptr_t)address,0,48);
#endif
    return 0;
}
int64_t efi_read_kernel(int64_t address, int64_t capacity, int64_t mode) {
#ifdef TEZZ_AB
    if (!mode) {
        size_t n=choose_update((void *)(uintptr_t)address,(size_t)capacity);
        if (n) return (int64_t)n;
    }
#endif
#ifdef TEZZ_EFI_EMBED_KERNEL
    size_t bytes = (uintptr_t)tezz_kernel_end - (uintptr_t)tezz_kernel_start;
    if (bytes < 64 || bytes >= (size_t)capacity) return -1;
    memcpy((void *)(uintptr_t)address, tezz_kernel_start, bytes);
    return (int64_t)bytes;
#else
    EfiLoadedImage *loaded;
    EfiVolume *volume;
    EfiFile *root, *file;
    size_t bytes = (size_t)capacity;
    if (boot->handle_protocol(image, &loaded_id, (void **)&loaded) ||
        boot->handle_protocol(loaded->device, &volume_id, (void **)&volume) ||
        volume->open_volume(volume, &root)) return -1;
    EfiStatus status = root->open(root, &file, kernel_name, 1, 0);
    if (!status) {
        status = file->read(file, &bytes, (void *)(uintptr_t)address);
        file->close(file);
    }
    root->close(root);
    return status || bytes >= (size_t)capacity ? -1 : (int64_t)bytes;
#endif
}

int64_t efi_copy(int64_t destination, int64_t source, int64_t bytes) {
    memcpy((void *)(uintptr_t)destination, (const void *)(uintptr_t)source, (size_t)bytes);
    return 0;
}

static uint64_t channel(uint32_t mask) {
    if (!mask) return 0;
    unsigned shift = 0, bits = 0;
    while (!(mask & 1)) { ++shift; mask >>= 1; }
    while (mask & 1) { ++bits; mask >>= 1; }
    return mask || bits > 16 ? 0 : bits | ((uint64_t)shift << 8);
}

static uint64_t pixel_format(const EfiGopInfo *info) {
    if (info->format == 0) return UINT64_C(0x10080808000801);
    if (info->format == 1) return UINT64_C(0x00080808100801);
    if (info->format != 2 || (info->red & info->green) || (info->red & info->blue) ||
        (info->green & info->blue)) return 0;
    uint64_t red = channel(info->red), green = channel(info->green), blue = channel(info->blue);
    return red && green && blue ? 1 | (red << 8) | (green << 24) | (blue << 40) : 0;
}

static int supported(const EfiGopInfo *info, size_t size) {
    return info && size >= sizeof(*info) && pixel_format(info) &&
        info->width >= 320 && info->width <= 3840 &&
        info->height >= 240 && info->height <= 2160 &&
        info->pixels_per_line >= info->width && info->pixels_per_line <= 8192;
}

static int read_display(EfiGop *gop, int64_t *out) {
    EfiGopMode *mode = gop->mode;
    if (!mode || !supported(mode->info, mode->info_bytes)) return -1;
    const EfiGopInfo *info = mode->info;
    if (!mode->framebuffer || (mode->framebuffer & 3)) return -1;
    size_t pitch = (size_t)info->pixels_per_line * 4;
    uint64_t format = pixel_format(info);
    if (!format || pitch * info->height > mode->framebuffer_bytes) return -1;
    out[0] = (int64_t)mode->framebuffer;
    out[1] = info->width;
    out[2] = info->height;
    out[3] = (int64_t)pitch;
    out[4] = (int64_t)format;
    return 0;
}

// Prefer the GOP associated with the firmware console on multi-output laptops.
// Preserve a working panel mode. Recovery tries a smaller mode first.
static int select_display(EfiGop *gop, int64_t *out, int recovery) {
    if (!gop || !gop->mode) return -1;
    // Some GOPs advertise a tightly packed 1366-wide mode but scan out
    // 1360 pixels per line. Prefer an aligned mode over guessing the stride.
    // Keep padded panel modes and fall back to the original if necessary.
    if (!read_display(gop, out) && !recovery && out[1] >= 800 && out[2] >= 600 &&
        out[1] <= 1920 && out[2] <= 1200 && !(out[3] & 31)) return 0;
    const uint32_t targets[][2] = {{1280,800},{1024,768},{800,600},{1280,720},{1366,768}};
    uint32_t limit = gop->mode->max;
    if (limit > 512) limit = 512;
    uint32_t candidate[6];
    for (unsigned j = 0; j < 6; ++j) candidate[j] = limit;
    for (uint32_t m = 0; m < limit; ++m) {
        size_t size = 0;
        EfiGopInfo *info = 0;
        if (gop->query(gop,m,&size,&info)) continue;
        if (supported(info,size) && !(info->pixels_per_line & 7)) {
            unsigned j = 0;
            while (j < 5 && (info->width != targets[j][0] || info->height != targets[j][1])) ++j;
            if (candidate[j] == limit) candidate[j] = m;
        }
        if (info) boot->free_pool(info);
    }
    const unsigned order[] = {1,2,0,3,4,5};
    for (unsigned j = 0; j < 6; ++j) {
        uint32_t m = candidate[recovery ? order[j] : j];
        if (m < limit && !gop->set(gop,m) && !read_display(gop,out)) return 0;
    }
    return read_display(gop,out);
}

int64_t efi_framebuffer(int64_t *out, int64_t recovery) {
    EfiGop *gop = 0;
    if (output_handle && !boot->handle_protocol(output_handle,&gop_id,(void **)&gop) &&
        !select_display(gop,out,recovery != 0)) return 0;
    EfiGop *fallback = 0;
    if (boot->locate_protocol(&gop_id,0,(void **)&fallback) || fallback == gop) return -1;
    return select_display(fallback,out,recovery != 0);
}

int64_t efi_memory_map(int64_t address, int64_t capacity, int64_t *out) {
    size_t bytes = (size_t)capacity, key, stride;
    uint32_t version;
    if (boot->get_memory_map(&bytes, (void *)(uintptr_t)address, &key, &stride, &version) ||
        version != 1 || stride < 40 || bytes > (size_t)capacity || bytes % stride) return -1;
    out[0] = (int64_t)key;
    out[1] = (int64_t)(bytes / stride);
    out[2] = (int64_t)stride;
    return 0;
}

int64_t efi_leave(int64_t key) {
    exit_attempted = 1;
    EfiStatus status = boot->exit_boot_services(image, (size_t)key);
    if (status == EFI_INVALID_PARAMETER) return -2;
    return status ? -1 : 0;
}

/* ACPI 6.6 §5.2.5.2. Return only the physical address of the published
   root. The kernel validates the memory type, lengths and checksums. */
int64_t efi_rsdp(void) {
    static const EfiGuid ids[] = {
        {0x8868e871,0xe4f1,0x11d3,{0xbc,0x22,0x00,0x80,0xc7,0x3c,0x88,0x81}},
        {0xeb9d2d30,0x2d88,0x11d3,{0x9a,0x16,0x00,0x90,0x27,0x3f,0xc1,0x4d}}
    };
    if (!firmware->tables || firmware->table_count > 4096) return 0;
    for (size_t k = 0; k < 2; ++k) {
        for (size_t i = 0; i < firmware->table_count; ++i) {
            const EfiConfigEntry *e = &firmware->tables[i];
            size_t j = 0;
            while (j < sizeof(EfiGuid) &&
                   ((const uint8_t *)&e->guid)[j] == ((const uint8_t *)&ids[k])[j]) ++j;
            if (j == sizeof(EfiGuid) && e->table) return (int64_t)(uintptr_t)e->table;
        }
    }
    return 0;
}

/* PI SMBIOS GetNext, filtered by Portable Battery (type 22).
   Consume this record before ExitBootServices. Never pass it to the kernel. */
int64_t efi_portable_battery(void) {
    static const EfiGuid guid = {0x03583ff6,0xcb36,0x4940,{0x94,0x7e,0xb9,0xb3,0x9f,0x4a,0xfa,0xf7}};
    typedef struct Smbios Smbios;
    struct Smbios {
        EfiReserved add, update, remove;
        EfiStatus (*next)(Smbios *, uint16_t *, uint8_t *, const uint8_t **, EfiHandle *);
    };
    Smbios *s = 0;
    uint16_t handle = 0xfffe;
    uint8_t type = 22;
    const uint8_t *record = 0;
    if (!boot->locate_protocol || boot->locate_protocol(&guid,0,(void **)&s) ||
        !s || !s->next || s->next(s,&handle,&type,&record,0) ||
        !record || record[0] != 22 || record[1] < 16) return 0;
    return (int64_t)(uintptr_t)record;
}

/* Optional EFI_BATTERY_CHARGING_PROTOCOL. Copy only the state of
   charge, never a firmware pointer, across ExitBootServices. */
int64_t efi_battery(void) {
    static const EfiGuid guid = {0x840cb643,0x8198,0x428a,{0xa8,0xb3,0xa0,0x72,0xce,0x57,0xcd,0xb9}};
    typedef struct Charging Charging;
    struct Charging {
        EfiStatus (*status)(Charging *, uint32_t *, uint32_t *, int32_t *);
        EfiReserved charge;
        uint32_t revision;
    };
    Charging *battery = 0;
    uint32_t soc = 101, capacity = 0;
    int32_t current = 0;
    if (!boot->locate_protocol || boot->locate_protocol(&guid,0,(void **)&battery) ||
        !battery || !battery->status || battery->revision < 0x10001 ||
        battery->status(battery,&soc,&capacity,&current) || soc > 100) return 0;
    return 1 + soc;
}

int64_t efi_trampoline(void) {
    return (int64_t)(uintptr_t)tezz_switch_vector;
}

int64_t efi_enter(int64_t trampoline, int64_t root, int64_t entry, int64_t info) {
    ((void (*)(int64_t, int64_t, int64_t))(uintptr_t)trampoline)(root, entry, info);
    __builtin_unreachable();
}

EfiStatus tezz_efi_entry(EfiHandle handle, EfiSystemTable *system) {
    uint64_t cr4;
    __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
    if (cr4 & (1u << 12)) return EFI_UNSUPPORTED;
    image = handle;
    firmware = system;
    boot = system->boot;
    console = system->output;
    keyboard = system->input;
    output_handle = system->output_handle;
    allocation_count = 0;
    exit_attempted = 0;
    boot->set_watchdog_timer(0, 0, 0, 0);
    efi_message("TEZZOS UEFI loader");
    RuntimeServices *runtime = system->runtime_services;
    uint8_t secure = 0;
    size_t size = sizeof(secure);
    EfiStatus secure_status = runtime->get_variable(secure_name, &global_id, 0, &size, &secure);
    if (secure_status == 0 && size == sizeof(secure) && secure == 1) {
        efi_message("TEZZOS: UEFI Secure Boot active");
#ifndef TEZZ_EFI_EMBED_KERNEL
        efi_message("TEZZOS: Secure Boot requires a signed loader with an embedded kernel");
        return EFI_ERROR(26);
#endif
    }
    tezz_uefi_main();
    if (!exit_attempted) {
        boot->stall(7000000);
        while (allocation_count) {
            --allocation_count;
            ((FreePages)boot->page_services[3])(allocations[allocation_count].address,
                                                allocations[allocation_count].pages);
        }
    }
    return EFI_ERROR(1);
}
