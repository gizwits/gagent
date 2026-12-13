/*
 * Shared SRAM aliases begin at 0x40380000 and 0x3fca0000. This window
 * stays above the instruction cache and below the ROM's shared buffers.
 */
MEMORY
{
    iram (rx) : ORIGIN = 0x40380400, LENGTH = 0x2c00
    dram (rw) : ORIGIN = ORIGIN(iram) - IRAM_TO_DRAM, LENGTH = 0x3c00
}
