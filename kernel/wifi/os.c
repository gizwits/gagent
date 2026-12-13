#include "wifi_os.h"
#include "irq.h"
#include "kernel.h"
#include "platform.h"
#include "runtime.h"

#include "esp_err.h"
#include "esp_event.h"
#include "esp_private/wifi_os_adapter.h"
#include "rom/ets_sys.h"

#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

_Static_assert(ESP_WIFI_OS_ADAPTER_VERSION == 8, "Wi-Fi OS ABI version");
_Static_assert(offsetof(wifi_osi_funcs_t, _timer_arm) == 224, "Wi-Fi OS timer ABI");
#ifdef GAGENTS_WIFI_C2
_Static_assert(SOC_TIMER_HZ == 10400000, "C2 Wi-Fi microsecond conversion requires 10.4 MHz");
#endif

enum { DRIVER_SLOTS = 3, DRIVER_STACK_BYTES = 6144, TIMER_COUNT = 32, CPU_LINES = 32 };

struct wait {
    uint64_t deadline;
    bool timed;
};

static struct wait deadline_after(uint32_t ms)
{
    return (struct wait){kernel_now_ticks() + (uint64_t)ms * PLATFORM_TICKS_PER_MS,
                         ms != WIFI_WAIT_FOREVER};
}

// Returns with the IRQ state restored in both cases.
static bool block(const void *channel, struct wait wait, uint32_t flags)
{
    if (!flags || c3_irq_in_handler() || !kernel_current_task() ||
        (wait.timed && kernel_deadline_reached(kernel_now_ticks(), wait.deadline))) {
        c3_irq_unlock(flags);
        return false;
    }
    kernel_wait_locked(channel, wait.deadline, wait.timed, flags);
    return true;
}

struct queue {
    uint32_t capacity, item_size, first, count;
    char readers, writers;
    uint8_t items[];
};

void *wifi_queue_create(uint32_t length, uint32_t item_size)
{
    if (!length || item_size > (SIZE_MAX - sizeof(struct queue)) / length) {
        return NULL;
    }
    struct queue *queue = malloc(sizeof(*queue) + length * item_size);
    if (queue) {
        *queue = (struct queue){.capacity = length, .item_size = item_size};
    }
    return queue;
}

static int32_t queue_put(struct queue *queue, const void *item, uint32_t ms, bool front,
                         int32_t *woken)
{
    struct wait wait = deadline_after(ms);
    for (;;) {
        uint32_t flags = c3_irq_lock();
        if (queue->count < queue->capacity) {
            uint32_t index;
            if (front) {
                queue->first = queue->first ? queue->first - 1 : queue->capacity - 1;
                index = queue->first;
            } else {
                index = (queue->first + queue->count) % queue->capacity;
            }
            if (queue->item_size) {
                memcpy(queue->items + index * queue->item_size, item, queue->item_size);
            }
            ++queue->count;
            bool woke = kernel_wake(&queue->readers);
            if (woken && woke) {
                *woken = 1;
            }
            c3_irq_unlock(flags);
            return 1;
        }
        if (!block(&queue->writers, wait, flags)) {
            return 0;
        }
    }
}

int32_t wifi_queue_send(void *queue, void *item, uint32_t ms)
{
    return queue_put(queue, item, ms, false, NULL);
}

static int32_t queue_front(void *queue, void *item, uint32_t ms)
{
    return queue_put(queue, item, ms, true, NULL);
}

static int32_t queue_from_isr(void *queue, void *item, void *woken)
{
    return queue_put(queue, item, 0, false, woken);
}

int32_t wifi_queue_recv(void *object, void *item, uint32_t ms)
{
    struct queue *queue = object;
    struct wait wait = deadline_after(ms);
    for (;;) {
        uint32_t flags = c3_irq_lock();
        if (queue->count) {
            if (queue->item_size) {
                memcpy(item, queue->items + queue->first * queue->item_size, queue->item_size);
            }
            queue->first = (queue->first + 1) % queue->capacity;
            --queue->count;
            kernel_wake(&queue->writers);
            c3_irq_unlock(flags);
            return 1;
        }
        if (!block(&queue->readers, wait, flags)) {
            return 0;
        }
    }
}

