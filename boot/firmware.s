.section .rodata
.balign 16
.Liwl8265:
    .incbin "vendor/intel/iwlwifi-8265-36.ucode"
.Liwl8265_end:
.balign 16
.global tezz_ibt_sfi, tezz_ibt_sfi_end, tezz_ibt_ddc, tezz_ibt_ddc_end
tezz_ibt_sfi:
    .incbin "vendor/intel/ibt-12-16.sfi"
tezz_ibt_sfi_end:
tezz_ibt_ddc:
    .incbin "vendor/intel/ibt-12-16.ddc"
tezz_ibt_ddc_end:
    .incbin "vendor/intel/LICENCE.iwlwifi-firmware"
    .byte 0
.text
.global tezz_iwl8265_image
tezz_iwl8265_image:
    leaq .Liwl8265(%rip), %rax
    ret

/* Kernel TezzNative ABI. One uncached dword per diagnostic sample. */
.global tezz_wifi_read32
tezz_wifi_read32:
    movl (%rcx), %eax
    ret
.global tezz_wifi_write32
tezz_wifi_write32:
    movl %edx, (%rcx)
    xor %eax, %eax
    ret

.global tezz_iwl8265_size
tezz_iwl8265_size:
    movq $(.Liwl8265_end - .Liwl8265), %rax
    ret
