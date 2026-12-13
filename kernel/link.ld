OUTPUT_ARCH(riscv)
ENTRY(_start)

INCLUDE memory.ld

PHDRS
{
    image PT_LOAD FLAGS(5);
}

__iram_start = ORIGIN(iram);
__iram_end = ORIGIN(iram) + LENGTH(iram);
__dram_start = ORIGIN(dram);
__dram_end = ORIGIN(dram) + LENGTH(dram);

SECTIONS
{
    .image :
    {
        __image_start = .;
        __text_start = .;
        KEEP(*(.text.boot))
        *(.text .text.*)
        __text_end = .;
        __rodata_start = .;
        /* uart_write reads these strings through the data-bus alias. */
        *(.rodata.str*)
        __rodata_end = .;
        . = ALIGN(4);
        __image_end = .;
    } > iram :image

    /* Keep the stack and BSS clear of the packed image through both bus aliases. */
    .bss ALIGN(__image_end - IRAM_TO_DRAM, 16) (NOLOAD) : ALIGN(16)
    {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > dram :NONE

    .task_stacks (NOLOAD) : ALIGN(16)
    {
        __task_stacks_start = .;
        *(.task_stacks .task_stacks.*)
        . = ALIGN(16);
        __task_stacks_end = .;
    } > dram :NONE

    .scheduler_stack (NOLOAD) : ALIGN(16)
    {
        __scheduler_stack_bottom = .;
        . += 1024;
        __scheduler_stack_top = .;
    } > dram :NONE

    .unsupported_data (NOLOAD) :
    {
        *(.data .data.* .sdata .sdata.*)
        *(.rodata .rodata.* .srodata .srodata.*)
    } > dram :NONE

    ASSERT(SIZEOF(.unsupported_data) == 0, "The kernel image supports BSS and UART string literals only")
}