static uint32_t queue_count(void *object)
{
    uint32_t flags = c3_irq_lock();
    uint32_t count = ((struct queue *)object)->count;
    c3_irq_unlock(flags);
    return count;
}

void *wifi_sem_create(uint32_t max, uint32_t initial)
{
    struct queue *queue = initial <= max ? wifi_queue_create(max, 0) : NULL;
    if (queue) {
        queue->count = initial;
    }
    return queue;
}

int32_t wifi_sem_give(void *sem)
{
    return wifi_queue_send(sem, NULL, 0);
}

int32_t wifi_sem_take(void *sem, uint32_t ms)
{
    return wifi_queue_recv(sem, NULL, ms);
}

// The fixed archive expects a pointer to a wrapper whose first field is the queue handle.
static void *driver_queue_create(int length, int item_size)
{
    if (length <= 0 || item_size < 0) {
        return NULL;
    }
    void **wrapper = calloc(2, sizeof(*wrapper));
    if (wrapper && !(*wrapper = wifi_queue_create(length, item_size))) {
        free(wrapper);
        return NULL;
    }
    return wrapper;
}

static void driver_queue_destroy(void *object)
{
    void **wrapper = object;
    if (wrapper) {
        free(*wrapper);
        free(wrapper);
    }
}

struct mutex {
    void *owner;
    unsigned depth;
    bool recursive;
};

static void *mutex_create(void)
{
    return calloc(1, sizeof(struct mutex));
}

static void *recursive_mutex_create(void)
{
    struct mutex *mutex = mutex_create();
    if (mutex) {
        mutex->recursive = true;
    }
    return mutex;
}

static int32_t mutex_lock(void *object)
{
    struct mutex *mutex = object;
    void *task = kernel_current_task();
    if (!task || c3_irq_in_handler()) {
        return 0;
    }
    for (;;) {
        uint32_t flags = c3_irq_lock();
        if (!mutex->owner || (mutex->recursive && mutex->owner == task)) {
            mutex->owner = task;
            ++mutex->depth;
            c3_irq_unlock(flags);
            return 1;
        }
        if (mutex->owner == task || !flags) {
            c3_irq_unlock(flags);
            return 0;
        }
        kernel_wait_locked(mutex, 0, false, flags);
    }
}

static int32_t mutex_unlock(void *object)
{
    struct mutex *mutex = object;
    uint32_t flags = c3_irq_lock();
    if (c3_irq_in_handler() || !mutex->owner || mutex->owner != kernel_current_task()) {
        c3_irq_unlock(flags);
        return 0;
    }
    if (!--mutex->depth) {
        mutex->owner = NULL;
        kernel_wake(mutex);
    }
    c3_irq_unlock(flags);
    return 1;
}

struct event_waiter {
    struct event_waiter *next;
    uint32_t mask, observed;
    bool all, clear, ready;
};

struct event_group {
    struct event_waiter *waiters;
    uint32_t bits;
    bool deleted;
};

static void *event_create(void)
{
    return calloc(1, sizeof(struct event_group));
}

static void event_delete(void *object)
{
    struct event_group *event = object;
    uint32_t flags = c3_irq_lock();
    event->deleted = true;
    bool empty = !event->waiters;
    kernel_wake(event);
    c3_irq_unlock(flags);
    if (empty) {
        free(event);
    }
}

static bool event_matches(uint32_t bits, uint32_t mask, bool all)
{
    return all ? (bits & mask) == mask : (bits & mask) != 0;
}

