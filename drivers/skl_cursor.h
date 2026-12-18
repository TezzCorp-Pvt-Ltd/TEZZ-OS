/* Skylake GT2 display cursor. Register references: Linux i915
 * display/intel_cursor{,_regs}.{c,h}, gt/intel_ggtt.c. Keep firmware
 * timings, memory partitioning and the main plane completely intact. */
static volatile uint32_t *skl_pipe;
static volatile uint64_t *skl_slots;
static uint32_t skl_saved[3],skl_base;
static const char *skl_status="Display engine not probed";
const char *TEZZ_ABI tezz_skl_status(void){return skl_status;}
static volatile uint32_t *skl_flush;
static void skl_invalidate(void){
    _mm_mfence();
    *skl_flush=1;
    (void)*skl_flush;
}
static int skl_free_run(volatile uint64_t *slots,unsigned count){
    for(unsigned i=0;i+4<=count;i+=4)
        if(!(slots[i]|slots[i+1]|slots[i+2]|slots[i+3]))return (int)i;
    return -1;
}
static int64_t skl_pages;
enum { SKL_BASE=64*1024*1024, SKL_CTL=0x80/4, SKL_SURF=0x84/4,
       SKL_POS=0x88/4, SKL_LIVE=0xac/4 };
int64_t TEZZ_ABI tezz_cursor_plane(void){return skl_pipe!=0;}

static int skl_candidate(volatile uint32_t *p,unsigned offset,unsigned width,unsigned height,unsigned pitch){
    uint32_t allocation=p[0x17c/4],lo=allocation&4095,hi=(allocation>>16)&4095;
    if(hi<lo+7 || hi>=896){skl_status="Firmware reserved too little cursor buffer";return 0;}
    if(!(p[0x140/4]>>31)){skl_status="Firmware disabled the cursor watermark";return 0;}
    if((p[SKL_CTL]&0x27) || (p[0xa0/4]>>31)){skl_status="Firmware cursor in use";return 0;}
    /* Existing DDB reservation and enabled level-zero watermark required. */
    return (p[0x180/4]&0x8f001c03u)==0x84000000u &&
        p[0x190/4]==((height-1)<<16 | (width-1)) && (p[0x188/4]&1023)*64==pitch &&
        p[0x19c/4]==offset && !p[0x1a4/4];
}
static void skl_move(unsigned x,unsigned y){
    skl_pipe[SKL_POS]=(y<<16)|x;
    skl_pipe[SKL_SURF]=skl_base;
}
static int skl_latched(int enabled){
    int64_t until=pit__uptime_ms()+70;
    for(unsigned n=0;n<400000 && pit__uptime_ms()<until;n++){
        if(((skl_pipe[SKL_LIVE]&0xfffff000u)==skl_base)==enabled)return 1;
        _mm_pause();
    }
    return 0;
}
static void skl_stop(void){
    if(!skl_pipe)return;
    skl_pipe[SKL_CTL]=skl_saved[0];
    skl_pipe[SKL_POS]=skl_saved[1];
    skl_pipe[SKL_SURF]=skl_saved[2];
    (void)skl_pipe[SKL_CTL];
    /* A late latch must never read a page that has been recycled. */
    /* Wait for the restore to pass through the vblank latch even when the
       enable timed out and the previous address was still live. */
    int64_t end=pit__uptime_ms()+70;
    for(unsigned n=0;pit__uptime_ms()<end;n++){
        if(n>=20000000){skl_pipe=0;return;} /* Pin the mapping if the clock stalled. */
        _mm_pause();
    }
    if(skl_latched(0)){
        for(unsigned k=0;k<4;k++)skl_slots[k]=0;
        skl_invalidate();
        pmem__free_n(skl_pages,4);
    }
    skl_pipe=0;
}
static void skl_start(const char *sprite){
    if(g_bootinfo.boot_mode || !presented || accelerated || !sprite ||
       pci__read_32(0,2,0,0)!=0x19168086 || (pci__read_32(0,2,0,4)&6)!=6)return;
    skl_status="Firmware BAR or GGTT configuration unsupported";
    unsigned mm=pci__read_32(0,2,0,16)&~15u, fb=pci__read_32(0,2,0,24)&~15u;
    if(!mm || mm>0xfe000000 || (mm&0xffffff) || !fb || pci__read_32(0,2,0,20) ||
       pci__read_32(0,2,0,28) || !(pci__read_32(0,2,0,0x50)&0xc0))return;
    uint64_t offset=(uintptr_t)scanout.pixels-(uintptr_t)vmem__phys_to_virt(fb);
    skl_status="Framebuffer outside the lower aperture";
    if(offset>=SKL_BASE || scanout.pitch*scanout.height>SKL_BASE-offset)return;
    skl_status="No matching linear primary plane";
    volatile uint32_t *regs=(void *)(uintptr_t)vmem__map_mmio(mm+0x70000,3*4096);
    if(!regs)return;
    volatile uint32_t *p=0;
    for(unsigned i=0;i<3;i++){
        volatile uint32_t *pipe=regs+i*1024;
        if(!(pipe[0x180/4]>>31)||pipe[0x19c/4]!=offset)continue;
        if(p){skl_status="Multiple outputs share the primary surface";return;}
        p=pipe;
    }
    if(!p)return;
    skl_status="Primary plane size, pitch or format mismatch";
    if(!skl_candidate(p,offset,scanout.width,scanout.height,scanout.pitch))return;
    skl_status="Cannot map GGTT registers";
    skl_flush=(void *)(uintptr_t)vmem__map_mmio(mm+0x101008,4);
    skl_slots=(void *)(uintptr_t)vmem__map_mmio(mm+0x800000+(SKL_BASE/4096)*8,4096);
    if(!skl_slots||!skl_flush)return;
    skl_status="No vacant cursor mapping";
    int entry=skl_free_run(skl_slots,512);
    if(entry<0)return;
    skl_slots+=entry;
    skl_base=SKL_BASE+entry*4096;
    if((p[SKL_LIVE]&~4095u)==skl_base || (p[SKL_SURF]&~4095u)==skl_base)return;
    skl_status="Cursor allocation failed";
    skl_pages=pmem__alloc_pages(4);
    if(skl_pages<0)return;
    uint32_t *argb=(void *)(uintptr_t)vmem__phys_to_virt(skl_pages);
    for(unsigned j=0;j<64;j++)for(unsigned i=0;i<64;i++){
        char c=(j<CURSOR_H && i<CURSOR_W)?sprite[j*CURSOR_W+i]:' ';
        argb[j*64+i]=c==' '?0:c=='w'?0xffffffff:0xff000000;
    }
    for(unsigned i=0;i<4096;i+=16)_mm_clflush(argb+i);
    _mm_mfence();
    for(unsigned k=0;k<4;k++)skl_slots[k]=(skl_pages+4096*k)|1;
    skl_invalidate();
    skl_status="Cursor mapping rejected";
    for(unsigned k=0;k<4;k++)if(skl_slots[k]!=(uint64_t)((skl_pages+4096*k)|1)){
        for(unsigned j=0;j<4;j++)skl_slots[j]=0;
        skl_invalidate();
        pmem__free_n(skl_pages,4);
        return;
    }
    skl_saved[0]=p[SKL_CTL];skl_saved[1]=p[SKL_POS];skl_saved[2]=p[SKL_SURF];
    skl_pipe=p;
    p[SKL_CTL]=0x27;
    skl_move(mouse_x,mouse_y);
    skl_status="Cursor surface did not latch";
    if(!skl_latched(1))skl_stop();
    else serial__log("Graphics","Skylake cursor active");
}
