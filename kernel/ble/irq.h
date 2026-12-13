#ifndef GAGENTS_BLE_C3_IRQ_H
#define GAGENTS_BLE_C3_IRQ_H

#include <stdbool.h>
#include <stdint.h>

struct c3_irq;

void c3_irq_init(void);
struct c3_irq *c3_irq_claim(unsigned source, void (*handler)(void *), void *arg);
#ifdef GAGENTS_WIFI_STATION
bool c3_irq_add_source(struct c3_irq *irq, unsigned source);
#endif
void c3_irq_set_enabled(struct c3_irq *irq, bool enabled);
void c3_irq_release(struct c3_irq *irq);
bool c3_irq_in_handler(void);

static inline uint32_t c3_irq_lock(void)
{
    uint32_t state;
    __asm__ volatile ("csrrci %0, mstatus, 8" : "=r"(state) :: "memory");
    return state & 8;
}

static inline void c3_irq_unlock(uint32_t state)
{
    __asm__ volatile ("csrs mstatus, %0" :: "r"(state) : "memory");
}

#endif
