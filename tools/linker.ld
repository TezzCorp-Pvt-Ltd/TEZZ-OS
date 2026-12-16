/* TEZZ-OS Linker Script — x86_64 ELF kernel */
/* TEZZOS loader handoff (higher-half kernel at 0xFFFFFFFF80000000) */

OUTPUT_FORMAT("elf64-x86-64")
OUTPUT_ARCH(i386:x86-64)
ENTRY(_tezzos_entry)

PHDRS
{
    text    PT_LOAD FLAGS(5);   /* r-x */
    rodata  PT_LOAD FLAGS(4);   /* r-- */
    data    PT_LOAD FLAGS(6);   /* rw- */
    bss     PT_LOAD FLAGS(6);   /* rw- */
}

SECTIONS
{
    /* Higher-half kernel base: -2GB virtual offset */
    . = 0xFFFFFFFF80000000;

    /* ------ Text (code) section ------ */
    .text ALIGN(4096) : AT(ADDR(.text) - 0xFFFFFFFF80000000)
    {
        _kernel_start = .;
        *(.text._tezzos_entry)         /* Entry point first */
        *(.text*)
    } :text

    /* ------ Read-only data ------ */
    .rodata ALIGN(4096) : AT(ADDR(.rodata) - 0xFFFFFFFF80000000)
    {
        *(.rodata*)
    } :rodata

    /* ------ Initialized data ------ */
    .data ALIGN(4096) : AT(ADDR(.data) - 0xFFFFFFFF80000000)
    {
        *(.data*)
    } :data

    /* ------ Uninitialized data ------ */
    .bss ALIGN(4096) : AT(ADDR(.bss) - 0xFFFFFFFF80000000)
    {
        _bss_start = .;
        *(.bss*)
        *(COMMON)
        _bss_end = .;
    } :bss

    _kernel_end = .;
    ASSERT(_tezzos_entry == _kernel_start, "BIOS entry must be at the kernel base")
    ASSERT(_kernel_end - _kernel_start <= 14M, "Kernel exceeds BIOS reserved memory")

    /* Discard debug/unneeded sections */
    /DISCARD/ :
    {
        *(.note*)
        *(.comment*)
        *(.eh_frame*)
    }
}
