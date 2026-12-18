/* VMware SVGA II legacy FIFO, using only an existing 32-bit scanout.
 * Never take over a different adapter or assume linear pitch on GOP. */
extern int64_t TEZZ_ABI pci__get_count(void), TEZZ_ABI pci__get_bus(int64_t),
    TEZZ_ABI pci__get_dev(int64_t), TEZZ_ABI pci__get_func(int64_t),
    TEZZ_ABI pci__read_32(int64_t,int64_t,int64_t,int64_t),
    TEZZ_ABI vmem__map_mmio(int64_t,int64_t);
enum { FIFO_MIN=4096, FIFO_MAX=65536 };
static volatile uint32_t *fifo;
static unsigned svga_port, tail, posted, accelerated, svga_fault;
static uint64_t fills;
static void reg_out(unsigned port,uint32_t value){
    __asm__ volatile("outl %0,%w1"::"a"(value),"Nd"((uint16_t)port):"memory");
}
static void svga_write(unsigned index,uint32_t value){
    reg_out(svga_port,index);
    reg_out(svga_port+1,value);
}
static uint32_t svga_read(unsigned index){
    uint32_t v;
    reg_out(svga_port,index);
    __asm__ volatile("inl %w1,%0":"=a"(v):"Nd"((uint16_t)(svga_port+1)):"memory");
    return v;
}
static void svga_exit(void){
    if(accelerated){
        svga_write(20,0);
        svga_write(1,0);
        accelerated=0;
    }
}
static void svga_flush(void);
static void fifo_word(unsigned v);
static void svga_start(void){
    if(!presented || svga_fault || scanout.pitch!=scanout.width*4) return;
    for(int i=0;i<pci__get_count();i++){
        int b=pci__get_bus(i),d=pci__get_dev(i),f=pci__get_func(i);
        if(pci__read_32(b,d,f,0)!=0x040515ad || (pci__read_32(b,d,f,4)&3)!=3) continue;
        uint32_t io=pci__read_32(b,d,f,16),fb=pci__read_32(b,d,f,20),mem=pci__read_32(b,d,f,24);
        if(!(io&1) || io<0x100 || io>65535 || !fb || (fb&7) || !mem || (mem&7)) continue;
        if((uintptr_t)scanout.pixels!=(uintptr_t)vmem__phys_to_virt(fb&~15u)) continue;
        svga_port=io&~3u;
        svga_write(0,0x90000002);
        if(svga_read(0)!=0x90000002 || !(svga_read(17)&1) || svga_read(19)<FIFO_MAX ||
           svga_read(1) || svga_read(14) || scanout.width>svga_read(4) ||
           scanout.height>svga_read(5) || scanout.height*scanout.pitch>svga_read(15)) return;
        if(!fifo) fifo=(void *)(uintptr_t)vmem__map_mmio(mem&~15u,FIFO_MAX);
        if(!fifo) return;
        svga_write(2,scanout.width);
        svga_write(3,scanout.height);
        svga_write(7,32);
        svga_write(1,1);
        accelerated=1;
        if(svga_read(12)!=scanout.pitch || svga_read(7)!=32 || svga_read(14)){
            svga_exit();
            return;
        }
        for(unsigned j=4;j<FIFO_MIN/4;j++) fifo[j]=0;
        fifo[0]=fifo[2]=fifo[3]=tail=FIFO_MIN;
        fifo[1]=FIFO_MAX;
        posted=fills=0;
        svga_write(20,1);
        /* Mode changes can become effective only at the next refresh.
         * Confirm stride and color with a one-pixel fill before first paint. */
        serial__log("Graphics","Checking SVGA II");
        volatile uint32_t *pixel=(volatile uint32_t *)scanout.pixels+scanout.width;
        uint32_t expected=(*pixel^0x53a9cd)&0xffffff;
        for(unsigned attempt=0;attempt<12;attempt++){
            fifo_word(2); fifo_word(expected); fifo_word(0); fifo_word(1); fifo_word(1); fifo_word(1);
            svga_flush();
            if(!accelerated) return;
            if((*pixel&0xffffff)==expected){
                serial__log("Graphics","SVGA II FIFO enabled");
                return;
            }
            int64_t end=pit__uptime_ms()+25;
            for(unsigned n=0;n<1000000 && pit__uptime_ms()<end;n++) __asm__ volatile("pause");
        }
        svga_exit();
        return;
    }
}
static void fifo_word(unsigned v){
    fifo[tail/4]=v;
    if((tail+=4)==FIFO_MAX) tail=FIFO_MIN;
    posted+=4;
}
static void svga_flush(void){
    __asm__ volatile("sfence":::"memory");
    fifo[2]=tail;
    svga_write(21,1);
    for(unsigned i=0;i<50000;i++){
        if(!svga_read(22) && fifo[3]==tail){
            posted=0;
            return;
        }
    }
    svga_exit();
    svga_fault=1;
    shadow_ready=0;
    serial__log("Graphics","SVGA FIFO stalled, reverting to framebuffer");
}
static void svga_update(unsigned x,unsigned y,unsigned w,unsigned h){
    if(!accelerated) return;
    fifo_word(1); fifo_word(x); fifo_word(y); fifo_word(w); fifo_word(h);
    svga_flush();
}
static void svga_fill(unsigned x,unsigned y,unsigned width,unsigned color){
    fifo_word(2); fifo_word(color); fifo_word(x); fifo_word(y); fifo_word(width); fifo_word(1);
    if(posted>=512*24) svga_flush();
    if(accelerated) ++fills;
}
int64_t TEZZ_ABI tezz_gpu_fills(void){
    return accelerated?(int64_t)fills:-1;
}
