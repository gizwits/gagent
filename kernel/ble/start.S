    .section .text.boot.start, "ax", @progbits
    .option push
    .option norelax
    .balign 4
    .globl _start
    .type _start, @function
_start:
    csrci mstatus, 8
    lla sp, __scheduler_stack_top
    lla gp, __global_pointer$
    call boot_init
    call platform_init
    tail kernel_main
    .size _start, . - _start
    .option pop

    .section .text.boot.vectors, "ax", @progbits
    .balign 256
    .option push
    .option norvc
    .globl c3_vector_table
    .type c3_vector_table, @function
c3_vector_table:
    .rept 32
    j c3_trap_entry
    .endr
    .size c3_vector_table, . - c3_vector_table
    .option pop
