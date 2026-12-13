    .section .text.boot, "ax", @progbits
    .option push
    .option norelax
    .globl _start
    .type _start, @function
_start:
    # Mask machine interrupts globally on the ESP32-C3.
    csrci mstatus, 8
    lla sp, __scheduler_stack_top

    lla t0, __bss_start
    lla t1, __bss_end
.Lclear_bss:
    beq t0, t1, .Lbss_ready
    sw zero, 0(t0)
    addi t0, t0, 4
    j .Lclear_bss

.Lbss_ready:
    call platform_init
    tail kernel_main

    .size _start, . - _start
    .option pop
