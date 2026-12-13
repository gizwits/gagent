#ifndef GAGENTS_KERNEL_CONTEXT_H
#define GAGENTS_KERNEL_CONTEXT_H

#define CONTEXT_SP 0
#define CONTEXT_RA 4
#define CONTEXT_S(n) (8 + 4 * (n))

#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>

struct kernel_context {
    uintptr_t sp;
    void (*ra)(void);
    uintptr_t saved[12];
};

_Static_assert(sizeof(uintptr_t) == 4, "context switch requires RV32");
_Static_assert(offsetof(struct kernel_context, sp) == CONTEXT_SP, "SP offset");
_Static_assert(offsetof(struct kernel_context, ra) == CONTEXT_RA, "RA offset");
_Static_assert(offsetof(struct kernel_context, saved) == CONTEXT_S(0), "s0 offset");

void kernel_context_switch(struct kernel_context *previous, const struct kernel_context *next);
#endif

#endif
