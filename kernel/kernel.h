#ifndef GAGENTS_KERNEL_H
#define GAGENTS_KERNEL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KERNEL_STACK_ALIGNMENT 16
#define KERNEL_TASK_STACK \
    _Alignas(KERNEL_STACK_ALIGNMENT) __attribute__((section(".task_stacks")))

// The selected application implements this hook and registers its static tasks here.
void app_init(void);

// Each task needs a distinct, aligned static stack with a size divisible by 16.
bool kernel_task_create(void (*entry)(void), void *stack, size_t stack_size);

uint64_t kernel_now_ticks(void);
// Opaque identity of the running task, for task-only code.
void *kernel_current_task(void);

// Task-only calls. Absolute deadlines use SYSTIMER ticks and must be less than
// half a counter cycle away. A deadline that has already passed still yields.
void kernel_sleep_until(uint64_t deadline);
void kernel_sleep_ms(uint32_t ms);

#ifdef GAGENTS_KERNEL_WAIT
void *kernel_task_start(void (*entry)(void *), void *arg, unsigned priority,
                        void *stack, size_t stack_size);
void kernel_task_delete(void *handle);
bool kernel_task_alive(void *handle);

// Publish the wait with interrupts masked, then restore the saved IRQ state.
// The caller checks the wait condition while holding the same IRQ lock.
void kernel_wait_locked(const void *channel, uint64_t deadline, bool timed, uint32_t irq_state);
bool kernel_wake(const void *channel);
bool kernel_deadline_reached(uint64_t now, uint64_t deadline);
#endif

#endif
