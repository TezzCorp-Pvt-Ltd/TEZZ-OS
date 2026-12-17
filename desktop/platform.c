#include "gui_scanout.h"
#include "gui_surface_heap.h"

#define TEZZ_ABI __attribute__((ms_abi))

/* The assembly kernel uses Win64 calls and eight-byte Tezz integers. */
extern const struct {
    int64_t memory_fields[6];
    uint64_t address, width, height, pitch, bpp, format, boot_mode, loader;
} g_bootinfo;
extern int64_t TEZZ_ABI pmem__alloc_pages(int64_t);
extern int64_t TEZZ_ABI pmem__free_n(int64_t, int64_t);
extern int64_t TEZZ_ABI vmem__phys_to_virt(int64_t);
extern int64_t TEZZ_ABI pit__uptime_ms(void);
extern int64_t TEZZ_ABI pit__irq_ticks(void);
extern int64_t TEZZ_ABI pit__idle(void);
extern int64_t TEZZ_ABI ps2__irq_count(void);
extern int64_t TEZZ_ABI keyboard__get_modifiers(void);
extern int64_t TEZZ_ABI keyboard__has_event(void);
extern int64_t TEZZ_ABI mouse__has_event(void);
extern int64_t TEZZ_ABI mouse__pixel_x(void);
extern int64_t TEZZ_ABI mouse__pixel_y(void);
extern int64_t TEZZ_ABI mouse__buttons(void);
extern int64_t TEZZ_ABI serial__log(const char *, const char *);
extern int64_t TEZZ_ABI vfs__vfs_write_file(const char *, const char *);
extern const char *TEZZ_ABI vfs__vfs_read_file(const char *);
extern int64_t TEZZ_ABI vfs__vfs_mkdir(const char *);
extern int64_t TEZZ_ABI vfs__vfs_remove(const char *);
extern int64_t TEZZ_ABI vfs__vfs_resolve_path(const char *);
extern int64_t TEZZ_ABI vfs__node_first_child(int64_t);
extern int64_t TEZZ_ABI vfs__node_next_sibling(int64_t);
extern const char *TEZZ_ABI vfs__node_name(int64_t);
extern int64_t TEZZ_ABI vfs__node_type(int64_t);
extern int64_t TEZZ_ABI vfs__readable_file(int64_t);
extern int64_t TEZZ_ABI vfs__node_size(int64_t);
extern int64_t TEZZ_ABI vfs__node_parent(int64_t);
extern int64_t TEZZ_ABI vfs__vfs_is_readonly(int64_t);
extern int64_t TEZZ_ABI vfs__volume_status(void);
extern int64_t TEZZ_ABI vfs__sync(void);
extern int tezz_desktop_main(void);
extern int64_t TEZZ_ABI fb__init(int64_t,int64_t,int64_t,int64_t,int64_t);

typedef struct { int64_t key, modifiers, pressed, raw; } Key;
typedef struct { int64_t x, y, dx, dy, buttons, wheel, moved, px, py; } Mouse;
typedef struct { int64_t kind, key, x, y, buttons, modifiers, data; } Event;
extern int64_t TEZZ_ABI keyboard__read_event(Key *);
extern int64_t TEZZ_ABI mouse__read_event(Mouse *);

enum { KEY = 1, POINTER = 2, BUTTON = 3, SCROLL = 7, TEXT = 9, KEY_UP = 10 };
enum { PAGE = 4096, ARENA = 8 * 1024 * 1024, CURSOR_W = 15, CURSOR_H = 22 };
typedef struct { unsigned bits, shift; uint32_t max; } Channel;
static Channel red, green, blue;
static TnGuiScanout scanout;
static uint32_t *backbuffer, *wallpaper, *presented;
static int shadow_ready;
static uint64_t pixels_requested, pixels_written;
static void render_wallpaper(void);
static int mouse_x, mouse_y, buttons, shown_x, shown_y, pointer_drawn, repaint_pointer;
static Event pending[5];
static unsigned first, last, input_turn;

