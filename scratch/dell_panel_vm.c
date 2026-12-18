/* Test loader only. OVMF lacks the Latitude's native 1366 x 768 mode.
 * Expose a smaller viewport while keeping the real GOP pitch and pixel format.
 */
#define efi_framebuffer firmware_framebuffer
#include "../boot/uefi_platform.c"
#undef efi_framebuffer

int64_t efi_framebuffer(int64_t *out, int64_t recovery) {
    EfiGop *gop = 0;
    if (recovery || boot->locate_protocol(&gop_id, 0, (void **)&gop) ||
        !gop || !gop->mode) return -1;
    for (uint32_t m = 0; m < gop->mode->max; ++m) {
        size_t size = 0;
        EfiGopInfo *info = 0;
        if (gop->query(gop, m, &size, &info)) continue;
        int match = supported(info, size) && info->width == 1440 && info->height == 900;
        if (info) boot->free_pool(info);
        if (!match || gop->set(gop, m) || read_display(gop, out)) continue;
        if (out[1] < 1366 || out[2] < 768) return -1;
        out[1] = 1366;
        out[2] = 768;
        return 0;
    }
    return -1;
}
