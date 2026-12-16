/* TEZZOS x64 BIOS loader. ELF segments are packed by tools/efi_image.py.
 * CD boots load 8 virtual sectors. The hybrid MBR contains the first 440
 * bytes with disk_mode set and reads the remaining seven sectors itself. */
.section .text
.code16
.global _start
_start:
    ljmp $0,$start16
    .org 8
    .long 0
image_lba: .long 0              /* El Torito boot info table, 2048-byte units */
image_size: .long 0
    .org 64
disk_mode: .byte 0
drive:     .byte 0
blocks:    .word 0              /* count of padded 32 KiB transfers */
expected:  .long 0              /* kernel dword sum */
    .ascii "TEZZBIOS"
start16:
    cli
    xorw %ax,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%ss
    movw $0x7c00,%sp
    cld
    sti
    movb %dl,drive
    movl image_lba,%eax
    testl %eax,%eax
    jz bad_image
    cmpb $0,disk_mode
    je cd_mode
    shll $2,%eax
    incl %eax
    movl %eax,lba
    movw $7,dap+2
    movw $0x7e0,dap+6
    call read
    movl lba,%eax
    addl $7,%eax
    movw $64,sectors
    jmp ready
cd_mode:
    addl $2,%eax
ready:
    movl %eax,lba
    movw $0x1000,dap+6
    cmpw $0x5a54,stage2
    jne bad_image
    movzwl blocks,%eax
    decl %eax
    cmpl $255,%eax
    ja bad_image
    incl %eax
    shll $15,%eax
    addl $4096,%eax
    cmpl image_size,%eax
    jne bad_image
    jmp enter
read:
    movw $dap,%si
    movb drive,%dl
    movb $0x42,%ah
    int $0x13
    jc io_error
    ret
bad_image:
    movw $invalid,%si
    jmp fail
io_error:
    movw $disk_error,%si
fail:
    cld
    lodsb
    testb %al,%al
    jz halt
    movw $7,%bx
    movb $14,%ah
    int $0x10
    jmp fail
halt:
    cli
    hlt
    jmp halt
.balign 8
dap: .byte 16,0
    .word 0,0,0
lba: .quad 0
sectors: .word 16
invalid: .asciz "TEZZOS: invalid boot image"
disk_error: .asciz "TEZZOS: BIOS disk read failed"
    .org 440
    .org 510
    .word 0xaa55
stage2: .word 0x5a54
enter:
    movl $0x80000000,%eax
    cpuid
    cmpl $0x80000001,%eax
    jb unsupported
    movl $0x80000001,%eax
    cpuid
    btl $29,%edx
    jnc unsupported
    movw $0x2401,%ax
    int $0x15
    jnc memory
    inb $0x92,%al
    andb $0xfe,%al
    orb $2,%al
    outb %al,$0x92
memory:
    /* BootInfo, pointers and up to 128 E820 entries below the stack.
     * Require contiguous RAM for the packed image and its entire BSS.
     * Exclude all addresses below 16 MiB from the physical allocator. */
    xorw %ax,%ax
    movw %ax,%es
    movw $0x2000,%di
    movw $0x1800,%cx
    rep stosw
    xorl %ebx,%ebx
    movw $0x4000,%di
map_next:
    movl $0xe820,%eax
    movl $0x534d4150,%edx
    movl $24,%ecx
    movl $1,20(%di)
    int $0x15
    jc map_end
    cmpl $0x534d4150,%eax
    jne map_error
    cmpl $20,%ecx
    jb map_error
    cmpl $24,%ecx
    jb map_kind
    testb $1,20(%di)
    jz map_skip
map_kind:
    movl $0,20(%di)
    cmpl $1,16(%di)
    jne reserved
    movl $0,16(%di)
    cmpl $0,4(%di)
    jne save
    movl (%di),%eax
    cmpl $0x1000000,%eax
    jae save
    movl $0x1000000,%edx
    subl %eax,%edx
    subl %edx,8(%di)
    sbbl $0,12(%di)
    jc map_skip
    cmpl $0x200000,%eax
    ja trim
    movb $1,available
trim:
    movl $0x1000000,(%di)
    jmp save
