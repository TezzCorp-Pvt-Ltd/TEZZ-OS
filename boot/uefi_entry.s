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

/* Firmware relocates this absolute handoff address when it loads the image.
 * Keep a real PE base relocation even when the rest of the loader is PIC. */
.section .rdata,"dr"
.p2align 3
.globl tezz_switch_vector
tezz_switch_vector:
    .quad tezz_switch_start
