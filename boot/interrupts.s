.code64

.section .bss
.balign 16
.Lidt:
    .skip 4096

.section .rodata
.balign 8
.Lidtr:
    .word 4095
    .quad .Lidt
.Lvectors:
.irp vector,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    .quad .Lexception\vector
.endr
.irp line,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    .quad .Lpic\line
.endr
.rept 80
    .quad .Lunexpected
.endr
    .quad .Luserexit
.rept 126
    .quad .Lunexpected
.endr
    .quad .Lspurious

.section .text
.global tezz_load_idt
tezz_load_idt:
    leaq .Lvectors(%rip), %r8
    leaq .Lidt(%rip), %rdx
    movw %cs, %cx
    movl $256, %r9d
.Lgate:
    movq (%r8), %rax
    movw %ax, 0(%rdx)
    movw %cx, 2(%rdx)
    movw $0x8e00, 4(%rdx)        /* 64-bit interrupt gate, ring 0, no IST */
    shrq $16, %rax
    movw %ax, 6(%rdx)
    shrq $16, %rax
    movl %eax, 8(%rdx)
    movl $0, 12(%rdx)
    addq $16, %rdx
    addq $8, %r8
    decl %r9d
    jnz .Lgate
    movb $0xee,.Lidt+2053(%rip)
    lidt .Lidtr(%rip)
    xorl %eax, %eax
    ret

.macro exception vector
.Lexception\vector:
    .if !((\vector == 8) || (\vector >= 10 && \vector <= 14) || (\vector == 17) || (\vector == 21) || (\vector == 29) || (\vector == 30))
        pushq $0
    .endif
    pushq $\vector
    jmp .Lfatal
.endm
.irp vector,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    exception \vector
.endr
.Lunexpected:
    pushq $0
    pushq $255
.Lfatal:
    cli
    cld
    testb $3,24(%rsp)
    jz .Lkernel_fault
    movq (%rsp),%rax
    cmpq $2,%rax
    je .Lkernel_fault
    cmpq $8,%rax
    je .Lkernel_fault
    cmpq $18,%rax
    je .Lkernel_fault
    cmpq $32,%rax
    jae .Lkernel_fault
    notq %rax
    jmp .Lresume_kernel
.Lkernel_fault:
    movq 0(%rsp), %rcx           /* vector */
    movq 8(%rsp), %rdx           /* error code */
    movq 16(%rsp), %r8           /* return address */
    andq $-16, %rsp
    subq $32, %rsp
    call idt__fatal
.Lfatal_halt:
    hlt
    jmp .Lfatal_halt

.Lspurious:
    iretq

.macro pic line
.Lpic\line:
    pushq $\line
    jmp .Lhandle_pic
.endm
.irp line,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15
    pic \line
.endr
.Lhandle_pic:
    cld
    pushq %rax
    pushq %rcx
    pushq %rdx
    pushq %rbx
    pushq %rbp
    pushq %rsi
    pushq %rdi
    pushq %r8
    pushq %r9
    pushq %r10
    pushq %r11
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, %r12
    subq $544, %rsp
    andq $-16, %rsp
    fxsave64 32(%rsp)
    movq 120(%r12), %rcx
    call idt__handle_irq
    fxrstor64 32(%rsp)
    cmpq $0,120(%r12)
    jne 1f
    testb $3,136(%r12)
    jnz .Lslice
1:  movq %r12, %rsp
.Lrestore_regs:
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %r11
    popq %r10
    popq %r9
    popq %r8
    popq %rdi
    popq %rsi
    popq %rbp
    popq %rbx
    popq %rdx
    popq %rcx
    popq %rax
    addq $8, %rsp
    iretq

.include "boot/tasks.s.inc"

.global tezz_irq_save
tezz_irq_save:
    pushfq
    popq %rax
    cli
    ret

.global tezz_irq_restore
tezz_irq_restore:
    testq $0x200, %rcx
    jz 1f
    sti
1:  xorl %eax, %eax
    ret

.global tezz_irq_enable
tezz_irq_enable:
    sti
    xorl %eax, %eax
    ret

.global tezz_cpu_pause
tezz_cpu_pause:
    pause
    xorl %eax, %eax
    ret

.global tezz_page_root
tezz_page_root:
    movq %cr4, %rax
    testq $0x1000, %rax          /* this kernel manages four-level tables */
    jnz 1f
    movq %cr3, %rax
    ret
1:  xorl %eax, %eax
    ret

.global tezz_invalidate_page
tezz_invalidate_page:
    invlpg (%rcx)
    xorl %eax, %eax
    ret

/* SysV C to C only. Hotplug runs on the same CPU, outside the ISR.
   Save the nonvolatile registers and return address on the outgoing stack.
   Interrupts may arrive on either stack. */
.global tezz_usb_switch
tezz_usb_switch:
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp, (%rdi)
    movq %rsi, %rsp
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    ret