reserved:
    /* Refuse a reserved hole inside the image even if another E820
       entry reported the whole region as RAM. */
    cmpl $0,4(%di)
    jne classify
    movl (%di),%eax
    cmpl $0x1000000,%eax
    jae classify
    cmpl $0,12(%di)
    jne map_error
    cmpl $0,8(%di)
    je map_skip
    addl 8(%di),%eax
    jc map_error
    cmpl $0x200000,%eax
    ja map_error
classify:
    movl 16(%di),%eax
    subl $3,%eax
    cmpl $1,%eax
    ja unknown
    addl $2,%eax               /* E820 reclaim / NVS -> BootInfo 2 / 3 */
    movl %eax,16(%di)
    jmp save
unknown:
    movl $1,16(%di)
save:
    movw 0x2000,%si
    shlw $3,%si
    movw %di,0x3000(%si)
    incw 0x2000
    addw $24,%di
map_skip:
    testl %ebx,%ebx
    jz map_end
    cmpw $128,0x2000
    jae map_error
    decw calls
    jnz map_next
map_error:
    movw $no_ram,%si
    jmp fail
unsupported:
    movw $no_cpu,%si
    jmp fail
map_end:
    cmpb $1,available
    jne map_error
    movw $0x3000,0x2008
    movl $0xffff8000,0x2014
    movl $0x200000,0x2018
    movl $0x80000000,0x2020
    movl $-1,0x2024
    movw $2,0x2068
next_block:
    movw sectors,%ax
    movw %ax,dap+2
    call read
    movzwl sectors,%eax
    addl %eax,lba
    cli
    lgdt gdtr
    movl %cr0,%eax
    orl $1,%eax
    movl %eax,%cr0
    ljmp $8,$copy32

.code32
copy32:
    movw $16,%ax
    movw %ax,%ds
    movw %ax,%es
    cld
    movl dest,%edi
    movl $0x10000,%esi
    movl $8192,%ecx
    movl checksum,%edx
1:  lodsl
    addl %eax,%edx
    stosl
    decl %ecx
    jnz 1b
    movl %edx,checksum
    movl %edi,dest
    ljmp $24,$leave16
.code16
leave16:
    movw $32,%ax
    movw %ax,%ds
    movw %ax,%es
    movl %cr0,%eax
    andl $-2,%eax
    movl %eax,%cr0
    ljmp $0,$more
more:
    xorw %ax,%ax
    movw %ax,%ds
    movw %ax,%es
    sti
    decw blocks
    jnz next_block
    movl checksum,%eax
    cmpl expected,%eax
    jne bad_image

    /* Prefer a 1024x768 direct-color linear framebuffer. */
    movw $0x5000,%di
    movl $0x32454256,(%di)
    movw $0x4f00,%ax
    int $0x10
    cmpw $0x4f,%ax
    jne video_error
    movw 0x500e,%si
    movw 0x5010,%fs
    movw $0x5400,%di
    movw $256,%cx
    cld
1:  movw %fs:(%si),%ax
    stosw
    cmpw $-1,%ax
    je modes_saved
    addw $2,%si
    loop 1b
modes_saved:
    movw $0x5400,%si
mode_next:
    cmpw $0x5600,%si
    jae video_error
    lodsw
    cmpw $-1,%ax
    je video_error
    movw %ax,%cx
    movw $0x5200,%di
    movw $0x4f01,%ax
    pushw %si
    pushw %cx
    int $0x10
    popw %cx
    popw %si
    cmpw $0x4f,%ax
    jne mode_next
    movb 0x5200,%al
    andb $0x91,%al
    cmpb $0x91,%al
    jne mode_next
    cmpl $0x03000400,0x5212
    jne mode_next
    cmpb $32,0x5219
    jne mode_next
    cmpb $6,0x521b
    jne mode_next
    cmpl $0x08081008,0x521f
    jne mode_next
    cmpw $8,0x5223
    jne mode_next
    movl 0x5228,%eax
    cmpl $0x1000000,%eax
    jb mode_next
    cmpl $0xff400000,%eax
    ja mode_next
    movl %eax,0x2030
    movzwl 0x5210,%eax
    cmpl $4096,%eax
    jb mode_next
    cmpl $16384,%eax
    ja mode_next
    movl %eax,0x2048
    movw %cx,%bx
    orw $0x4000,%bx
    movw $0x4f02,%ax
    int $0x10
    cmpw $0x4f,%ax
    jne video_error
    movl $0xffff8000,0x2034
    movw $1024,0x2038
    movw $768,0x2040
    movw $32,0x2050
    movl $0x08100801,0x2058
    movl $0x00000808,0x205c
    cli
    lgdt gdtr
    movl %cr0,%eax
    orl $1,%eax
    movl %eax,%cr0
    ljmp $8,$tables
