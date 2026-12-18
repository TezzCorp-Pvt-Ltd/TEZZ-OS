/* One BSP. Only IRQ0 preempts ring 3. Layout matches Context in kernel/tasks.c. */
.section .bss
.balign 16
.skip 65536
.global task_stack_top
task_stack_top:
.Lkernel_fx: .skip 512
.Lkernel_rsp: .skip 8
.Lkernel_cr3: .skip 8
.Lcontext: .skip 8

.section .text
.global task_slice
task_slice:
    pushfq
    cli
    pushq %rbp
    pushq %rbx
    pushq %r12
    pushq %r13
    pushq %r14
    pushq %r15
    movq %rsp,.Lkernel_rsp(%rip)
    movq %cr3,%rax
    movq %rax,.Lkernel_cr3(%rip)
    fxsave64 .Lkernel_fx(%rip)
    movq %rdi,.Lcontext(%rip)
    movq %rsi,%cr3
    fxrstor64 176(%rdi)
    movq %rdi,%rsp
    jmp .Lrestore_regs

.Lslice:
    movq .Lcontext(%rip),%rdi
    fxsave64 176(%rdi)
    movq %r12,%rsi
    movl $21,%ecx
    rep movsq
    xorl %eax,%eax
    jmp .Lresume_kernel
.Luserexit:
    cld
    testb $3,8(%rsp)
    jz .Lunexpected
    movq .Lcontext(%rip),%rdi
    movq %rax,112(%rdi)
    movl $1,%eax
.Lresume_kernel:
    movq .Lkernel_cr3(%rip),%rcx
    movq %rcx,%cr3
    movq .Lkernel_rsp(%rip),%rsp
    fxrstor64 .Lkernel_fx(%rip)
    movw $16,%cx
    movw %cx,%ds
    movw %cx,%es
    movw %cx,%ss
    popq %r15
    popq %r14
    popq %r13
    popq %r12
    popq %rbx
    popq %rbp
    popfq
    ret
