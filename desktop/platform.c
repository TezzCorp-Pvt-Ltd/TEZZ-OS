#include "gui_scanout.h"
#include "gui_surface_heap.h"

#define NOVA_ABI __attribute__((ms_abi))

/* The assembly kernel uses Win64 calls and eight-byte Tezz integers. */
extern const struct {
    int64_t memory_fields[6];
    uint64_t address, width, height, pitch, bpp, format;
} g_bootinfo;
extern int64_t NOVA_ABI pmem__alloc_n(int64_t);
extern int64_t NOVA_ABI pmem__free_n(int64_t, int64_t);
extern int64_t NOVA_ABI vmem__phys_to_virt(int64_t);
extern int64_t NOVA_ABI pit__uptime_ms(void);
extern int64_t NOVA_ABI pit__irq_ticks(void);
extern int64_t NOVA_ABI pit__idle(void);
extern int64_t NOVA_ABI ps2__irq_count(void);
extern int64_t NOVA_ABI keyboard__get_modifiers(void);
extern int64_t NOVA_ABI keyboard__has_event(void);
extern int64_t NOVA_ABI mouse__has_event(void);
extern int64_t NOVA_ABI mouse__pixel_x(void);
extern int64_t NOVA_ABI mouse__pixel_y(void);
extern int64_t NOVA_ABI mouse__buttons(void);
extern int64_t NOVA_ABI serial__log(const char *, const char *);
extern int64_t NOVA_ABI vfs__vfs_write_file(const char *, const char *);
extern const char *NOVA_ABI vfs__vfs_read_file(const char *);
extern int64_t NOVA_ABI vfs__volume_status(void);
extern int64_t NOVA_ABI vfs__sync(void);
extern int nova_desktop_main(void);

typedef struct { int64_t key, modifiers, pressed, raw; } Key;
typedef struct { int64_t x, y, dx, dy, buttons, wheel, moved, px, py; } Mouse;
typedef struct { int64_t kind, key, x, y, buttons, modifiers, data; } Event;
extern int64_t NOVA_ABI keyboard__read_event(Key *);
extern int64_t NOVA_ABI mouse__read_event(Mouse *);

enum { KEY = 1, POINTER = 2, BUTTON = 3, SCROLL = 7, TEXT = 9, KEY_UP = 10 };
enum { PAGE = 4096, ARENA = 2 * 1024 * 1024, CURSOR_W = 11, CURSOR_H = 16 };
typedef struct { unsigned bits, shift; uint32_t max; } Channel;
static Channel red, green, blue;
static TnGuiScanout scanout;
static uint32_t *backbuffer;
static int mouse_x, mouse_y, buttons, shown_x, shown_y, pointer_drawn, repaint_pointer;
static Event pending[5];
static unsigned first, last, input_turn;

static Channel channel(unsigned byte){
    unsigned bits = (g_bootinfo.format >> (byte * 8)) & 255u;
    unsigned shift = (g_bootinfo.format >> ((byte + 1) * 8)) & 255u;
    if(bits == 0 || bits > 16 || shift > 32 - bits) return (Channel){0};
    return (Channel){bits, shift, (1u << bits) - 1u};
}

int64_t nova_framebuffer_ready(void){
    if(scanout.pixels) return 1;
    if((g_bootinfo.format & 255u) != 1 || g_bootinfo.bpp != 32 ||
       g_bootinfo.width < 320 || g_bootinfo.width > 4096 ||
       g_bootinfo.height < 240 || g_bootinfo.height > 4096 ||
       g_bootinfo.pitch > 32768) return 0;
    red = channel(1);
    green = channel(3);
    blue = channel(5);
    TnGuiScanout mode = {
        (void *)(uintptr_t)g_bootinfo.address, g_bootinfo.pitch * g_bootinfo.height,
        g_bootinfo.pitch, (unsigned)g_bootinfo.width, (unsigned)g_bootinfo.height,
        red.max << red.shift, green.max << green.shift, blue.max << blue.shift
    };
    if(!tn_gui_scanout_valid(&mode)) return 0;
    scanout = mode;
    return 1;
}

static uint32_t pack(uint32_t value, Channel c){
    if(c.bits == 8) return value << c.shift;
    return ((value * c.max + 127u) / 255u) << c.shift;
}

int64_t NOVA_ABI nova_console_color(int64_t color){
    uint32_t pixel = (uint32_t)color;
    if(scanout.red == 0xff0000 && scanout.green == 0xff00 && scanout.blue == 0xff)
        return pixel;
    return pack((pixel >> 16) & 255u, red) | pack((pixel >> 8) & 255u, green) |
           pack(pixel & 255u, blue);
}

