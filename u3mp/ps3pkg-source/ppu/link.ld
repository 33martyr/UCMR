/* link.ld - the layer's image at a fixed address (both games' images end below 0x01500000):
 *   RX segment: the layer header (.ucmr_head, first), code, read-only data
 *   RW segment (64 KiB aligned): function descriptors, data, hook records, import table, config, TOC, bss
 * The maker copies both segments into the game's ELF; the header (glue.cpp) tells it where everything is.
 */
OUTPUT_FORMAT("elf64-powerpc")
ENTRY(ucmr_head)

PHDRS
{
    rx PT_LOAD FLAGS(5);
    rw PT_LOAD FLAGS(6);
}

SECTIONS
{
    . = 0x01800000;
    __ucmr_rx_start = .;
    .ucmr_head : { KEEP(*(.ucmr_head)) } :rx
    .text : { *(.text.ucmr_glue) *(.text.ucmr_hookentry) *(.text .text.*) } :rx
    .rodata : { *(.rodata .rodata.*) } :rx
    __ucmr_rx_end = .;

    . = ALIGN(0x10000);
    __ucmr_rw_start = .;
    .opd : { *(.opd) } :rw   /* empty with ELFv2; kept so a stray descriptor still lands in RW */
    .data : { *(.data .data.* .data.rel.ro .data.rel.ro.* .sdata .sdata.*) } :rw
    .ucmr_hooks : { __ucmr_hooks_start = .; KEEP(*(.ucmr_hooks)) __ucmr_hooks_end = .; } :rw
    .ucmr_imports : { KEEP(*(.ucmr_imports)) } :rw
    .ucmr_config : { KEEP(*(.ucmr_config)) } :rw
    .got : { *(.got) *(.toc) } :rw
    . = ALIGN(16);
    __ucmr_rw_file_end = .;
    .bss : { *(.sbss .sbss.* .bss .bss.* COMMON) } :rw
    . = ALIGN(16);
    __ucmr_rw_end = .;

    /DISCARD/ : { *(.comment) *(.note .note.*) *(.eh_frame .eh_frame_hdr) }
}
