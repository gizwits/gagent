#include "runtime.h"
#include "irq.h"
#include "kernel.h"
#include "platform.h"

#include <stdalign.h>
#include <stdlib.h>
#include <string.h>

#ifndef RADIO_HEAP_BYTES
#define RADIO_HEAP_BYTES (48 * 1024)
#endif

enum { HEAP_BYTES = RADIO_HEAP_BYTES, HEAP_ALIGNMENT = 16 };

struct heap_block {
    size_t size;
    struct heap_block *next;
    bool free;
} __attribute__((aligned(HEAP_ALIGNMENT)));

static alignas(HEAP_ALIGNMENT) unsigned char heap[HEAP_BYTES];
static struct heap_block *heap_first;

void *malloc(size_t size)
{
    if (size == 0 || size > HEAP_BYTES - sizeof(struct heap_block)) {
        return NULL;
    }
    size = (size + HEAP_ALIGNMENT - 1) & ~(size_t)(HEAP_ALIGNMENT - 1);
    const uint32_t state = c3_irq_lock();
    if (!heap_first) {
        heap_first = (struct heap_block *)heap;
        *heap_first = (struct heap_block){.size = sizeof(heap) - sizeof(*heap_first), .free = true};
    }
    for (struct heap_block *block = heap_first; block; block = block->next) {
        if (!block->free || block->size < size) {
            continue;
        }
        if (block->size - size >= sizeof(*block) + HEAP_ALIGNMENT) {
            struct heap_block *next = (struct heap_block *)((unsigned char *)(block + 1) + size);
            *next = (struct heap_block){.size = block->size - size - sizeof(*block),
                                       .next = block->next, .free = true};
            block->next = next;
            block->size = size;
        }
        block->free = false;
        c3_irq_unlock(state);
        return block + 1;
    }
    c3_irq_unlock(state);
    return NULL;
}

void free(void *ptr)
{
    if (!ptr) {
        return;
    }
    struct heap_block *released = (struct heap_block *)ptr - 1;
#ifdef GAGENTS_WIFI_PROVISION
    /* WPA, the radio driver and Security 2 share this RAM allocator. */
    volatile unsigned char *bytes = ptr;
    for (size_t i = 0; i < released->size; ++i) {
        bytes[i] = 0;
    }
#endif
    const uint32_t state = c3_irq_lock();
    released->free = true;
    for (struct heap_block *block = heap_first; block && block->next;) {
        if (block->free && block->next->free) {
            block->size += sizeof(*block) + block->next->size;
            block->next = block->next->next;
        } else {
            block = block->next;
        }
    }
    c3_irq_unlock(state);
}

void *calloc(size_t count, size_t size)
{
    if (size && count > SIZE_MAX / size) {
        return NULL;
    }
    void *memory = malloc(count * size);
    return memory ? memset(memory, 0, count * size) : NULL;
}

void *realloc(void *ptr, size_t size)
{
    if (!ptr) {
        return malloc(size);
    }
    if (size == 0) {
        free(ptr);
        return NULL;
    }
    size_t current_size = ((const struct heap_block *)ptr - 1)->size;
    if (size <= current_size) {
        return ptr;
    }
    void *replacement = malloc(size);
    if (replacement) {
        memcpy(replacement, ptr, current_size);
        free(ptr);
    }
    return replacement;
}

#if defined(GAGENTS_BLE_DIAG) || defined(GAGENTS_WIFI_STATION)
uint32_t radio_heap_free(size_t *largest)
{
    const uint32_t state = c3_irq_lock();
    size_t free_bytes = heap_first ? 0 : sizeof(heap) - sizeof(struct heap_block);
    size_t largest_block = free_bytes;
    for (const struct heap_block *block = heap_first; block; block = block->next) {
        if (block->free) {
            free_bytes += block->size;
            if (block->size > largest_block) {
                largest_block = block->size;
            }
        }
    }
    c3_irq_unlock(state);
    if (largest) {
        *largest = largest_block;
    }
    return free_bytes;
}
#endif

#ifdef GAGENTS_BLE_DIAG
void ble_report_free_ram(void)
{
    size_t largest_block;
    uint32_t free_bytes = radio_heap_free(&largest_block);
    ets_printf("BLE_RAM free_bytes=%lu largest_block=%lu\r\n",
               (unsigned long)free_bytes, (unsigned long)largest_block);
}
#endif

_Noreturn void __assert_func(const char *file, int line, const char *func, const char *expression)
{
#ifdef GAGENTS_WIFI_STATION
    extern _Noreturn void wifi_fatal(const char *, int);
    ets_printf("WIFI ASSERT file=%s line=%d function=%s\r\n", file, line, func);
    (void)expression;
    wifi_fatal("assert", line);
#else
    ets_printf("BLE assertion at %s:%d (%s) %s\r\n", file, line, func, expression);
    ble_fail("assertion");
#endif
}

bool ble_wait(uint64_t start, uint32_t timeout_ms)
{
    const uint64_t mask = (UINT64_C(1) << PLATFORM_TIMER_BITS) - 1;
    uint64_t elapsed = (kernel_now_ticks() - start) & mask;
    if (timeout_ms != UINT32_MAX && elapsed >= (uint64_t)timeout_ms * PLATFORM_TICKS_PER_MS) {
        return false;
    }
    if (c3_irq_in_handler() || c3_irq_lock() == 0) {
        ble_fail("blocking in controller critical section");
    }
    c3_irq_unlock(8);
    /* Let the other task run. Pending radio IRQs remain enabled while waiting. */
    kernel_sleep_ms(0);
    return true;
}

_Noreturn void ble_fail(const char *reason)
{
    ets_printf("BLE stopped: %s\r\n", reason);
    (void)c3_irq_lock();
    for (;;) {
        __asm__ volatile ("wfi");
    }
}
