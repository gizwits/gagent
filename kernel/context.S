#include "context.h"

    .section .text.kernel_context_switch, "ax", @progbits
    .globl kernel_context_switch
    .type kernel_context_switch, @function
kernel_context_switch:
    # The switch is a normal C call. Save the continuation and ABI-preserved registers.
    sw sp, CONTEXT_SP(a0)
    sw ra, CONTEXT_RA(a0)
    sw s0, CONTEXT_S(0)(a0)
    sw s1, CONTEXT_S(1)(a0)
    sw s2, CONTEXT_S(2)(a0)
    sw s3, CONTEXT_S(3)(a0)
    sw s4, CONTEXT_S(4)(a0)
    sw s5, CONTEXT_S(5)(a0)
    sw s6, CONTEXT_S(6)(a0)
    sw s7, CONTEXT_S(7)(a0)
    sw s8, CONTEXT_S(8)(a0)
    sw s9, CONTEXT_S(9)(a0)
    sw s10, CONTEXT_S(10)(a0)
    sw s11, CONTEXT_S(11)(a0)

    lw sp, CONTEXT_SP(a1)
    lw ra, CONTEXT_RA(a1)
    lw s0, CONTEXT_S(0)(a1)
    lw s1, CONTEXT_S(1)(a1)
    lw s2, CONTEXT_S(2)(a1)
    lw s3, CONTEXT_S(3)(a1)
    lw s4, CONTEXT_S(4)(a1)
    lw s5, CONTEXT_S(5)(a1)
    lw s6, CONTEXT_S(6)(a1)
    lw s7, CONTEXT_S(7)(a1)
    lw s8, CONTEXT_S(8)(a1)
    lw s9, CONTEXT_S(9)(a1)
    lw s10, CONTEXT_S(10)(a1)
    lw s11, CONTEXT_S(11)(a1)
    ret
    .size kernel_context_switch, . - kernel_context_switch
