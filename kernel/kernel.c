#include "kernel.h"

#include "context.h"
#include "platform.h"

#ifdef GAGENTS_KERNEL_WAIT
#include "irq.h"
#endif

#ifndef KERNEL_TASK_CAPACITY
#define KERNEL_TASK_CAPACITY 2
#endif

enum { TASK_COUNT = KERNEL_TASK_CAPACITY };

struct task {
    struct kernel_context context;
    void (*entry)(void);
    bool sleeping;
    uint64_t deadline;
#ifdef GAGENTS_KERNEL_WAIT
    void (*routine)(void *);
    void *arg;
    const void *channel;
    unsigned priority;
    bool active;
    bool timed;
#endif
};

static struct task tasks[TASK_COUNT];
static struct task *current_task;
static struct kernel_context scheduler_context;

static _Noreturn void task_start(void)
{
#ifdef GAGENTS_KERNEL_WAIT
    if (current_task->routine) {
        current_task->routine(current_task->arg);
    } else {
        current_task->entry();
    }
    kernel_task_delete(current_task);
#else
    current_task->entry();
    current_task->entry = NULL;
    kernel_context_switch(&current_task->context, &scheduler_context);
#endif
    __builtin_unreachable();
}

#ifdef GAGENTS_KERNEL_WAIT
static struct task *allocate_task(void *stack, size_t size, unsigned priority)
{
    if (!stack || !size || (uintptr_t)stack % KERNEL_STACK_ALIGNMENT ||
        size % KERNEL_STACK_ALIGNMENT || c3_irq_in_handler()) {
        return NULL;
    }
    for (size_t i = 0; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (!task->active) {
            *task = (struct task){
                .context.sp = (uintptr_t)stack + size,
                .context.ra = task_start,
                .priority = priority,
                .active = true,
            };
            return task;
        }
    }
    return NULL;
}

void *kernel_task_start(void (*entry)(void *), void *arg, unsigned priority,
                        void *stack, size_t size)
{
    struct task *task = entry ? allocate_task(stack, size, priority) : NULL;
    if (task) {
        task->routine = entry;
        task->arg = arg;
    }
    return task;
}

bool kernel_task_alive(void *handle)
{
    return handle && ((struct task *)handle)->active;
}

void kernel_task_delete(void *handle)
{
    struct task *task = handle ? handle : current_task;
    if (!task) {
        return;
    }
    uint32_t flags = c3_irq_lock();
    task->active = false;
    task->channel = NULL;
    c3_irq_unlock(flags);
    if (task == current_task) {
        kernel_context_switch(&task->context, &scheduler_context);
    }
}
#endif

bool kernel_task_create(void (*entry)(void), void *stack, size_t stack_size)
{
#ifdef GAGENTS_KERNEL_WAIT
    struct task *task = entry ? allocate_task(stack, stack_size, 0) : NULL;
    if (task) {
        task->entry = entry;
    }
    return task != NULL;
#else
    if (current_task || !entry || !stack || !stack_size
        || (uintptr_t)stack % KERNEL_STACK_ALIGNMENT || stack_size % KERNEL_STACK_ALIGNMENT) {
        return false;
    }

    for (size_t i = 0; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (!task->entry) {
            task->context.sp = (uintptr_t)stack + stack_size;
            task->context.ra = task_start;
            task->entry = entry;
            return true;
        }
    }
    return false;
#endif
}

uint64_t kernel_now_ticks(void)
{
#ifdef GAGENTS_KERNEL_WAIT
    // Foreground and ISR callers share the SYSTIMER snapshot registers.
    uint32_t flags = c3_irq_lock();
    uint64_t now = platform_now_ticks();
    c3_irq_unlock(flags);
    return now;
#else
    return platform_now_ticks();
#endif
}

void *kernel_current_task(void)
{
    return current_task;
}

void kernel_sleep_until(uint64_t deadline)
{
#ifdef GAGENTS_KERNEL_WAIT
    kernel_wait_locked(NULL, deadline, true, c3_irq_lock());
#else
    current_task->deadline = deadline;
    current_task->sleeping = true;
    kernel_context_switch(&current_task->context, &scheduler_context);
#endif
}

void kernel_sleep_ms(uint32_t ms)
{
    kernel_sleep_until(kernel_now_ticks() + (uint64_t)ms * PLATFORM_TICKS_PER_MS);
}

#ifdef GAGENTS_KERNEL_WAIT
bool kernel_deadline_reached(uint64_t now, uint64_t deadline)
#else
static bool deadline_reached(uint64_t now, uint64_t deadline)
#endif
{
    // The sign bit of the modular difference accounts for SYSTIMER rollover.
    const uint64_t half_cycle = UINT64_C(1) << (PLATFORM_TIMER_BITS - 1);
    return ((now - deadline) & half_cycle) == 0;
}

#ifdef GAGENTS_KERNEL_WAIT
void kernel_wait_locked(const void *channel, uint64_t deadline, bool timed, uint32_t irq_state)
{
    struct task *task = current_task;
    task->deadline = deadline;
    task->timed = timed;
    task->channel = channel;
    task->sleeping = true;
    c3_irq_unlock(irq_state);
    kernel_context_switch(&task->context, &scheduler_context);
}

bool kernel_wake(const void *channel)
{
    bool woke = false;
    uint32_t flags = c3_irq_lock();
    for (size_t i = 0; i < TASK_COUNT; ++i) {
        struct task *task = &tasks[i];
        if (task->active && task->sleeping && task->channel == channel) {
            task->channel = NULL;
            task->sleeping = false;
            woke = true;
        }
    }
    c3_irq_unlock(flags);
    return woke;
}
#endif

_Noreturn void kernel_main(void)
{
    app_init();

    size_t next = 0;
    for (;;) {
#ifdef GAGENTS_KERNEL_WAIT
        uint32_t flags = c3_irq_lock();
        uint64_t now = kernel_now_ticks();
        struct task *selected = NULL;
        for (size_t checked = 0; checked < TASK_COUNT; ++checked) {
            struct task *task = &tasks[(next + checked) % TASK_COUNT];
            if (task->active && (!task->sleeping ||
                (task->timed && kernel_deadline_reached(now, task->deadline))) &&
                (!selected || task->priority > selected->priority)) {
                selected = task;
            }
        }
        if (selected) {
            selected->sleeping = false;
            selected->channel = NULL;
            next = ((size_t)(selected - tasks) + 1) % TASK_COUNT;
        }
        current_task = selected;
        c3_irq_unlock(flags);
        if (selected) {
            kernel_context_switch(&scheduler_context, &selected->context);
        }
#else
        uint64_t now = kernel_now_ticks();
        for (size_t checked = 0; checked < TASK_COUNT; ++checked) {
            struct task *task = &tasks[next];
            next = (next + 1) % TASK_COUNT;
            if (task->entry && (!task->sleeping || deadline_reached(now, task->deadline))) {
                task->sleeping = false;
                current_task = task;
                kernel_context_switch(&scheduler_context, &task->context);
                break;
            }
        }
#endif
        // With no runnable task, keep polling SYSTIMER for the next deadline.
    }
}