static uint32_t event_set(void *object, uint32_t bits)
{
    struct event_group *event = object;
    uint32_t flags = c3_irq_lock();
    event->bits |= bits;
    uint32_t clear = 0;
    for (struct event_waiter *w = event->waiters; w; w = w->next) {
        if (!w->ready && event_matches(event->bits, w->mask, w->all)) {
            w->ready = true;
            w->observed = event->bits;
            clear |= w->clear ? w->mask : 0;
        }
    }
    event->bits &= ~clear;
    uint32_t result = event->bits;
    kernel_wake(event);
    c3_irq_unlock(flags);
    return result;
}

static uint32_t event_clear(void *object, uint32_t bits)
{
    struct event_group *event = object;
    uint32_t flags = c3_irq_lock();
    uint32_t prior = event->bits;
    event->bits &= ~bits;
    c3_irq_unlock(flags);
    return prior;
}

static uint32_t event_wait(void *object, uint32_t mask, int clear, int all, uint32_t ms)
{
    struct event_group *event = object;
    struct wait wait = deadline_after(ms);
    uint32_t flags = c3_irq_lock();
    uint32_t result = event->bits;
    if (event_matches(result, mask, all)) {
        event->bits &= ~(clear ? mask : 0);
        c3_irq_unlock(flags);
        return result;
    }
    struct event_waiter waiter = {.next = event->waiters, .mask = mask,
                                  .clear = clear, .all = all};
    event->waiters = &waiter;
    while (!event->deleted && !waiter.ready) {
        bool resumed = block(event, wait, flags);
        flags = c3_irq_lock();
        if (!resumed) {
            break;
        }
    }
    result = waiter.ready ? waiter.observed : event->deleted ? 0 : event->bits;
    struct event_waiter **link = &event->waiters;
    while (*link != &waiter) {
        link = &(*link)->next;
    }
    *link = waiter.next;
    bool release = event->deleted && !event->waiters;
    c3_irq_unlock(flags);
    if (release) {
        free(event);
    }
    return result;
}

struct driver_task {
    void *task;
    void *sem;
};

static struct driver_task slots[DRIVER_SLOTS + 1];
static KERNEL_TASK_STACK uint8_t driver_stack[DRIVER_SLOTS][DRIVER_STACK_BYTES];

static int32_t task_create(void *entry, const char *name, uint32_t size, void *arg,
                           uint32_t priority, void *handle)
{
    (void)name;
    if (size > DRIVER_STACK_BYTES) {
        return 0;
    }
    for (unsigned i = 0; i < DRIVER_SLOTS; ++i) {
        if (!kernel_task_alive(slots[i].task)) {
            free(slots[i].sem);
            slots[i] = (struct driver_task){.task = kernel_task_start(
                (void (*)(void *))entry, arg, priority, driver_stack[i], DRIVER_STACK_BYTES)};
            if (handle) {
                *(void **)handle = slots[i].task;
            }
            return slots[i].task != NULL;
        }
    }
    return 0;
}

static int32_t task_create_pinned(void *entry, const char *name, uint32_t size, void *arg,
                                  uint32_t priority, void *handle, uint32_t core)
{
    (void)core;
    return task_create(entry, name, size, arg, priority, handle);
}

static void task_delete(void *handle)
{
    void *task = handle ? handle : kernel_current_task();
    for (unsigned i = 0; i < DRIVER_SLOTS; ++i) {
        if (slots[i].task == task) {
            free(slots[i].sem);
            slots[i] = (struct driver_task){0};
            kernel_task_delete(task);
            return;
        }
    }
}

static void *thread_sem(void)
{
    void *task = kernel_current_task();
    for (unsigned i = 0; i <= DRIVER_SLOTS; ++i) {
        if (slots[i].task == task || (i == DRIVER_SLOTS && !slots[i].task)) {
            slots[i].task = task;
            if (!slots[i].sem) {
                slots[i].sem = wifi_sem_create(1, 0);
            }
            return slots[i].sem;
        }
    }
    return NULL;
}

