#include "gui_scanout.h"
#include "gui_surface_heap.h"

#define TEZZ_ABI __attribute__((ms_abi))

/* The assembly kernel uses Win64 calls and eight-byte Tezz integers. */
extern const struct {
    int64_t memory_fields[6];
    uint64_t address, width, height, pitch, bpp, format;
} g_bootinfo;
extern int64_t TEZZ_ABI pmem__alloc_n(int64_t);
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
enum { PAGE = 4096, ARENA = 8 * 1024 * 1024, CURSOR_W = 11, CURSOR_H = 16 };
typedef struct { unsigned bits, shift; uint32_t max; } Channel;
static Channel red, green, blue;
static TnGuiScanout scanout;
static uint32_t *backbuffer, *wallpaper;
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
    int64_t physical = pmem__alloc_n(pages);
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

static int blit(unsigned x, unsigned y, unsigned width, unsigned height){
    size_t offset = (size_t)y * scanout.width + x;
    return tn_gui_scanout_blit(&scanout, backbuffer + offset,
        (scanout.width * scanout.height - offset) * 4, scanout.width * 4, x, y, width, height);
}

int64_t tezz_desktop_present(int64_t x, int64_t y, int64_t width, int64_t height){
    if(x < 0 || y < 0 || x >= scanout.width || y >= scanout.height || width <= 0 || height <= 0 ||
       width > scanout.width - x || height > scanout.height - y) return -1;
    if(pointer_drawn && x < shown_x + CURSOR_W && shown_x < x + width &&
       y < shown_y + CURSOR_H && shown_y < y + height) repaint_pointer = 1;
    return blit((unsigned)x, (unsigned)y, (unsigned)width, (unsigned)height);
}

