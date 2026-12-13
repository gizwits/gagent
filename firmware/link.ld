OUTPUT_ARCH(riscv)
ENTRY(_start)

INCLUDE memory.ld

PHDRS
{
    image PT_LOAD FLAGS(5);
}

SECTIONS
{
    .image :
    {
        KEEP(*(.text.boot))
        *(.text .text.*)
        *(.rodata .rodata.* .srodata .srodata.*)
        . = ALIGN(4);
    } > iram :image

    .writable_globals (NOLOAD) :
    {
        *(.data .data.* .sdata .sdata.* .bss .bss.* .sbss .sbss.* COMMON)
    } > iram :NONE

    /* Reserve the last 4 KiB of shared SRAM for the stack on the data bus. */
    __stack_top = ORIGIN(dram) + LENGTH(dram);
    ASSERT(ORIGIN(iram) + SIZEOF(.image) - IRAM_TO_DRAM <= __stack_top - 0x1000,
           "The firmware image overlaps the stack")
    ASSERT(SIZEOF(.writable_globals) == 0, "Startup does not initialize writable globals")
}
