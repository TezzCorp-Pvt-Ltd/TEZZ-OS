ENTRY(worker)
SECTIONS {
    . = 0;
    .text : { *(.text.start) *(.text*) *(.rodata*) }
    .mutable : { *(.data*) *(.bss*) *(COMMON) }
    ASSERT(SIZEOF(.mutable) == 0, "worker requires mutable static data")
    ASSERT(SIZEOF(.text) <= 65536, "worker too large")
    /DISCARD/ : { *(.comment*) *(.eh_frame*) *(.note*) }
}