struct driver_irq {
    struct c3_irq *irq;
    void (*handler)(void *);
    void *arg;
    bool enabled;
};

static struct driver_irq lines[CPU_LINES];

static void irq_dispatch(void *arg)
{
    struct driver_irq *slot = arg;
    if (slot->handler) {
        slot->handler(slot->arg);
    }
}

static void set_intr(int32_t cpu, uint32_t source, uint32_t line, int32_t priority)
{
    (void)priority; // The C3 IRQ dispatcher uses a single level and never nests.
    if (cpu != 0 || !line || line >= CPU_LINES) {
        wifi_fatal("interrupt_route", (int)line);
    }
    uint32_t flags = c3_irq_lock();
    struct driver_irq *slot = &lines[line];
    if (!slot->irq) {
        slot->irq = c3_irq_claim(source, irq_dispatch, slot);
        if (!slot->irq) {
            wifi_fatal("interrupt_claim", (int)source);
        }
    } else if (!c3_irq_add_source(slot->irq, source)) {
        wifi_fatal("interrupt_share", (int)source);
    }
    c3_irq_set_enabled(slot->irq, slot->enabled && slot->handler);
    c3_irq_unlock(flags);
}

static void clear_intr(uint32_t source, uint32_t line)
{
    // The C3 driver masks the shared MAC/power CPU line when stopping.
    (void)source;
    (void)line;
}

static void set_isr(int32_t line, void *func, void *arg)
{
    if (line <= 0 || line >= CPU_LINES) {
        wifi_fatal("interrupt_handler", line);
    }
    uint32_t flags = c3_irq_lock();
    struct driver_irq *slot = &lines[line];
    slot->handler = (void (*)(void *))func;
    slot->arg = arg;
    if (slot->irq) {
        c3_irq_set_enabled(slot->irq, slot->enabled && slot->handler);
    }
    c3_irq_unlock(flags);
}

static void interrupts(uint32_t mask, bool enabled)
{
    uint32_t flags = c3_irq_lock();
    while (mask) {
        unsigned line = (unsigned)__builtin_ctz(mask);
        mask &= mask - 1;
        struct driver_irq *slot = &lines[line];
        slot->enabled = enabled;
        if (slot->irq) {
            c3_irq_set_enabled(slot->irq, enabled && slot->handler);
        }
    }
    c3_irq_unlock(flags);
}

static void ints_on(uint32_t mask) { interrupts(mask, true); }
static void ints_off(uint32_t mask) { interrupts(mask, false); }
static uint32_t int_disable(void *lock) { (void)lock; return c3_irq_lock(); }
static void int_restore(void *lock, uint32_t flags) { (void)lock; c3_irq_unlock(flags); }
static void *spin_create(void) { return malloc(1); }
static bool is_chip(void) { return true; }
static int32_t ms_ticks(uint32_t ms) { return (int32_t)ms; }
static int32_t max_priority(void) { return 25; }

static bool cannot_yield(void)
{
    uint32_t flags = c3_irq_lock();
    bool result = c3_irq_in_handler() || !flags;
    c3_irq_unlock(flags);
    return result;
}

struct timer_slot {
    ETSTimer *timer;
    uint64_t deadline;
    uint64_t period;
};

static struct timer_slot timers[TIMER_COUNT];
static KERNEL_TASK_STACK uint8_t timer_stack[4096];

static void timer_disarm(void *object)
{
    uint32_t flags = c3_irq_lock();
    for (unsigned i = 0; i < TIMER_COUNT; ++i) {
        if (timers[i].timer == object) {
            timers[i].timer = NULL;
            break;
        }
    }
    c3_irq_unlock(flags);
}

static void timer_setfn(void *object, void *function, void *arg)
{
    ETSTimer *timer = object;
    uint32_t flags = c3_irq_lock();
    timer_disarm(timer);
    timer->timer_func = (ETSTimerFunc *)function;
    timer->timer_arg = arg;
    c3_irq_unlock(flags);
}

