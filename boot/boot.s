/* ═══════════════════════════════════════════════════════════════ */
/* TEZZ-OS — Boot Entry Stub & Hardware Primitives (boot/boot.s)  */
/* ═══════════════════════════════════════════════════════════════ */

.code64

/* ─── Entry Point ─────────────────────────────────────────────── */

.section .text._tezzos_entry, "ax", @progbits
.global _tezzos_entry
.type _tezzos_entry, @function
_tezzos_entry:
    cli
    cld

    /* Enable the x87 and SSE2 state used by the freestanding x64 C ABI. */
    movq %cr0, %rax
    andq $-13, %rax              /* clear EM and TS */
    orq $0x22, %rax              /* set MP and NE */
    movq %rax, %cr0
    movq %cr4, %rax
    orq $0x600, %rax             /* OSFXSR and OSXMMEXCPT */
    movq %rax, %cr4
    fninit
    ldmxcsr .Lmxcsr(%rip)

    /* Set up stack (128 KB) */
    lea _kstack(%rip), %rsp
    add $131072, %rsp
    and $-16, %rsp

    /* Zero BSS section */
    lea _bss_start(%rip), %rdi
    lea _bss_end(%rip), %rcx
    sub %rdi, %rcx
    xor %eax, %eax
    rep stosb

    movabsq $0x545a554546493031, %rax
    cmpq %rax, %r10
    jne .Lhalt
    testq %r8, %r8
    jz .Lhalt
    cmpq $0, (%r8)
    je .Lhalt
    cmpq $4096, (%r8)
    ja .Lhalt
    cmpq $0, 8(%r8)
    je .Lhalt
    cmpq $1, 104(%r8)
    je .Lcopy
    cmpq $2, 104(%r8)
    jne .Lhalt
.Lcopy:
    movq %r8, %rsi
    leaq g_bootinfo(%rip), %rdi
    movl $15, %ecx
    cmpq $1,104(%r8)
    jne .Lcopy_base
    addl $262,%ecx  /* 2048-byte inventory and 48-byte slot selection */
.Lcopy_base:
    rep movsq

    /* Own the segment descriptors before installing the kernel IDT. */
    lgdt .Lgdtr(%rip)
    pushq $8
    leaq .Lnative_cs(%rip), %rax
    pushq %rax
    lretq
.Lnative_cs:
    movl $16, %eax
    movw %ax, %ds
    movw %ax, %es
    movw %ax, %ss

    leaq .Ltss(%rip), %rax
    movw %ax,.Ltssd+2(%rip)
    shrq $16,%rax
    movb %al,.Ltssd+4(%rip)
    movb %ah,.Ltssd+7(%rip)
    shrq $16,%rax
    movl %eax,.Ltssd+8(%rip)
    leaq task_stack_top(%rip),%rax
    movq %rax,.Ltss+4(%rip)
    movw $104,.Ltss+102(%rip)
    movw $40,%ax
    ltr %ax
    /* No fast system call entry points inherited from firmware. */
    movl $0x80000001,%eax
    cpuid
    movl %edx,%ebx
    shrl $9,%ebx
    andl $0x800,%ebx           /* CPUID NX -> EFER.NXE */
    movl $0xc0000080,%ecx
    rdmsr
    orl %ebx,%eax
    andl $-2,%eax
    wrmsr
    movl $0x174,%ecx
    xorl %eax,%eax
    xorl %edx,%edx
    wrmsr

    /* Allocate 32 bytes shadow space for MS ABI call */
    sub $32, %rsp
    /* Call TEZZ-OS kernel main */
    call main
    add $32, %rsp

    /* If main returns, halt the CPU */
.Lhalt:
    cli
    hlt
    jmp .Lhalt

.size _tezzos_entry, . - _tezzos_entry

.section .rodata, "a", @progbits
.align 4
.Lmxcsr:
    .long 0x1f80
.section .bss
.balign 16
.Ltss: .skip 104
.section .data
.align 8
.Lgdt:
    .quad 0
    .quad 0x00af9b000000ffff
    .quad 0x00cf93000000ffff
    .quad 0x00affb000000ffff
    .quad 0x00cff3000000ffff
.Ltssd:
    .word 103,0
    .byte 0,0x89,0,0
    .long 0,0
.Lgdt_end:
.Lgdtr:
    .word .Lgdt_end - .Lgdt - 1
    .quad .Lgdt

/* ─── Port I/O Hardware Primitives (MS x64 ABI: RCX=port, RDX=val) ── */

.section .text, "ax", @progbits

.global tezz_boot_native
tezz_boot_native:
    movq g_bootinfo+104(%rip), %rax
    ret

.global sys__sys_inb
.global sys_inb
.type sys__sys_inb, @function
.type sys_inb, @function
sys__sys_inb:
sys_inb:
    mov %rcx, %rdx      /* port into %dx */
    xor %rax, %rax
    inb %dx, %al
    ret

.global sys__sys_outb
.global sys_outb
.type sys__sys_outb, @function
.type sys_outb, @function
sys__sys_outb:
sys_outb:
    mov %rdx, %rax      /* val into %al */
    mov %rcx, %rdx      /* port into %dx */
    outb %al, %dx
    xor %eax, %eax
    ret

