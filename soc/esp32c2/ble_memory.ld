MEMORY
{
    /* Reserve the cache, first 1 KiB, and high SRAM used by ROM. */
    iram (rx) : ORIGIN = 0x40380400, LENGTH = 0x403aeb70 - 0x40380400
    dram (rw) : ORIGIN = 0x3fca0400, LENGTH = LENGTH(iram)
    irom (rx) : ORIGIN = 0x42000000, LENGTH = 4M
    drom (r)  : ORIGIN = 0x3c000000, LENGTH = 4M
}
