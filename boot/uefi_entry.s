.text
.p2align 6
.globl tezz_switch_start
/* The loader identity maps this aligned stub across the CR3 switch. */
tezz_switch_start:
    cli
    movq %cr4, %rax
    andq $-129, %rax
    movq %rax, %cr4
    movabsq $0x545a554546493031, %r10
    movq %rcx, %cr3
    jmp *%rdx