.global sys__sys_inw
.global sys_inw
.type sys__sys_inw, @function
.type sys_inw, @function
sys__sys_inw:
sys_inw:
    mov %rcx, %rdx      /* port into %dx */
    xor %rax, %rax
    inw %dx, %ax
    ret

.global sys__sys_outw
.global sys_outw
.type sys__sys_outw, @function
.type sys_outw, @function
sys__sys_outw:
sys_outw:
    mov %rdx, %rax      /* val into %ax */
    mov %rcx, %rdx      /* port into %dx */
    outw %ax, %dx
    xor %eax, %eax
    ret

.global sys__sys_inl
.global sys_inl
.type sys__sys_inl, @function
.type sys_inl, @function
sys__sys_inl:
sys_inl:
    mov %rcx, %rdx      /* port into %dx */
    xor %rax, %rax
    inl %dx, %eax
    ret

.global sys__sys_outl
.global sys_outl
.type sys__sys_outl, @function
.type sys_outl, @function
sys__sys_outl:
sys_outl:
    mov %rdx, %rax      /* val into %eax */
    mov %rcx, %rdx      /* port into %dx */
    outl %eax, %dx
    xor %eax, %eax
    ret

/* ─── Framebuffer 32-bit Graphics Primitives (MS x64 ABI) ─────── */

.global fb_put_pixel_32
.global fb__fb_put_pixel_32
.type fb_put_pixel_32, @function
.type fb__fb_put_pixel_32, @function
fb_put_pixel_32:
fb__fb_put_pixel_32:
    /* RCX = addr, RDX = color_32 */
    movl %edx, (%rcx)
    xor %eax, %eax
    ret

.global fb_get_pixel_32
.global fb__fb_get_pixel_32
.type fb_get_pixel_32, @function
.type fb__fb_get_pixel_32, @function
fb_get_pixel_32:
fb__fb_get_pixel_32:
    /* RCX = addr -> EAX = color_32 */
    xor %rax, %rax
    movl (%rcx), %eax
    ret

.global fb_fill_32
.global fb__fb_fill_32
.type fb_fill_32, @function
.type fb__fb_fill_32, @function
fb_fill_32:
fb__fb_fill_32:
    /* RCX = addr, RDX = count_of_pixels, R8 = color_32 */
    push %rdi
    mov %rcx, %rdi
    mov %rdx, %rcx
    mov %r8, %rax
    cld
    rep stosl
    pop %rdi
    xor %eax, %eax
    ret

.global fb_copy_32
.global fb__fb_copy_32
.type fb_copy_32, @function
.type fb__fb_copy_32, @function
fb_copy_32:
fb__fb_copy_32:
    /* RCX = dst, RDX = src, R8 = count_of_pixels */
    push %rdi
    push %rsi
    mov %rcx, %rdi
    mov %rdx, %rsi
    mov %r8, %rcx
    cld
    rep movsl
    pop %rsi
    pop %rdi
    xor %eax, %eax
    ret

/* ─── Hardware Time Stamp Counter (RDTSC) ─────────────────────── */

.global sys_rdtsc
.global sys__sys_rdtsc
.type sys_rdtsc, @function
.type sys__sys_rdtsc, @function
sys_rdtsc:
sys__sys_rdtsc:
    rdtsc
    shlq $32, %rdx
    orq %rdx, %rax
    ret

/* ─── Fast Memory Primitives (MS x64 ABI) ──────────────────────── */

.global sys_memcpy
.global sys__sys_memcpy
.type sys_memcpy, @function
.type sys__sys_memcpy, @function
sys_memcpy:
sys__sys_memcpy:
    /* RCX = dst, RDX = src, R8 = bytes */
    push %rdi
    push %rsi
    mov %rcx, %rdi
    mov %rdx, %rsi
    mov %r8, %rcx
    cld
    rep movsb
    pop %rsi
    pop %rdi
    xor %eax, %eax
    ret

.global sys_memset
.global sys__sys_memset
.type sys_memset, @function
.type sys__sys_memset, @function
sys_memset:
sys__sys_memset:
    /* RCX = dst, RDX = val, R8 = bytes */
    push %rdi
    mov %rcx, %rdi
    mov %rdx, %rax
    mov %r8, %rcx
    cld
    rep stosb
    pop %rdi
    xor %eax, %eax
    ret

/* ─── CPUID Hardware Primitive (MS x64 ABI: RCX=leaf, RDX=subleaf, R8=regs) ── */

.global sys_cpuid
.global sys__sys_cpuid
.type sys_cpuid, @function
.type sys__sys_cpuid, @function
sys_cpuid:
sys__sys_cpuid:
    push %rbx
    push %rdi
    mov %r8, %rdi
    mov %rcx, %rax
    mov %rdx, %rcx
    cpuid
    /* Zero-extend 32-bit registers into 64-bit ints at 8-byte offsets */
    mov %eax, %eax
    movq %rax, 0(%rdi)
    mov %ebx, %ebx
    movq %rbx, 8(%rdi)
    mov %ecx, %ecx
    movq %rcx, 16(%rdi)
    mov %edx, %edx
    movq %rdx, 24(%rdi)
    pop %rdi
    pop %rbx
    xor %eax, %eax
    ret