static int bound(int64_t value, unsigned limit){
    return value < 0 ? 0 : value >= limit ? (int)limit - 1 : (int)value;
}

static void queue_event(int kind, int key, int mods, int data){
    pending[last++] = (Event){kind, key, mouse_x, mouse_y, buttons, mods, data};
}

static int virtual_key(int64_t key){
    static const uint8_t extended[] = {38, 40, 37, 39, 36, 35, 33, 34, 45, 46};
    if(key >= 0x110 && key <= 0x119) return extended[key - 0x110];
    if(key >= 0x100 && key <= 0x10b) return 112 + (int)(key - 0x100);
    if(key >= 'a' && key <= 'z') return (int)key - 'a' + 'A';
    return key > 0 && key <= 127 ? (int)key : 0;
}

static void queue_key(const Key *key){
    int code = virtual_key(key->key);
    int mods = (int)key->modifiers & 7;
    if(code) queue_event(key->pressed ? KEY : KEY_UP, code, mods, 0);
    if(key->pressed && !(mods & 6) && key->key >= 32 && key->key < 127)
        queue_event(TEXT, (int)key->key, mods, 0);
}

static void queue_mouse(const Mouse *event){
    int x = bound(event->px, scanout.width);
    int y = bound(event->py, scanout.height);
    int mods = (int)keyboard__get_modifiers() & 7;
    if(x != mouse_x || y != mouse_y){
        mouse_x = x;
        mouse_y = y;
        queue_event(POINTER, 0, mods, 0);
    }
    for(int mask = 1; mask <= 4; mask <<= 1){
        if((buttons ^ event->buttons) & mask){
            buttons ^= mask;
            queue_event(BUTTON, mask, mods, 0);
        }
    }
    if(event->wheel) queue_event(SCROLL, 0, mods, (int)event->wheel * 120);
}

int64_t nova_desktop_poll(uintptr_t result){
    if(!result) return -1;
    if(first == last){
        first = last = 0;
        /* Alternate between devices when both have data. */
        for(unsigned attempt = 0; attempt < 2 && !last; ++attempt){
            if(input_turn++ & 1){
                Mouse mouse;
                if(mouse__has_event() && mouse__read_event(&mouse) == 0) queue_mouse(&mouse);
            }else{
                Key key;
                if(keyboard__has_event() && keyboard__read_event(&key) == 0) queue_key(&key);
            }
        }
    }
    if(first == last) return 0;
    *(Event *)result = pending[first++];
    return 1;
}

int64_t nova_desktop_surface(uintptr_t result){
    if(!backbuffer || !result) return -1;
    int64_t *fields = (int64_t *)result;
    fields[0] = (uintptr_t)backbuffer;
    fields[1] = scanout.width;
    fields[2] = scanout.height;
    fields[3] = scanout.width * 4;
    fields[4] = scanout.width * scanout.height * 4;
    return 0;
}

int64_t nova_desktop_allocate(int64_t width, int64_t height, uintptr_t result){
    if(!result || width <= 0 || height <= 0 || width > scanout.width || height > scanout.height) return -1;
    size_t bytes = (size_t)width * height * 4;
    int64_t pages = (bytes + PAGE - 1) / PAGE;
    int64_t physical = pmem__alloc_n(pages);
    if(physical < 0) return -1;
    int64_t *allocation = (int64_t *)result;
    allocation[0] = vmem__phys_to_virt(physical);
    allocation[1] = physical;
    return 0;
}

void nova_desktop_free(int64_t physical, int64_t width, int64_t height){
    size_t bytes = (size_t)width * height * 4;
    pmem__free_n(physical,(bytes + PAGE - 1) / PAGE);
}

static int blit(unsigned x, unsigned y, unsigned width, unsigned height){
    size_t offset = (size_t)y * scanout.width + x;
    return tn_gui_scanout_blit(&scanout, backbuffer + offset,
        (scanout.width * scanout.height - offset) * 4, scanout.width * 4, x, y, width, height);
}

int64_t nova_desktop_present(int64_t x, int64_t y, int64_t width, int64_t height){
    if(x < 0 || y < 0 || x >= scanout.width || y >= scanout.height || width <= 0 || height <= 0 ||
       width > scanout.width - x || height > scanout.height - y) return -1;
    if(pointer_drawn && x < shown_x + CURSOR_W && shown_x < x + width &&
       y < shown_y + CURSOR_H && shown_y < y + height) repaint_pointer = 1;
    return blit((unsigned)x, (unsigned)y, (unsigned)width, (unsigned)height);
}