static Channel channel(unsigned byte){
    unsigned bits = (g_bootinfo.format >> (byte * 8)) & 255u;
    unsigned shift = (g_bootinfo.format >> ((byte + 1) * 8)) & 255u;
    if(bits == 0 || bits > 16 || shift > 32 - bits) return (Channel){0};
    return (Channel){bits, shift, (1u << bits) - 1u};
}

int64_t tezz_framebuffer_ready(void){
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

int64_t TEZZ_ABI tezz_console_color(int64_t color){
    uint32_t pixel = (uint32_t)color;
    if(backbuffer) return pixel;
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
    if(code) queue_event(key->pressed ? KEY : KEY_UP, code, mods, (int)key->key);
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

int64_t tezz_desktop_poll(uintptr_t result){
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

int64_t tezz_desktop_surface(uintptr_t result){
    if(!backbuffer || !result) return -1;
    int64_t *fields = (int64_t *)result;
    fields[0] = (uintptr_t)backbuffer;
    fields[1] = scanout.width;
    fields[2] = scanout.height;
    fields[3] = scanout.width * 4;
    fields[4] = scanout.width * scanout.height * 4;
    return 0;
}

int64_t tezz_desktop_allocate(int64_t width, int64_t height, uintptr_t result){
    if(!result || width <= 0 || height <= 0 || width > scanout.width || height > scanout.height) return -1;
    size_t bytes = (size_t)width * height * 4;
    int64_t pages = (bytes + PAGE - 1) / PAGE;
    int64_t physical = pmem__alloc_pages(pages);
    if(physical < 0) return -1;
    int64_t *allocation = (int64_t *)result;
    allocation[0] = vmem__phys_to_virt(physical);
    allocation[1] = physical;
    return 0;
}

void tezz_desktop_free(int64_t physical, int64_t width, int64_t height){
    size_t bytes = (size_t)width * height * 4;
    pmem__free_n(physical,(bytes + PAGE - 1) / PAGE);
}

int64_t TEZZ_ABI tezz_paint_pixels(int64_t written){
    return written ? pixels_written : pixels_requested;
}

/* Compare in ordinary RAM. GOP memory is uncached on many laptops. Write
 * only changed 16-pixel spans, without ever reading from the display. */
static unsigned luminance=100;
static void present_xrgb(unsigned x, unsigned y, unsigned w, unsigned h){
    typedef uint32_t Pixels __attribute__((vector_size(16), aligned(1), may_alias));
    for(unsigned row = 0; row < h; ++row){
        size_t offset = (size_t)(y + row) * scanout.width + x;
        uint32_t *src = backbuffer + offset;
        uint32_t *old = presented + offset;
        volatile uint32_t *dst = (volatile uint32_t *)((char *)scanout.pixels +
                                    (y + row) * scanout.pitch) + x;
        for(unsigned start = 0; start < w; start += 16){
            unsigned end = w - start < 16 ? w : start + 16;
            unsigned i = start;
            if(shadow_ready){
                while(i < end && old[i] == src[i]) ++i;
                while(end > i && old[end-1] == src[end-1]) --end;
            }
            pixels_written += end - i;
            if(luminance!=100){
                for(;i<end;i++){
                    uint32_t p=old[i]=src[i];
                    dst[i]=((((p>>16)&255)*luminance/100)<<16) |
                           ((((p>>8)&255)*luminance/100)<<8) | ((p&255)*luminance/100);
                }
                continue;
            }
            for(; i + 4 <= end; i += 4){
                Pixels p = *(const Pixels *)(src+i);
                *(Pixels *)(old+i) = p;
                *(volatile Pixels *)(dst+i) = p;
            }
            for(; i < end; ++i) dst[i] = old[i] = src[i];
        }
    }
    if(w == scanout.width && h == scanout.height) shadow_ready = 1;
}

// Scale output only. A dimmed copy must never become the next source frame.
static int blit(unsigned x, unsigned y, unsigned width, unsigned height){
    size_t offset = (size_t)y * scanout.width + x;
    if(luminance!=100){
        for(unsigned row=0;row<height;row++){
            volatile uint32_t *dst=(volatile uint32_t *)((char *)scanout.pixels+(y+row)*scanout.pitch)+x;
            for(unsigned col=0;col<width;col++){
                uint32_t p=backbuffer[offset+col];
                dst[col]=pack(((p>>16)&255)*luminance/100,red) |
                         pack(((p>>8)&255)*luminance/100,green) | pack((p&255)*luminance/100,blue);
            }
            offset+=scanout.width;
        }
        return 0;
    }
    return tn_gui_scanout_blit(&scanout, backbuffer + offset,
        (scanout.width * scanout.height - offset) * 4, scanout.width * 4, x, y, width, height);
}

int64_t tezz_desktop_present(int64_t x, int64_t y, int64_t width, int64_t height){
    if(x < 0 || y < 0 || x >= scanout.width || y >= scanout.height || width <= 0 || height <= 0 ||
       width > scanout.width - x || height > scanout.height - y) return -1;
    if(pointer_drawn && x < shown_x + CURSOR_W && shown_x < x + width &&
       y < shown_y + CURSOR_H && shown_y < y + height) repaint_pointer = 1;
    pixels_requested += width * height;
    if(presented){
        present_xrgb(x,y,width,height);
        return 0;
    }
    pixels_written += width * height;
    return blit((unsigned)x, (unsigned)y, (unsigned)width, (unsigned)height);
}

extern const char *TEZZ_ABI fb__pointer_sprite(void);

int64_t tezz_desktop_pointer(void){
    if(!pointer_drawn) serial__log("Desktop", "First frame");
    if(!repaint_pointer && pointer_drawn && shown_x == mouse_x && shown_y == mouse_y) return 0;
    if(pointer_drawn && (shown_x != mouse_x || shown_y != mouse_y)){
        unsigned width = scanout.width - shown_x, height = scanout.height - shown_y;
        if(blit(shown_x, shown_y, width < CURSOR_W ? width : CURSOR_W,
                height < CURSOR_H ? height : CURSOR_H)) return -1;
    }
    const char *cursor = fb__pointer_sprite();
    uint32_t white = scanout.red | scanout.green | scanout.blue;
    for(int row = 0; row < CURSOR_H && mouse_y + row < (int)scanout.height; ++row){
        volatile uint32_t *dst = (volatile uint32_t *)((char *)scanout.pixels +
                                  (size_t)(mouse_y + row) * scanout.pitch) + mouse_x;
        for(int col = 0; col < CURSOR_W && mouse_x + col < (int)scanout.width; ++col){
            char pixel = cursor[row * CURSOR_W + col];
            if(pixel != ' ') dst[col] = pixel == 'w' ? white : 0;
        }
    }
    shown_x = mouse_x;
    shown_y = mouse_y;
    pointer_drawn = 1;
    repaint_pointer = 0;
    return 0;
}

int64_t tezz_dim(int64_t value){
    if(!backbuffer || value<30 || value>100) return -1;
    luminance=(unsigned)value;
    shadow_ready=0;
    return tezz_desktop_present(0,0,scanout.width,scanout.height);
}

extern int64_t TEZZ_ABI sys_inb(int64_t);
extern int64_t TEZZ_ABI sys_outb(int64_t,int64_t);
static int64_t tone_end;
static void stop_tone(void){
    if(tone_end) sys_outb(0x61,sys_inb(0x61)&~3);
    tone_end=0;
}
int64_t tezz_tone(void){
    int state=sys_inb(0x61);
    if(tone_end || (state&3)) return -1;
    // PIT channel 2, 880 Hz. Leave the system timer on channel 0 alone.
    sys_outb(0x43,0xb6);
    sys_outb(0x42,1356&255);
    sys_outb(0x42,1356>>8);
    sys_outb(0x61,state|3);
    tone_end=pit__uptime_ms()+140;
    return 0;
}
int64_t tezz_desktop_micros(void){
    int64_t now=pit__uptime_ms();
    if(tone_end && now>=tone_end) stop_tone();
    return now*1000;
}

void tezz_desktop_wait(int64_t timeout){
    if(timeout != 0) pit__idle();
}

extern int64_t TEZZ_ABI vfs__vfs_copy(const char *,const char *);
extern int64_t TEZZ_ABI vfs__vfs_move(const char *,const char *);
int64_t tezz_fs_transfer(const char *src,const char *dst,int64_t move){
    if(vfs__vfs_resolve_path(dst)>=0) return -1;
    return move ? vfs__vfs_move(src,dst) : vfs__vfs_copy(src,dst);
}
int64_t tezz_fs_write(const char *path,const char *text){
    return vfs__vfs_write_file(path,text);
}

int64_t tezz_desktop_run(void){
    if(!scanout.pixels || backbuffer) return -1;
    size_t screen_bytes = (size_t)scanout.width * scanout.height * 4;
    size_t screen_pages = (screen_bytes + PAGE - 1) / PAGE;
    size_t pages = 2 * screen_pages + ARENA / PAGE;
    int64_t physical = pmem__alloc_pages(pages);
    if(physical < 0) return -2;
    void *storage = (void *)(uintptr_t)vmem__phys_to_virt(physical);
    if(tn_gui_surface_heap_install((char *)storage + 2 * screen_pages * PAGE, ARENA)){
        pmem__free_n(physical, pages);
        return -2;
    }
    backbuffer = storage;
    wallpaper = backbuffer + screen_pages * (PAGE / 4);
    // Optional mirror. A low-memory boot keeps the existing blitter.
    int64_t mirror = -1;
    if(scanout.red == 0xff0000 && scanout.green == 0xff00 && scanout.blue == 0xff)
        mirror = pmem__alloc_pages(screen_pages);
    presented = mirror < 0 ? 0 : (uint32_t *)(uintptr_t)vmem__phys_to_virt(mirror);
    pixels_requested = pixels_written = 0;
    shadow_ready = 0;
    render_wallpaper();
    first = last = input_turn = 0;
    pointer_drawn = repaint_pointer = 0;
    mouse_x = bound(mouse__pixel_x(), scanout.width);
    mouse_y = bound(mouse__pixel_y(), scanout.height);
    buttons = (int)mouse__buttons() & 7;
    int64_t timer_irqs = pit__irq_ticks();
    int64_t ps2_irqs = ps2__irq_count();
    serial__log("Desktop", "Session starting");
    luminance=100;
    int status = tezz_desktop_main();
    stop_tone();
    presented = 0;
    if(mirror >= 0) pmem__free_n(mirror,screen_pages);
    backbuffer = 0;
    fb__init(g_bootinfo.address,g_bootinfo.width,g_bootinfo.height,g_bootinfo.pitch,g_bootinfo.bpp);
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

// The compositor owns the pixels. The same TezzShell dispatcher serves
// the window and the fallback console, with the kernel's Win64 calling ABI.
extern int64_t TEZZ_ABI fb__bind_terminal(int64_t,int64_t,int64_t);
extern int64_t TEZZ_ABI fb__clear(void);
extern int64_t TEZZ_ABI fb__cursor_show(void);
extern int64_t TEZZ_ABI fb__cursor_hide(void);
extern int64_t TEZZ_ABI fb__scroll_view(int64_t);
extern int64_t TEZZ_ABI fb__get_scroll_offset(void);
extern int64_t TEZZ_ABI fb__max_scroll(void);
extern int64_t TEZZ_ABI fb__handle_scrollbar_click(int64_t,int64_t);
extern int64_t TEZZ_ABI fb__scrollbar_release(void);
extern int64_t TEZZ_ABI shell__window_key(int64_t,int64_t,int64_t);
extern int64_t TEZZ_ABI shell__begin_window(void);
extern int64_t TEZZ_ABI shell___redraw_input(void);
extern int64_t TEZZ_ABI rtc__snapshot(void), TEZZ_ABI battery__poll(int64_t);
extern int64_t TEZZ_ABI shell___cmd_reboot(void);
extern int64_t TEZZ_ABI tezz_net_info(int64_t);
extern const char *TEZZ_ABI tezz_net_adapter_name(void);
extern int64_t TEZZ_ABI tezz_wifi_info(int64_t);
extern const char *TEZZ_ABI tezz_wifi_name(void);


int64_t tezz_desktop_restart(void){return shell___cmd_reboot();}
int64_t tezz_recovery(void){ return g_bootinfo.boot_mode != 0; }
int64_t tezz_write_preferences(const char *data){
    return vfs__vfs_write_file("/home/.tezz-settings", data);
}
int64_t tezz_storage(void){ return vfs__volume_status(); }
/* The shell uses the kernel ABI. Consume its request in the desktop's
   network service, alongside the panel, without polling the NIC on a key. */
static int wired_request;
int64_t TEZZ_ABI tezz_net_request(int64_t action){
    if(tezz_recovery() || (action != 1 && action != 2 && action != 3)) return -1;
    wired_request = (int)action;
    return 0;
}
int64_t tezz_take_wired_request(void){
    int action = wired_request;
    wired_request = 0;
    return action;
}
int64_t tezz_link(void){ return tezz_net_info(0); }

static void fmt_ip(uint32_t v, char *out) {
    int p = 0;
    for (int s = 24; s >= 0; s -= 8) {
        unsigned b = (v >> s) & 255u;
        if (b >= 100) out[p++] = (char)('0' + b / 100);
        if (b >= 10) out[p++] = (char)('0' + (b / 10) % 10);
        out[p++] = (char)('0' + b % 10);
        if (s > 0) out[p++] = '.';
    }
    out[p] = 0;
}

static void fmt_pci(uint32_t id, char *out) {
    static const char hex[] = "0123456789ABCDEF";
    uint16_t vid = (uint16_t)(id >> 16), did = (uint16_t)(id & 0xFFFFu);
    out[0] = hex[(vid >> 12) & 15]; out[1] = hex[(vid >> 8) & 15];
    out[2] = hex[(vid >> 4) & 15]; out[3] = hex[vid & 15];
    out[4] = ':';
    out[5] = hex[(did >> 12) & 15]; out[6] = hex[(did >> 8) & 15];
    out[7] = hex[(did >> 4) & 15]; out[8] = hex[did & 15];
    out[9] = 0;
}

const char *tezz_net_ip_str(void) { static char b[20]; fmt_ip((uint32_t)tezz_net_info(1), b); return b; }
const char *tezz_net_gw_str(void) { static char b[20]; fmt_ip((uint32_t)tezz_net_info(2), b); return b; }
const char *tezz_net_dns_str(void) { static char b[20]; fmt_ip((uint32_t)tezz_net_info(3), b); return b; }
const char *tezz_net_adapter(void) { return tezz_net_adapter_name(); }
const char *tezz_net_pci_str(void) { static char b[12]; fmt_pci((uint32_t)tezz_net_info(7), b); return b; }
extern int64_t tezz_station_online(void);
const char *TEZZ_ABI tezz_station_address(int64_t field, const uint8_t *mac) {
    if (field == 0 && mac) {
        static const char hex[] = "0123456789ABCDEF";
        static char out[18];
        for (int i = 0; i < 6; ++i) {
            out[3*i] = hex[mac[i] >> 4];
            out[3*i+1] = hex[mac[i] & 15];
            out[3*i+2] = i == 5 ? 0 : ':';
        }
        return out;
    }
    if (!tezz_station_online() || tezz_link() != 3) return "";
    if (field == 1) return tezz_net_ip_str();
    if (field == 2) return tezz_net_gw_str();
    if (field == 3) return tezz_net_dns_str();
    return "";
}
int64_t tezz_wifi_present(void) { return tezz_wifi_info(0); }
extern const char *TEZZ_ABI wireless__wifi_status(void);
extern int64_t TEZZ_ABI wireless__radio_step(int64_t);
extern int64_t TEZZ_ABI wireless__radio_scan(void), TEZZ_ABI wireless__radio_stop(void);
extern int64_t TEZZ_ABI wireless__radio_phase(void);
extern int64_t TEZZ_ABI wireless__scan_count(void);
extern const char *TEZZ_ABI wireless__scan_name(int64_t);
extern int64_t TEZZ_ABI wireless__scan_info(int64_t,int64_t);
extern int64_t TEZZ_ABI iwl_scan__join_channel(int64_t);
extern int64_t TEZZ_ABI tezz_station_generation(void), TEZZ_ABI tezz_station_info(int64_t);
extern int64_t TEZZ_ABI tezz_station_kind(int64_t);
extern int64_t TEZZ_ABI tezz_station_join(int64_t,const uint8_t *,int64_t);

int64_t tezz_wifi_count(void) { return wireless__radio_phase()==201 ? wireless__scan_count() : 0; }
const char *tezz_wifi_ssid(int64_t i) {
    return wireless__scan_name(i < 0 ? tezz_station_info(3) : i);
}
int64_t tezz_wifi_kind(int64_t i) {
    return iwl_scan__join_channel(i) ? tezz_station_kind(i) : -2;
}
int64_t tezz_wifi_signal(int64_t i) { return wireless__scan_info(i,1); }
int64_t tezz_wifi_generation(void) { return tezz_station_generation(); }

/* One transient edit buffer. Only the mask crosses into the desktop
 * renderer. Submission is bound to a scan generation and security type. */
static uint8_t wifi_secret[63];
static unsigned wifi_length;
void tezz_wifi_forget(void) {
    volatile uint8_t *p=wifi_secret;
    for(unsigned i=0;i<sizeof wifi_secret;i++) p[i]=0;
    wifi_length=0;
}
int64_t tezz_wifi_edit(int64_t key) {
    if(key==8) {
        if(wifi_length) wifi_secret[--wifi_length]=0;
    } else if(key>=32 && key<=126) {
        if(wifi_length==sizeof wifi_secret) return -1;
        wifi_secret[wifi_length++]=(uint8_t)key;
    }
    return wifi_length;
}
const char *tezz_wifi_mask(void) {
    static char mask[64];
    for(unsigned i=0;i<wifi_length;i++) mask[i]='*';
    mask[wifi_length]=0;
    return mask+(wifi_length>30 ? wifi_length-30 : 0);
}
int64_t tezz_wifi_submit(int64_t i,int64_t generation,int64_t kind) {
    int64_t rc=-1;
    if(!tezz_recovery() && generation==tezz_station_generation() &&
       i>=0 && i<tezz_wifi_count() && kind>=0 && kind==tezz_wifi_kind(i))
        rc=tezz_station_join(i,wifi_secret,wifi_length);
    tezz_wifi_forget();
    return rc;
}
int64_t tezz_wifi_phase(void){ return wireless__radio_phase(); }
int64_t tezz_wifi_request(int64_t stop){
    if(tezz_recovery()) return -1;
    return stop ? wireless__radio_stop() : wireless__radio_scan();
}
int64_t tezz_wifi_step(int64_t now){ return wireless__radio_step(now); }
const char *tezz_wifi_status(void) { return wireless__wifi_status(); }
const char *tezz_wifi_adapter(void) { return tezz_wifi_name(); }
const char *tezz_wifi_pci_str(void) { static char b[12]; fmt_pci((uint32_t)tezz_wifi_info(1), b); return b; }

/* VFS calling convention adapters for the freestanding TezzNative desktop. */
int64_t tezz_fs_resolve(const char *p){ return vfs__vfs_resolve_path(p); }
int64_t tezz_fs_first(int64_t n){ return vfs__node_first_child(n); }
int64_t tezz_fs_next(int64_t n){ return vfs__node_next_sibling(n); }
const char *tezz_fs_name(int64_t n){ return vfs__node_name(n); }
int64_t tezz_fs_type(int64_t n){ return vfs__node_type(n); }
int64_t tezz_fs_readable(int64_t n){ return vfs__readable_file(n); }
int64_t tezz_fs_size(int64_t n){ return vfs__node_size(n); }
const char *tezz_fs_read(const char *p){ return vfs__vfs_read_file(p); }
int64_t tezz_fs_create(const char *p){ return vfs__vfs_write_file(p,""); }
int64_t tezz_fs_mkdir(const char *p){ return vfs__vfs_mkdir(p); }
int64_t tezz_fs_remove(const char *p){ return vfs__vfs_remove(p); }
int64_t tezz_fs_sync(void){ return vfs__sync(); }

extern int64_t TEZZ_ABI tezz_usb_info(int64_t field);
extern int64_t TEZZ_ABI tezz_usb_import(void);
extern int64_t TEZZ_ABI tezz_phone_import(void);
int64_t tezz_import_phone(void){return tezz_phone_import();}
int64_t tezz_import(void){return tezz_usb_import();}
int64_t tezz_media(void){
    int found=(tezz_usb_info(18)>0?2:0)|(tezz_usb_info(14)?4:0);
    int ports=tezz_usb_info(0);
    for(int i=1;i<=ports;i++){
        int cls=tezz_usb_info(1280+i);
        if(cls==0x080650) found|=1;
        if(cls==0xe00101) found|=8;
    }
    return found;
}
int64_t tezz_phone(void){ return tezz_usb_info(14)==1 ? 1 : tezz_usb_info(18)>0 ? 2 : 0; }
int64_t tezz_calendar(void){ return rtc__snapshot(); }
int64_t tezz_battery(int64_t now){ return battery__poll(now); }
int64_t TEZZ_ABI tezz_glyph(uintptr_t address,int64_t pitch,const uint8_t *mask,
                            uint32_t fg,uint32_t bg,int64_t scale){
    for(int y=0;y<16;y++){
        uint32_t *line=(void*)address;
        for(int x=0;x<8;x++){
            uint32_t color=mask[y]&(128>>x)?fg:bg;
            if(scale==1) line[x]=color;
            else {
                uint32_t *second=(void*)(address+pitch);
                line[2*x]=line[2*x+1]=second[2*x]=second[2*x+1]=color;
            }
        }
        address+=pitch*scale;
    }
    return 0;
}
extern int64_t TEZZ_ABI fb__scroll_edge(uintptr_t, int64_t);
extern int64_t TEZZ_ABI fb__scale(void), TEZZ_ABI fb__cols(void), TEZZ_ABI fb__rows(void);
extern int64_t TEZZ_ABI fb__redraw_view(void);
static int scroll_target, direction, remaining;
static uint32_t *terminal, edge_row[160*16*32];
static int stride;
static void finish_slide(void){
    if(remaining)fb__redraw_view();
    remaining=0;
}
static int64_t next_scroll;
int64_t tezz_terminal_bind(uintptr_t addr,int64_t width,int64_t height,int64_t first_open){
    if(fb__bind_terminal(addr,width,height)<0) return -1;
    stride=width;
    /* Match the padded origin in fb.bind_terminal, including animated scroll. */
    terminal=(uint32_t *)addr+8*stride+8;
    scroll_target=remaining=0;
    if(first_open){
        fb__clear();
        shell__begin_window();
    }else shell___redraw_input();
    fb__cursor_show();
    return 0;
}
int64_t tezz_terminal_input(const Event *e){
    if(e->kind==KEY){
        int sliding=remaining;
        finish_slide();
        fb__cursor_hide();
        int result=shell__window_key(e->data,e->modifiers,sliding);
        scroll_target=fb__get_scroll_offset();
        if(!scroll_target) fb__cursor_show();
        return result;
    }
    if(e->kind==SCROLL){
        scroll_target-=e->data/40;
        if(scroll_target<0)scroll_target=0;
        if(scroll_target>fb__max_scroll())scroll_target=fb__max_scroll();
    }
    if(e->kind==BUTTON || e->kind==POINTER){
        if(!(e->buttons&1))fb__scrollbar_release();
        else if(fb__handle_scrollbar_click(e->x-8,e->y-8)){
            finish_slide();
            scroll_target=fb__get_scroll_offset();
            return 1;
        }
    }
    return 0;
}
// Move only the text columns, in overlap-safe row order. The scrollbar
// and any partial bottom line stay stationary. Catch up on long bursts.
static inline void copy_pixels(uint32_t *dst,const uint32_t *src,size_t n){
    __asm__ volatile("rep movsl":"+D"(dst),"+S"(src),"+c"(n)::"memory");
}
extern int64_t TEZZ_ABI fb__terminal_tick(int64_t);
int64_t tezz_terminal_tick(int64_t focused){
    int delta=scroll_target-fb__get_scroll_offset();
    if(!remaining && !delta)return fb__terminal_tick(focused);
    int64_t now=pit__uptime_ms();
    if(now<next_scroll)return 0;
    next_scroll=now+8;
    int scale=fb__scale(),cols=fb__cols()*8*scale,unit=16*scale,height=fb__rows()*unit;
    if(!remaining){
        fb__cursor_hide();
        if(delta>6 || delta< -6){
            fb__scroll_view(delta/3);
            return 1;
        }
        direction=delta>0?1:-1;
        if(fb__scroll_edge((uintptr_t)edge_row,direction)<0){
            scroll_target=fb__get_scroll_offset();
            return 0;
        }
        remaining=unit;
    }
    int step=4*scale;
    if(direction>0){
        for(int y=height-1;y>=step;y--)
            copy_pixels(terminal+y*stride,terminal+(y-step)*stride,cols);
        for(int y=0;y<step;y++)
            copy_pixels(terminal+y*stride,edge_row+(remaining-step+y)*cols,cols);
    }else{
        for(int y=0;y<height-step;y++)
            copy_pixels(terminal+y*stride,terminal+(y+step)*stride,cols);
        for(int y=0;y<step;y++)
            copy_pixels(terminal+(height-step+y)*stride,edge_row+(unit-remaining+y)*cols,cols);
    }
    remaining-=step;
    if(!remaining && !fb__get_scroll_offset())fb__cursor_show();
    return 1;
}

static inline void out8(uint16_t port,uint8_t value){
    __asm__ volatile("outb %0,%1"::"a"(value),"Nd"(port):"memory");
}
static inline uint8_t in8(uint16_t port){
    uint8_t v;
    __asm__ volatile("inb %1,%0":"=a"(v):"Nd"(port));
    return v;
}
static void reset_delay(void){
    for(unsigned i=0;i<1000000;i++)__asm__ volatile("pause");
}
_Noreturn int64_t TEZZ_ABI tezz_reset(void){
    serial__log("Power","Restart requested");
    __asm__ volatile("cli");
    // Assert SYS_RST before changing RST_CPU from 0 to 1.
    out8(0xcf9,2);
    out8(0xcf9,6);
    reset_delay();
    for(unsigned i=0;i<65536 && (in8(0x64)&2);i++) __asm__ volatile("pause");
    if(!(in8(0x64)&2))out8(0x64,0xfe);
    reset_delay();
    // Last resort when neither reset controller is present.
    const struct __attribute__((packed)){uint16_t limit;uint64_t address;} empty={0,0};
    __asm__ volatile("lidt %0; ud2"::"m"(empty):"memory");
    __builtin_unreachable();
}

// Rasterize once. Dragging, scrolling and caret paint only copy damaged spans.
static uint32_t shade(uint32_t a,uint32_t b,int t){
    if(t<=0)return a;
    if(t>=256)return b;
    uint32_t rb=(((a&0xff00ff)*(256-t)+(b&0xff00ff)*t)>>8)&0xff00ff;
    return rb | ((((a&0xff00)*(256-t)+(b&0xff00)*t)>>8)&0xff00);
}
static void render_wallpaper(void){
    for(int i=0;i<scanout.width;i++){
        int t=i*1024/scanout.width;
        int a=t-250,b=t-830;
        int edge[]={390+(t-90)*(t-90)/2200,620-b*b/1800,650+a*a/2200,940-b*b/2000};
        const uint32_t top[]={0x81D9EE,0x3988D8,0x3668B7,0x214A8B};
        const uint32_t base[]={0x3263C1,0x224492,0x142E6A,0x0C204E};
        for(int j=0;j<scanout.height;j++){
            int v=j*1024/scanout.height;
            int light=260-((t-780)*(t-780)+(v-390)*(v-390))/2150;
            uint32_t rgb=shade(0x131D52,0x59BEEE,light);
            for(int k=0;k<4;k++){
                int depth=v-edge[k];
                if(depth>=0)rgb=shade(top[k],base[k],depth+((k&1)?t:1024-t)/8);
            }
            wallpaper[(size_t)j*scanout.width+i]=rgb;
        }
    }
}
int64_t tezz_wallpaper(int64_t x,int64_t y,int64_t width,int64_t height){
    if(x<0||y<0||width<0||height<0||x+width>scanout.width||y+height>scanout.height)return -1;
    for(int j=y;j<y+height;j++){
        size_t offset=(size_t)j*scanout.width+x;
        __builtin_memcpy(backbuffer+offset,wallpaper+offset,width*4);
    }
    return 0;
}
