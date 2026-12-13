OUTPUT_ARCH(riscv)
ENTRY(_start)

INCLUDE ble_memory.ld

__mmu_page_size = 0x10000;
__xip_offset = XIP_OFFSET;
IRAM_TO_DRAM = ORIGIN(iram) - ORIGIN(dram);

/* UART strings in this build already have a data-bus address. */
__rodata_start = 0;
__rodata_end = 0;

SECTIONS
{
    .iram :
    {
        KEEP(*(.text.boot.start))
        *(.text.boot .text.boot.*)
        *(.iram1 .iram1.* .btiram .btiram.* .phyiram .phyiram.*)
        *(.conn_iram1 .conn_iram1.* .isr_iram1 .isr_iram1.* .sleep_iram1 .sleep_iram1.*)
        . = ALIGN(16);
    } > iram

    .flash_text : AT(__xip_offset)
    {
        *(.text .text.*)
        /* Wi-Fi keeps the flash cache enabled throughout radio operation. */
        *(.wifi0iram .wifi0iram.* .wifirxiram .wifirxiram.*)
        *(.wifislpiram .wifislpiram.* .wifiorslpiram .wifiorslpiram.*)
        *(.wifislprxiram .wifislprxiram.* .wifiextrairam .wifiextrairam.*)
        . = ALIGN(4);
    } > irom

    /* IROM and DROM share MMU indices. Place DROM after the last IROM page. */
    __rodata_offset = ALIGN(SIZEOF(.flash_text), __mmu_page_size);
    .flash_rodata ORIGIN(drom) + __rodata_offset : AT(__xip_offset + __rodata_offset)
    {
        *(.rodata .rodata.* .srodata .srodata.*)
        *(.rodata_wlog.* .rodata_wlog_*)
        . = ALIGN(16);
    } > drom

    .data ALIGN(ADDR(.iram) + SIZEOF(.iram) - IRAM_TO_DRAM, 16) :
        AT(LOADADDR(.flash_rodata) + SIZEOF(.flash_rodata))
    {
        __data_start = .;
        PROVIDE(__global_pointer$ = . + 0x800);
        *(.data .data.* .sdata .sdata.* .dram1 .dram1.*)
        . = ALIGN(4);
        __data_end = .;
    } > dram

    __data_load = ORIGIN(drom) + LOADADDR(.data) - __xip_offset;
    __xip_bytes = LOADADDR(.data) + SIZEOF(.data) - __xip_offset;

    .bss (NOLOAD) : ALIGN(16)
    {
        __bss_start = .;
        *(.bss .bss.* .sbss .sbss.* COMMON)
        . = ALIGN(4);
        __bss_end = .;
    } > dram

    .task_stacks (NOLOAD) : ALIGN(16)
    {
        *(.task_stacks .task_stacks.*)
        . = ALIGN(16);
    } > dram

    .scheduler_stack (NOLOAD) : ALIGN(16)
    {
        . += 4096;
        __scheduler_stack_top = .;
    } > dram

    ASSERT(__xip_offset % __mmu_page_size == 0, "XIP payload must start on a flash MMU page")
    ASSERT(SIZEOF(.iram) + 64 <= __xip_offset, "ROM image overlaps the XIP payload")
    ASSERT(__xip_offset + __xip_bytes <= 4M, "Image exceeds the 4 MiB flash")
}