static void timer_arm_ticks(void *object, uint64_t ticks, bool repeat)
{
    uint32_t flags = c3_irq_lock();
    timer_disarm(object);
    for (unsigned i = 0; i < TIMER_COUNT; ++i) {
        if (!timers[i].timer) {
            timers[i] = (struct timer_slot){object, kernel_now_ticks() + ticks, repeat ? ticks : 0};
            kernel_wake(timers);
            c3_irq_unlock(flags);
            return;
        }
    }
    wifi_fatal("timer_capacity", TIMER_COUNT);
}

static void timer_arm_ms(void *object, uint32_t ms, bool repeat)
{
    timer_arm_ticks(object, (uint64_t)ms * PLATFORM_TICKS_PER_MS, repeat);
}

static void timer_arm_us(void *object, uint32_t us, bool repeat)
{
#ifdef GAGENTS_WIFI_C2
    // 10.4 MHz is 52 ticks per 5 us. Round up so a timer cannot fire early.
    timer_arm_ticks(object, ((uint64_t)us * 52 + 4) / 5, repeat);
#else
    timer_arm_ticks(object, (uint64_t)us * (PLATFORM_TICKS_PER_MS / 1000), repeat);
#endif
}

static void timer_task(void *unused)
{
    (void)unused;
    for (;;) {
        uint32_t flags = c3_irq_lock();
        uint64_t now = kernel_now_ticks();
        struct timer_slot *next = NULL;
        for (unsigned i = 0; i < TIMER_COUNT; ++i) {
            struct timer_slot *slot = &timers[i];
            if (slot->timer && (!next || kernel_deadline_reached(next->deadline, slot->deadline))) {
                next = slot;
            }
        }
        if (!next || !kernel_deadline_reached(now, next->deadline)) {
            kernel_wait_locked(timers, next ? next->deadline : 0, next != NULL, flags);
            continue;
        }
        ETSTimerFunc *callback = next->timer->timer_func;
        void *arg = next->timer->timer_arg;
        if (next->period) {
            next->deadline += next->period;
            if (kernel_deadline_reached(now, next->deadline)) {
                next->deadline = now + next->period;
            }
        } else {
            next->timer = NULL;
        }
        c3_irq_unlock(flags);
        if (callback) {
            callback(arg);
        }
    }
}

void wifi_time_init(void)
{
    if (!kernel_task_start(timer_task, NULL, 22, timer_stack, sizeof(timer_stack))) {
        wifi_fatal("timer_task", 0);
    }
}

int64_t wifi_time_us(void)
{
    uint64_t time = kernel_now_ticks();
#ifdef GAGENTS_WIFI_C2
    return (int64_t)(time * 5 / 52);
#else
    return (int64_t)(time / (PLATFORM_TICKS_PER_MS / 1000));
#endif
}

uint32_t wifi_time_ms(void)
{
    return (uint32_t)((uint64_t)wifi_time_us() / 1000);
}

static int get_time(void *output)
{
    struct { uint64_t sec; suseconds_t usec; } *time = output;
    uint64_t now = (uint64_t)wifi_time_us();
    time->sec = now / 1000000;
    time->usec = (suseconds_t)(now % 1000000);
    return 0;
}

static unsigned long random_word(void) { return wifi_random(); }
#ifdef GAGENTS_WIFI_C2_LP_CLOCK
static uint32_t slow_clock(void) { return wifi_low_power_clock_cal(); }
#else
static uint32_t slow_clock(void) { return ((uint64_t)1000000 << 19) / 136000; }
#endif

static uint32_t free_heap(void) { return radio_heap_free(NULL); }
static void *zalloc(size_t size) { return calloc(1, size); }

static int nvs_open(const char *name, unsigned mode, uint32_t *handle)
{
    (void)name; (void)mode; (void)handle;
    return 0x1101; // ESP_ERR_NVS_NOT_INITIALIZED
}

