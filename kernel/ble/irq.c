#include "irq.h"
#include "ble_hw.h"
#include "platform.h"

enum {
    CPU_IRQ_FIRST = 1,
    CPU_IRQ_COUNT = 8,
    IRQ_PRIORITY = 3,
};

struct c3_irq {
    void (*handler)(void *);
    void *arg;
    unsigned source;
#ifdef GAGENTS_WIFI_STATION
    uint64_t sources;
#endif
};

static struct c3_irq irqs[CPU_IRQ_COUNT];
static volatile bool in_handler;
extern const char c3_vector_table[];

void c3_irq_init(void)
{
    (void)c3_irq_lock();
    REG32(INT_ENABLE) = 0;
    REG32(INT_THRESHOLD) = 1;
    for (unsigned source = 0; source < SOURCE_COUNT; ++source) {
        REG32(INT_MATRIX + 4 * source) = 0;
    }
    __asm__ volatile ("csrw mtvec, %0" :: "r"((uintptr_t)c3_vector_table | 1) : "memory");
    c3_irq_unlock(8);
}

struct c3_irq *c3_irq_claim(unsigned source, void (*handler)(void *), void *arg)
{
    if (source >= SOURCE_COUNT || !handler) {
        return 0;
    }
    const uint32_t state = c3_irq_lock();
    struct c3_irq *free_irq = 0;
    for (unsigned i = 0; i < CPU_IRQ_COUNT; ++i) {
#ifdef GAGENTS_WIFI_STATION
        if (irqs[i].sources & (UINT64_C(1) << source)) {
#else
        if (irqs[i].handler && irqs[i].source == source) {
#endif
            c3_irq_unlock(state);
            return 0;
        }
        if (!irqs[i].handler && !free_irq) {
            free_irq = &irqs[i];
        }
    }
    if (free_irq) {
        const unsigned line = CPU_IRQ_FIRST + (unsigned)(free_irq - irqs);
        *free_irq = (struct c3_irq){.handler = handler, .arg = arg, .source = source};
#ifdef GAGENTS_WIFI_STATION
        free_irq->sources = UINT64_C(1) << source;
#endif
        REG32(INT_TYPE) &= ~BIT(line);
        REG32(INT_PRIORITY + 4 * line) = IRQ_PRIORITY;
        REG32(INT_MATRIX + 4 * source) = line;
    }
    c3_irq_unlock(state);
    return free_irq;
}

#ifdef GAGENTS_WIFI_STATION
bool c3_irq_add_source(struct c3_irq *irq, unsigned source)
{
    if (source >= SOURCE_COUNT) {
        return false;
    }
    uint32_t flags = c3_irq_lock();
    uint64_t mask = UINT64_C(1) << source;
    for (unsigned i = 0; i < CPU_IRQ_COUNT; ++i) {
        if (&irqs[i] != irq && (irqs[i].sources & mask)) {
            c3_irq_unlock(flags);
            return false;
        }
    }
    unsigned line = CPU_IRQ_FIRST + (unsigned)(irq - irqs);
    irq->sources |= mask;
    REG32(INT_MATRIX + 4 * source) = line;
    c3_irq_unlock(flags);
    return true;
}
#endif

void c3_irq_set_enabled(struct c3_irq *irq, bool enabled)
{
    const uint32_t state = c3_irq_lock();
    const unsigned line = CPU_IRQ_FIRST + (unsigned)(irq - irqs);
    if (enabled) {
        REG32(INT_ENABLE) |= BIT(line);
    } else {
        REG32(INT_ENABLE) &= ~BIT(line);
    }
    c3_irq_unlock(state);
}

void c3_irq_release(struct c3_irq *irq)
{
    const uint32_t state = c3_irq_lock();
    c3_irq_set_enabled(irq, false);
#ifdef GAGENTS_WIFI_STATION
    for (unsigned source = 0; source < SOURCE_COUNT; ++source) {
        if (irq->sources & (UINT64_C(1) << source)) {
            REG32(INT_MATRIX + 4 * source) = 0;
        }
    }
    irq->sources = 0;
#else
    REG32(INT_MATRIX + 4 * irq->source) = 0;
#endif
    irq->handler = 0;
    c3_irq_unlock(state);
}

bool c3_irq_in_handler(void)
{
    return in_handler;
}

__attribute__((section(".text.boot.trap"), interrupt("machine")))
void c3_trap_entry(void)
{
    unsigned cause;
    __asm__ volatile ("csrr %0, mcause" : "=r"(cause));
    const unsigned line = cause & ~BIT(31);
    if ((cause & BIT(31)) && line >= CPU_IRQ_FIRST && line < CPU_IRQ_FIRST + CPU_IRQ_COUNT) {
        const struct c3_irq *irq = &irqs[line - CPU_IRQ_FIRST];
        if (irq->handler) {
            in_handler = true;
            irq->handler(irq->arg);
            in_handler = false;
            return;
        }
    }
    uart_write("BLE boot: unexpected trap\r\n");
    for (;;) {
        __asm__ volatile ("wfi");
    }
}