int64_t nova_desktop_pointer(void){
    if(!repaint_pointer && pointer_drawn && shown_x == mouse_x && shown_y == mouse_y) return 0;
    if(pointer_drawn && (shown_x != mouse_x || shown_y != mouse_y)){
        unsigned width = scanout.width - shown_x, height = scanout.height - shown_y;
        if(blit(shown_x, shown_y, width < CURSOR_W ? width : CURSOR_W,
                height < CURSOR_H ? height : CURSOR_H)) return -1;
    }
    static const char cursor[CURSOR_H][CURSOR_W + 1] = {
        "o", "oo", "oxo", "oxxo", "oxxxo", "oxxxxo", "oxxxxxo", "oxxxxxxo",
        "oxxxxxxxo", "oxxxxxxxxxo", "oxxxxxoooo", "oxooxxo", "oo oxxo", "o   oxxo",
        "    oxxo", "     oo"
    };
    uint32_t white = scanout.red | scanout.green | scanout.blue;
    for(int row = 0; row < CURSOR_H && mouse_y + row < (int)scanout.height; ++row){
        volatile uint32_t *dst = (volatile uint32_t *)((char *)scanout.pixels +
                                  (size_t)(mouse_y + row) * scanout.pitch) + mouse_x;
        for(int col = 0; cursor[row][col] && mouse_x + col < (int)scanout.width; ++col){
            char pixel = cursor[row][col];
            if(pixel != ' ') dst[col] = pixel == 'x' ? white : 0;
        }
    }
    shown_x = mouse_x;
    shown_y = mouse_y;
    pointer_drawn = 1;
    repaint_pointer = 0;
    return 0;
}

int64_t nova_desktop_micros(void){ return pit__uptime_ms() * 1000; }

void nova_desktop_wait(int64_t timeout){
    if(timeout != 0) pit__idle();
}

const char *nova_desktop_read(void){ return vfs__vfs_read_file("/home/desktop-note.txt"); }

int64_t nova_desktop_save(const char *text){
    int64_t bytes = vfs__vfs_write_file("/home/desktop-note.txt", text);
    if(bytes < 0) return bytes;
    int64_t storage = vfs__volume_status();
    if(storage < 0 || (storage == 1 && vfs__sync() != 0)) return -1;
    return bytes;
}

int64_t nova_desktop_run(void){
    if(!scanout.pixels || backbuffer) return -1;
    size_t screen_bytes = (size_t)scanout.width * scanout.height * 4;
    size_t screen_pages = (screen_bytes + PAGE - 1) / PAGE;
    size_t pages = screen_pages + ARENA / PAGE;
    int64_t physical = pmem__alloc_n(pages);
    if(physical < 0) return -2;
    void *storage = (void *)(uintptr_t)vmem__phys_to_virt(physical);
    if(tn_gui_surface_heap_install((char *)storage + screen_pages * PAGE, ARENA)){
        pmem__free_n(physical, pages);
        return -2;
    }
    backbuffer = storage;
    first = last = input_turn = 0;
    pointer_drawn = repaint_pointer = 0;
    mouse_x = bound(mouse__pixel_x(), scanout.width);
    mouse_y = bound(mouse__pixel_y(), scanout.height);
    buttons = (int)mouse__buttons() & 7;
    int64_t timer_irqs = pit__irq_ticks();
    int64_t ps2_irqs = ps2__irq_count();
    serial__log("Desktop", "Session starting");
    int status = nova_desktop_main();
    backbuffer = 0;
    if(tn_gui_surface_heap_reset()){
        serial__log("Desktop", "GUI arena still has allocations");
        return -3;
    }
    if(pmem__free_n(physical, pages)) return -4;
    if(pit__irq_ticks() > timer_irqs) serial__log("IRQ", "PIT woke the desktop");
    if(ps2__irq_count() > ps2_irqs) serial__log("IRQ", "i8042 delivered desktop input");
    serial__log("Desktop", status ? "Session failed" : "Returned to shell");
    return status;
}

_Noreturn void tn_hw_finish(int64_t code){
    (void)code;
    serial__log("PANIC", "Freestanding runtime stopped");
    for(;;) __asm__ volatile("cli; hlt" ::: "memory");
}