static void noop(void) {}
static void ignore_log(unsigned int level, const char *tag, const char *format, ...)
{
    (void)level; (void)tag; (void)format;
}
static void ignore_logv(unsigned int level, const char *tag, const char *format, va_list args)
{
    (void)level; (void)tag; (void)format; (void)args;
}

static int no_coex(void) { return 0; }
static uint32_t no_coex_status(void) { return 0; }
static void coex_condition(uint32_t type, bool state) { (void)type; (void)state; }
static int coex_request(uint32_t event, uint32_t latency, uint32_t duration)
{
    (void)event; (void)latency; (void)duration; return 0;
}
static int coex_release(uint32_t event) { (void)event; return 0; }
static int coex_chan(uint8_t primary, uint8_t secondary) { (void)primary; (void)secondary; return 0; }
static int coex_duration(uint32_t event, uint32_t *duration) { (void)event; *duration = 0; return 0; }
static int coex_pti(uint32_t event, uint8_t *pti)
{
#ifdef GAGENTS_WIFI_C2
    // ECO4 ROM seeds event 15 with the default Wi-Fi PTI. The C2 IDF adapter preserves it.
    if (event == 15) {
        return 0;
    }
#endif
    (void)event;
    *pti = 0;
    return 0;
}
static void coex_status(uint32_t type, uint32_t status) { (void)type; (void)status; }
static int coex_interval(uint32_t interval) { (void)interval; return 0; }
static uint8_t no_coex_period(void) { return 0; }
static void *no_coex_phase(void) { return NULL; }
static int coex_cb(int type, int (*callback)(int)) { (void)type; (void)callback; return 0; }
static int coex_start(int (*callback)(void)) { (void)callback; return 0; }
static int coex_flexible(uint8_t value) { (void)value; return 0; }
static void *coex_phase(int index) { (void)index; return NULL; }

#ifdef GAGENTS_WIFI_SOFTAP
extern int32_t softap_event_post(const char *, int32_t, void *, size_t, uint32_t);
#define WIFI_EVENT_POST softap_event_post

esp_err_t esp_event_post(esp_event_base_t base, int32_t id, const void *data, size_t size,
                         uint32_t ticks)
{
    // The Wi-Fi event sink copies the event's fields before returning.
    return softap_event_post(base, id, (void *)data, size, ticks);
}
#else
extern int32_t station_event_post(const char *, int32_t, void *, size_t, uint32_t);
#define WIFI_EVENT_POST station_event_post
#endif