int64_t tezz_desktop_pointer(void){
    if(!pointer_drawn) serial__log("Desktop", "First frame");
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

int64_t tezz_desktop_micros(void){ return pit__uptime_ms() * 1000; }

extern void tezz_net_poll(void);
void tezz_desktop_wait(int64_t timeout){
    tezz_net_poll();
    if(timeout != 0) pit__idle();
}

const char *tezz_desktop_read(void){ return vfs__vfs_read_file("/home/desktop-note.txt"); }

int64_t tezz_desktop_save(const char *text){
    int64_t bytes = vfs__vfs_write_file("/home/desktop-note.txt", text);
    if(bytes < 0) return bytes;
    int64_t storage = vfs__volume_status();
    if(storage < 0 || (storage == 1 && vfs__sync() != 0)) return -1;
    return bytes;
}

int64_t tezz_desktop_run(void){
    if(!scanout.pixels || backbuffer) return -1;
    size_t screen_bytes = (size_t)scanout.width * scanout.height * 4;
    size_t screen_pages = (screen_bytes + PAGE - 1) / PAGE;
    size_t pages = 2 * screen_pages + ARENA / PAGE;
    int64_t physical = pmem__alloc_n(pages);
    if(physical < 0) return -2;
    void *storage = (void *)(uintptr_t)vmem__phys_to_virt(physical);
    if(tn_gui_surface_heap_install((char *)storage + 2 * screen_pages * PAGE, ARENA)){
        pmem__free_n(physical, pages);
        return -2;
    }
    backbuffer = storage;
    wallpaper = backbuffer + screen_pages * (PAGE / 4);
    render_wallpaper();
    first = last = input_turn = 0;
    pointer_drawn = repaint_pointer = 0;
    mouse_x = bound(mouse__pixel_x(), scanout.width);
    mouse_y = bound(mouse__pixel_y(), scanout.height);
    buttons = (int)mouse__buttons() & 7;
    int64_t timer_irqs = pit__irq_ticks();
    int64_t ps2_irqs = ps2__irq_count();
    serial__log("Desktop", "Session starting");
    int status = tezz_desktop_main();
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
extern int64_t TEZZ_ABI shell__handle_key(int64_t,int64_t);
extern int64_t TEZZ_ABI shell__begin_window(void);
extern int64_t TEZZ_ABI shell___redraw_input(void);
extern int64_t TEZZ_ABI rtc__get_hour(void), TEZZ_ABI rtc__get_minute(void);
extern int64_t TEZZ_ABI shell___cmd_reboot(void);
extern int64_t TEZZ_ABI tezz_net_info(int64_t);
extern const char *TEZZ_ABI tezz_net_adapter_name(void);
extern int64_t TEZZ_ABI tezz_wifi_info(int64_t);
extern const char *TEZZ_ABI tezz_wifi_name(void);
extern int64_t TEZZ_ABI tezz_http_get(const char *, char *, int64_t, char *, int64_t);


int64_t tezz_desktop_restart(void){return shell___cmd_reboot();}
int64_t tezz_storage(void){ return vfs__volume_status(); }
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
int64_t tezz_wifi_present(void) { return tezz_wifi_info(0); }
extern const char *TEZZ_ABI wireless__wifi_status(void);
const char *tezz_wifi_status(void) { return wireless__wifi_status(); }
const char *tezz_wifi_adapter(void) { return tezz_wifi_name(); }
const char *tezz_wifi_pci_str(void) { static char b[12]; fmt_pci((uint32_t)tezz_wifi_info(1), b); return b; }
int64_t tezz_net_refresh(void) { tezz_net_poll(); return tezz_net_info(0); }

/* ── Browser text buffer & line wrapper ─────────────────────────────────── */
enum { BR_MAX_LINES = 160, BR_LINE_CAP = 78 };
static char br_page[16384], br_status[96], br_lines[BR_MAX_LINES][BR_LINE_CAP];
static int br_line_count;

static void br_wrap_lines(const char *src) {
    br_line_count = 0;
    if (!src || !*src) {
        const char *empty = "(empty response)";
        for (int i = 0; empty[i]; ++i) br_lines[0][i] = empty[i];
        br_lines[0][16] = 0;
        br_line_count = 1;
        return;
    }
    const char *p = src;
    while (*p && br_line_count < BR_MAX_LINES) {
        while (*p == '\r') p++;
        if (*p == '\n') { p++; br_lines[br_line_count++][0] = 0; continue; }
        int len = 0, last_space = -1;
        while (p[len] && p[len] != '\n' && p[len] != '\r' && len < BR_LINE_CAP - 1) {
            if (p[len] == ' ') last_space = len;
            len++;
        }
        if (p[len] && p[len] != '\n' && p[len] != '\r' && last_space > 12) len = last_space;
        for (int i = 0; i < len; ++i) br_lines[br_line_count][i] = p[i];
        br_lines[br_line_count][len] = 0;
        br_line_count++;
        p += len;
        while (*p == ' ') p++;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
    }
}

int64_t tezz_browser_fetch(const char *url) {
    int64_t r = tezz_http_get(url, br_page, sizeof(br_page), br_status, sizeof(br_status));
    if (r < 0) {
        br_wrap_lines(br_status);
        return -1;
    }
    br_wrap_lines(br_page);
    return br_line_count;
}
const char *tezz_browser_status(void) { return br_status[0] ? br_status : "Ready"; }
int64_t tezz_browser_line_count(void) { return br_line_count; }
const char *tezz_browser_line(int64_t idx) {
    if (idx < 0 || idx >= br_line_count) return "";
    return br_lines[idx];
}

/* ── File Manager state & VFS bridge ────────────────────────────────────── */
enum { FM_MAX = 48, FM_PREV_LINES = 24, FM_PREV_CAP = 68 };
static char fm_cwd[256] = "/home";
static char fm_status[96] = "Ready";
static char fm_labels[FM_MAX][72];
static int64_t fm_nodes[FM_MAX];
static int fm_types[FM_MAX];
static int fm_count, fm_selected = -1;
static char fm_prev_lines[FM_PREV_LINES][FM_PREV_CAP];
static int fm_prev_count;

static void cpy_str(char *d, size_t cap, const char *s) {
    size_t i = 0;
    if (s) while (s[i] && i + 1 < cap) { d[i] = s[i]; i++; }
    d[i] = 0;
}

static void join_path(char *out, size_t cap, const char *dir, const char *name) {
    size_t p = 0;
    if (dir) while (dir[p] && p + 2 < cap) { out[p] = dir[p]; p++; }
    if (p == 0 || out[p - 1] != '/') out[p++] = '/';
    size_t j = 0;
    if (name) while (name[j] && p + 1 < cap) out[p++] = name[j++];
    out[p] = 0;
}

static void fm_set_preview(const char *text) {
    fm_prev_count = 0;
    if (!text || !*text) {
        cpy_str(fm_prev_lines[0], FM_PREV_CAP, "(empty file)");
        fm_prev_count = 1;
        return;
    }
    const char *p = text;
    while (*p && fm_prev_count < FM_PREV_LINES) {
        int len = 0;
        while (p[len] && p[len] != '\n' && p[len] != '\r' && len < FM_PREV_CAP - 1) len++;
        for (int i = 0; i < len; ++i) {
            unsigned char c = (unsigned char)p[i];
            fm_prev_lines[fm_prev_count][i] = (c >= 32 && c < 127) ? (char)c : ' ';
        }
        fm_prev_lines[fm_prev_count][len] = 0;
        fm_prev_count++;
        p += len;
        if (*p == '\r') p++;
        if (*p == '\n') p++;
    }
}

static void fm_fmt_entry(char *out, size_t cap, int kind, const char *name, int64_t size) {
    const char *tag = kind == 2 ? "[DIR]  " : kind == 3 ? "[DEV]  " : "[FILE] ";
    size_t p = 0;
    while (tag[p] && p + 1 < cap) { out[p] = tag[p]; p++; }
    size_t i = 0;
    if (name) while (name[i] && p + 16 < cap) out[p++] = name[i++];
    if (kind == 2 && p + 2 < cap) out[p++] = '/';
    if (kind == 1 && p + 14 < cap) {
        out[p++] = ' '; out[p++] = '(';
        char num[20]; int np = 0; int64_t v = size;
        if (v == 0) num[np++] = '0';
        else { char tmp[20]; int tp = 0; while (v > 0) { tmp[tp++] = (char)('0' + v % 10); v /= 10; } while (tp--) num[np++] = tmp[tp]; }
        for (int k = 0; k < np && p + 4 < cap; ++k) out[p++] = num[k];
        out[p++] = ' '; out[p++] = 'B'; out[p++] = ')';
    }
    out[p] = 0;
}

static void fm_refresh(void) {
    fm_count = 0;
    fm_selected = -1;
    int64_t dir = vfs__vfs_resolve_path(fm_cwd);
    if (dir < 0 || vfs__node_type(dir) != 2) {
        cpy_str(fm_cwd, sizeof(fm_cwd), "/");
        dir = 0;
    }
    int64_t child = vfs__node_first_child(dir);
    while (child >= 0 && fm_count < FM_MAX) {
        int kind = (int)vfs__node_type(child);
        const char *nm = vfs__node_name(child);
        int64_t sz = vfs__node_size(child);
        fm_nodes[fm_count] = child;
        fm_types[fm_count] = kind;
        fm_fmt_entry(fm_labels[fm_count], sizeof(fm_labels[0]), kind, nm, sz);
        fm_count++;
        child = vfs__node_next_sibling(child);
    }
}

int64_t tezz_fm_open(const char *path) {
    if (path && *path) {
        int64_t node = vfs__vfs_resolve_path(path);
        if (node >= 0 && vfs__node_type(node) == 2) cpy_str(fm_cwd, sizeof(fm_cwd), path);
    }
    fm_refresh();
    cpy_str(fm_status, sizeof(fm_status), fm_cwd);
    return fm_count;
}

int64_t tezz_fm_up(void) {
    if (fm_cwd[0] == '/' && fm_cwd[1] == 0) return fm_count;
    size_t len = 0;
    while (fm_cwd[len]) len++;
    while (len > 1 && fm_cwd[len - 1] == '/') len--;
    while (len > 1 && fm_cwd[len - 1] != '/') len--;
    if (len > 1) fm_cwd[len - 1] = 0;
    else { fm_cwd[0] = '/'; fm_cwd[1] = 0; }
    fm_refresh();
    fm_prev_count = 0;
    cpy_str(fm_status, sizeof(fm_status), fm_cwd);
    return 1;
}

const char *tezz_fm_path(void) { return fm_cwd; }
const char *tezz_fm_status(void) { return fm_status; }
int64_t tezz_fm_count(void) { return fm_count; }
int64_t tezz_fm_selected(void) { return fm_selected; }
const char *tezz_fm_entry(int64_t idx) {
    if (idx < 0 || idx >= fm_count) return "";
    return fm_labels[idx];
}

int64_t tezz_fm_activate(int64_t idx) {
    if (idx < 0 || idx >= fm_count) return 0;
    int64_t node = fm_nodes[idx];
    const char *nm = vfs__node_name(node);
    char full[256];
    join_path(full, sizeof(full), fm_cwd, nm);
    if (fm_types[idx] == 2) {
        cpy_str(fm_cwd, sizeof(fm_cwd), full);
        fm_refresh();
        fm_prev_count = 0;
        cpy_str(fm_status, sizeof(fm_status), fm_cwd);
        return 1;
    }
    fm_selected = (int)idx;
    if (fm_types[idx] == 1) {
        fm_set_preview(vfs__vfs_read_file(full));
        cpy_str(fm_status, sizeof(fm_status), full);
        return 2;
    }
    fm_set_preview("(device node)");
    cpy_str(fm_status, sizeof(fm_status), full);
    return 2;
}

int64_t tezz_fm_preview_count(void) { return fm_prev_count; }
const char *tezz_fm_preview_line(int64_t idx) {
    if (idx < 0 || idx >= fm_prev_count) return "";
    return fm_prev_lines[idx];
}

int64_t tezz_fm_new_file(const char *name) {
    if (!name || !*name) { cpy_str(fm_status, sizeof(fm_status), "Enter a name first"); return -1; }
    char full[256];
    join_path(full, sizeof(full), fm_cwd, name);
    if (vfs__vfs_write_file(full, "") < 0) { cpy_str(fm_status, sizeof(fm_status), "Create file failed"); return -1; }
    fm_refresh();
    cpy_str(fm_status, sizeof(fm_status), "Created file");
    return 0;
}

int64_t tezz_fm_new_dir(const char *name) {
    if (!name || !*name) { cpy_str(fm_status, sizeof(fm_status), "Enter a name first"); return -1; }
    char full[256];
    join_path(full, sizeof(full), fm_cwd, name);
    if (vfs__vfs_mkdir(full) < 0) { cpy_str(fm_status, sizeof(fm_status), "Create folder failed"); return -1; }
    fm_refresh();
    cpy_str(fm_status, sizeof(fm_status), "Created folder");
    return 0;
}

int64_t tezz_fm_delete_selected(void) {
    if (fm_selected < 0 || fm_selected >= fm_count) {
        cpy_str(fm_status, sizeof(fm_status), "Select a file first");
        return -1;
    }
    int64_t node = fm_nodes[fm_selected];
    if (vfs__vfs_is_readonly(node)) {
        cpy_str(fm_status, sizeof(fm_status), "Protected read-only file");
        return -1;
    }
    char full[256];
    join_path(full, sizeof(full), fm_cwd, vfs__node_name(node));
    if (vfs__vfs_remove(full) < 0) {
        cpy_str(fm_status, sizeof(fm_status), "Delete failed");
        return -1;
    }
    fm_prev_count = 0;
    fm_refresh();
    cpy_str(fm_status, sizeof(fm_status), "Deleted");
    return 0;
}

int64_t tezz_fm_sync(void) {
    int64_t st = vfs__volume_status();
    if (st != 1) {
        cpy_str(fm_status, sizeof(fm_status), "RAM-only /home (no TEZZFS volume)");
        return 0;
    }
    if (vfs__sync() != 0) {
        cpy_str(fm_status, sizeof(fm_status), "TEZZFS sync failed");
        return -1;
    }
    cpy_str(fm_status, sizeof(fm_status), "TEZZFS /home synced");
    return 0;
}
const char *tezz_clock(void){
    static char stamp[]="00:00";
    unsigned hour=rtc__get_hour()%24, minute=rtc__get_minute()%60;
    stamp[0]='0'+hour/10; stamp[1]='0'+hour%10;
    stamp[3]='0'+minute/10; stamp[4]='0'+minute%10;
    return stamp;
}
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
    terminal=(uint32_t *)addr;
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
        finish_slide();
        fb__cursor_hide();
        int result=shell__handle_key(e->data,e->modifiers);
        scroll_target=fb__get_scroll_offset();
        if(!scroll_target) fb__cursor_show();
        return result?2:1;
    }
    if(e->kind==SCROLL){
        scroll_target-=e->data/40;
        if(scroll_target<0)scroll_target=0;
        if(scroll_target>fb__max_scroll())scroll_target=fb__max_scroll();
    }
    if(e->kind==BUTTON || e->kind==POINTER){
        if(!(e->buttons&1))fb__scrollbar_release();
        else if(fb__handle_scrollbar_click(e->x,e->y)){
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
int64_t tezz_terminal_tick(void){
    int delta=scroll_target-fb__get_scroll_offset();
    if(!remaining && !delta)return 0;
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
