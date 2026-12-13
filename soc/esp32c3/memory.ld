/* Both buses address the same physical SRAM in this window. */
MEMORY
{
    iram (rx) : ORIGIN = 0x40380400, LENGTH = 0x2c00
    dram (rw) : ORIGIN = ORIGIN(iram) - IRAM_TO_DRAM, LENGTH = 0x3c00
}