wifi_osi_funcs_t g_wifi_osi_funcs = {
    ._version = ESP_WIFI_OS_ADAPTER_VERSION,
    ._env_is_chip = is_chip,
    ._set_intr = set_intr,
    ._clear_intr = clear_intr,
    ._set_isr = set_isr,
    ._ints_on = ints_on,
    ._ints_off = ints_off,
    ._is_from_isr = cannot_yield,
    ._spin_lock_create = spin_create,
    ._spin_lock_delete = free,
    ._wifi_int_disable = int_disable,
    ._wifi_int_restore = int_restore,
    ._task_yield_from_isr = noop, // Wakes become runnable at the next cooperative switch.
    ._semphr_create = wifi_sem_create,
    ._semphr_delete = free,
    ._semphr_take = wifi_sem_take,
    ._semphr_give = wifi_sem_give,
    ._wifi_thread_semphr_get = thread_sem,
    ._mutex_create = mutex_create,
    ._recursive_mutex_create = recursive_mutex_create,
    ._mutex_delete = free,
    ._mutex_lock = mutex_lock,
    ._mutex_unlock = mutex_unlock,
    ._queue_create = wifi_queue_create,
    ._queue_delete = free,
    ._queue_send = wifi_queue_send,
    ._queue_send_from_isr = queue_from_isr,
    ._queue_send_to_back = wifi_queue_send,
    ._queue_send_to_front = queue_front,
    ._queue_recv = wifi_queue_recv,
    ._queue_msg_waiting = queue_count,
    ._event_group_create = event_create,
    ._event_group_delete = event_delete,
    ._event_group_set_bits = event_set,
    ._event_group_clear_bits = event_clear,
    ._event_group_wait_bits = event_wait,
    ._task_create_pinned_to_core = task_create_pinned,
    ._task_create = task_create,
    ._task_delete = task_delete,
    ._task_delay = kernel_sleep_ms,
    ._task_ms_to_tick = ms_ticks,
    ._task_get_current_task = kernel_current_task,
    ._task_get_max_priority = max_priority,
    ._malloc = malloc,
    ._free = free,
    ._event_post = WIFI_EVENT_POST,
    ._get_free_heap_size = free_heap,
    ._rand = wifi_random,
    ._dport_access_stall_other_cpu_start_wrap = noop,
    ._dport_access_stall_other_cpu_end_wrap = noop,
    ._wifi_apb80m_request = noop,
    ._wifi_apb80m_release = noop,
    ._phy_disable = wifi_radio_disable,
    ._phy_enable = wifi_radio_enable,
    ._phy_update_country_info = wifi_phy_country,
    ._read_mac = wifi_read_mac,
    ._timer_arm = timer_arm_ms,
    ._timer_disarm = timer_disarm,
    ._timer_done = timer_disarm,
    ._timer_setfn = timer_setfn,
    ._timer_arm_us = timer_arm_us,
    ._wifi_reset_mac = station_reset_mac,
    ._wifi_clock_enable = wifi_clock_on,
    ._wifi_clock_disable = wifi_clock_off,
    ._wifi_rtc_enable_iso = noop,
    ._wifi_rtc_disable_iso = noop,
    ._esp_timer_get_time = wifi_time_us,
    ._nvs_open = nvs_open,
    ._get_random = wifi_random_bytes,
    ._get_time = get_time,
    ._random = random_word,
    ._slowclk_cal_get = slow_clock,
    ._log_write = ignore_log,
    ._log_writev = ignore_logv,
    ._log_timestamp = wifi_time_ms,
    ._malloc_internal = malloc,
    ._realloc_internal = realloc,
    ._calloc_internal = calloc,
    ._zalloc_internal = zalloc,
    ._wifi_malloc = malloc,
    ._wifi_realloc = realloc,
    ._wifi_calloc = calloc,
    ._wifi_zalloc = zalloc,
    ._wifi_create_queue = driver_queue_create,
    ._wifi_delete_queue = driver_queue_destroy,
    ._coex_init = no_coex,
    ._coex_deinit = noop,
    ._coex_enable = no_coex,
    ._coex_disable = noop,
    ._coex_status_get = no_coex_status,
    ._coex_condition_set = coex_condition,
    ._coex_wifi_request = coex_request,
    ._coex_wifi_release = coex_release,
    ._coex_wifi_channel_set = coex_chan,
    ._coex_event_duration_get = coex_duration,
    ._coex_pti_get = coex_pti,
    ._coex_schm_status_bit_clear = coex_status,
    ._coex_schm_status_bit_set = coex_status,
    ._coex_schm_interval_set = coex_interval,
    ._coex_schm_interval_get = no_coex_status,
    ._coex_schm_curr_period_get = no_coex_period,
    ._coex_schm_curr_phase_get = no_coex_phase,
    ._coex_schm_process_restart = no_coex,
    ._coex_schm_register_cb = coex_cb,
    ._coex_register_start_cb = coex_start,
    ._coex_schm_flexible_period_set = coex_flexible,
    ._coex_schm_flexible_period_get = no_coex_period,
    ._coex_schm_get_phase_by_idx = coex_phase,
    ._magic = ESP_WIFI_OS_ADAPTER_MAGIC,
};
