    .section .text.boot, "ax", @progbits
    .option push
    .option norelax
    .globl _start
    .type _start, @function
_start:
    csrci mstatus, 8                # No interrupt handlers are installed.
    lla sp, __stack_top             # Private 16-byte-aligned RISC-V ABI stack.
    tail firmware_main

    .size _start, . - _start
    .option pop