video_error:
    movw $no_vbe,%si
    jmp fail
.balign 8
gdt:
    .quad 0,0x00cf9a000000ffff,0x00cf92000000ffff
    .quad 0x00009a000000ffff,0x000092000000ffff,0x00af9a000000ffff
gdtr: .word 47
    .long gdt
available: .byte 0
calls: .word 512
dest: .long 0x200000
checksum: .long 0
no_cpu: .asciz "TEZZOS needs x86-64"
no_ram: .asciz "TEZZOS: invalid E820 map or insufficient RAM"
no_vbe: .asciz "TEZZOS needs VBE 1024x768x32"

.code32
tables:
    movw $16,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%ss
    movl $0x7c00,%esp
    cld
    /* ACPI 5.2.5. Search the EBDA, then the legacy ROM range. Pass
       only the checksummed record to the kernel as an ACPI region. */
    movzwl 0x40e,%esi
    shll $4,%esi
    cmpl $0x80000,%esi
    jb rom
    cmpl $0x9fc00,%esi
    ja rom
    leal 1024(%esi),%edi
    call find_rsdp
    cmpl $0,0x2028
    jne paging
rom:
    movl $0xe0000,%esi
    movl $0x100000,%edi
    call find_rsdp
paging:
    xorl %eax,%eax
    movl $0x20000,%edi
    movl $8192,%ecx
    rep stosl
    /* Identity and HHDM share four 1 GiB directories. */
    movl $0x21003,0x20000
    movl $0x21003,0x20800
    movl $0x22003,0x21000
    movl $0x23003,0x21008
    movl $0x24003,0x21010
    movl $0x25003,0x21018
    movl $0x22000,%edi
    movl $0x83,%eax
    movl $2048,%ecx
1:  movl %eax,(%edi)
    addl $0x200000,%eax
    addl $8,%edi
    loop 1b
    movl $0x26003,0x20ff8
    movl $0x27003,0x26ff0
    movl $0x27000,%edi
    movl $0x200083,%eax
    movl $7,%ecx
2:  movl %eax,(%edi)
    addl $0x200000,%eax
    addl $8,%edi
    loop 2b
    movl %cr4,%eax
    orl $32,%eax
    movl %eax,%cr4
    movl $0x20000,%eax
    movl %eax,%cr3
    movl $0xc0000080,%ecx
    rdmsr
    orl $0x100,%eax
    wrmsr
    movl %cr0,%eax
    orl $0x80000000,%eax
    movl %eax,%cr0
    ljmp $40,$long_mode
find_rsdp:
    leal 20(%esi),%eax
    cmpl %edi,%eax
    ja rsdp_done
    cmpl $0x20445352,(%esi)
    jne advance
    cmpl $0x20525450,4(%esi)
    jne advance
    movl $20,%ecx
    cmpb $2,15(%esi)
    jb check_sum
    leal 36(%esi),%eax
    cmpl %edi,%eax
    ja advance
    movl 20(%esi),%ecx
    cmpl $36,%ecx
    jne advance
check_sum:
    xorl %eax,%eax
    xorl %edx,%edx
1:  addb (%esi,%edx),%al
    incl %edx
    cmpl %ecx,%edx
    jb 1b
    testb %al,%al
    jnz advance
    movl %esi,0x2028
    movl %esi,0x4c00
    movl %ecx,0x4c08
    movl $2,0x4c10
    movl 0x2000,%eax
    movl $0x4c00,0x3000(,%eax,8)
    incl 0x2000
rsdp_done:
    ret
advance:
    addl $16,%esi
    jmp find_rsdp
.code64
long_mode:
    movq $0x2000,%r8
    movabsq $0x545a554546493031,%r10
    movq $0xffffffff80000000,%rax
    jmp *%rax
    .org 4096
