#include "irq.h"
#include "kernel.h"
#include "platform.h"
#include "runtime.h"

#include "nimble/nimble_npl.h"

static struct ble_npl_callout *callouts;
static struct ble_npl_eventq default_queue;

struct ble_npl_eventq *nimble_port_get_dflt_eventq(void)
{
    return &default_queue;
}

bool ble_npl_os_started(void)
{
    return true;
}

void *ble_npl_get_current_task_id(void)
{
    return kernel_current_task();
}

void ble_npl_eventq_init(struct ble_npl_eventq *queue)
{
    *queue = (struct ble_npl_eventq){.eventq = true};
}

void ble_npl_eventq_deinit(struct ble_npl_eventq *queue)
{
    const uint32_t state = c3_irq_lock();
    while (queue->head) {
        ble_npl_eventq_remove(queue, queue->head);
    }
    queue->eventq = false;
    c3_irq_unlock(state);
}

static void deliver_callouts(void)
{
    const ble_npl_time_t now = ble_npl_time_get();
    struct ble_npl_callout **link = &callouts;
    while (*link) {
        struct ble_npl_callout *callout = *link;
        if ((ble_npl_stime_t)(now - callout->deadline) >= 0) {
            *link = callout->next;
            callout->active = false;
            ble_npl_eventq_put(callout->queue ? callout->queue : &default_queue, &callout->event);
        } else {
            link = &callout->next;
        }
    }
}

struct ble_npl_event *ble_npl_eventq_get(struct ble_npl_eventq *queue, ble_npl_time_t timeout)
{
    const uint64_t start = kernel_now_ticks();
    do {
        const uint32_t state = c3_irq_lock();
        deliver_callouts();
        struct ble_npl_event *event = queue->head;
        if (event) {
            ble_npl_eventq_remove(queue, event);
        }
        c3_irq_unlock(state);
        if (event) {
            return event;
        }
    } while (timeout && ble_wait(start, timeout));
    return NULL;
}

void ble_npl_eventq_put(struct ble_npl_eventq *queue, struct ble_npl_event *event)
{
    const uint32_t state = c3_irq_lock();
    if (!event->queue) {
        event->queue = queue;
        event->next = NULL;
        if (queue->tail) {
            queue->tail->next = event;
        } else {
            queue->head = event;
        }
        queue->tail = event;
    }
    c3_irq_unlock(state);
}

void ble_npl_eventq_remove(struct ble_npl_eventq *queue, struct ble_npl_event *event)
{
    const uint32_t state = c3_irq_lock();
    struct ble_npl_event *previous = NULL;
    for (struct ble_npl_event *current = queue->head; current; current = current->next) {
        if (current == event) {
            if (previous) {
                previous->next = event->next;
            } else {
                queue->head = event->next;
            }
            if (queue->tail == event) {
                queue->tail = previous;
            }
            event->queue = NULL;
            event->next = NULL;
            break;
        }
        previous = current;
    }
    c3_irq_unlock(state);
}

void ble_npl_event_init(struct ble_npl_event *event, ble_npl_event_fn *callback, void *arg)
{
    *event = (struct ble_npl_event){.callback = callback, .arg = arg};
}

void ble_npl_event_deinit(struct ble_npl_event *event)
{
    const uint32_t state = c3_irq_lock();
    if (event->queue) {
        ble_npl_eventq_remove(event->queue, event);
    }
    *event = (struct ble_npl_event){0};
    c3_irq_unlock(state);
}

bool ble_npl_event_is_queued(struct ble_npl_event *event)
{
    return event->queue != NULL;
}

void *ble_npl_event_get_arg(struct ble_npl_event *event)
{
    return event->arg;
}

void ble_npl_event_set_arg(struct ble_npl_event *event, void *arg)
{
    event->arg = arg;
}

bool ble_npl_eventq_is_empty(struct ble_npl_eventq *queue)
{
    const uint32_t state = c3_irq_lock();
    bool empty = queue->head == NULL;
    c3_irq_unlock(state);
    return empty;
}

void ble_npl_event_run(struct ble_npl_event *event)
{
    event->callback(event);
}

ble_npl_error_t ble_npl_mutex_init(struct ble_npl_mutex *mutex)
{
    *mutex = (struct ble_npl_mutex){0};
    return BLE_NPL_OK;
}

ble_npl_error_t ble_npl_mutex_pend(struct ble_npl_mutex *mutex, ble_npl_time_t timeout)
{
    if (c3_irq_in_handler()) {
        return BLE_NPL_ERR_IN_ISR;
    }
    void *self = kernel_current_task();
    const uint64_t start = kernel_now_ticks();
    do {
        if (!mutex->depth || mutex->owner == self) {
            mutex->owner = self;
            ++mutex->depth;
            return BLE_NPL_OK;
        }
    } while (timeout && ble_wait(start, timeout));
    return BLE_NPL_TIMEOUT;
}

ble_npl_error_t ble_npl_mutex_release(struct ble_npl_mutex *mutex)
{
    if (!mutex->depth || mutex->owner != kernel_current_task() || c3_irq_in_handler()) {
        return BLE_NPL_BAD_MUTEX;
    }
    --mutex->depth;
    return BLE_NPL_OK;
}

ble_npl_error_t ble_npl_mutex_deinit(struct ble_npl_mutex *mutex)
{
    return mutex->depth ? BLE_NPL_EBUSY : BLE_NPL_OK;
}

ble_npl_error_t ble_npl_sem_init(struct ble_npl_sem *sem, uint16_t tokens)
{
    sem->tokens = tokens;
    return BLE_NPL_OK;
}

ble_npl_error_t ble_npl_sem_pend(struct ble_npl_sem *sem, ble_npl_time_t timeout)
{
    const uint64_t start = kernel_now_ticks();
    do {
        const uint32_t state = c3_irq_lock();
        const bool ready = sem->tokens != 0;
        if (ready) {
            --sem->tokens;
        }
        c3_irq_unlock(state);
        if (ready) {
            return BLE_NPL_OK;
        }
    } while (timeout && ble_wait(start, timeout));
    return BLE_NPL_TIMEOUT;
}

ble_npl_error_t ble_npl_sem_release(struct ble_npl_sem *sem)
{
    const uint32_t state = c3_irq_lock();
    const bool room = sem->tokens != UINT16_MAX;
    if (room) {
        ++sem->tokens;
    }
    c3_irq_unlock(state);
    return room ? BLE_NPL_OK : BLE_NPL_EBUSY;
}

ble_npl_error_t ble_npl_sem_deinit(struct ble_npl_sem *sem)
{
    const uint32_t state = c3_irq_lock();
    sem->tokens = 0;
    c3_irq_unlock(state);
    return BLE_NPL_OK;
}

uint16_t ble_npl_sem_get_count(struct ble_npl_sem *sem)
{
    const uint32_t state = c3_irq_lock();
    uint16_t tokens = sem->tokens;
    c3_irq_unlock(state);
    return tokens;
}

int ble_npl_callout_init(struct ble_npl_callout *callout, struct ble_npl_eventq *queue,
                         ble_npl_event_fn *callback, void *arg)
{
    *callout = (struct ble_npl_callout){.queue = queue};
    ble_npl_event_init(&callout->event, callback, arg);
    return BLE_NPL_OK;
}

void ble_npl_callout_stop(struct ble_npl_callout *callout)
{
    const uint32_t state = c3_irq_lock();
    for (struct ble_npl_callout **link = &callouts; *link; link = &(*link)->next) {
        if (*link == callout) {
            *link = callout->next;
            callout->active = false;
            break;
        }
    }
    if (callout->event.queue) {
        ble_npl_eventq_remove(callout->event.queue, &callout->event);
    }
    c3_irq_unlock(state);
}

void ble_npl_callout_deinit(struct ble_npl_callout *callout)
{
    ble_npl_callout_stop(callout);
}

ble_npl_error_t ble_npl_callout_reset(struct ble_npl_callout *callout, ble_npl_time_t ticks)
{
    if (ticks > INT32_MAX) {
        return BLE_NPL_EINVAL;
    }
    const uint32_t state = c3_irq_lock();
    ble_npl_callout_stop(callout);
    callout->deadline = ble_npl_time_get() + ticks;
    callout->next = callouts;
    callout->active = true;
    callouts = callout;
    c3_irq_unlock(state);
    return BLE_NPL_OK;
}

bool ble_npl_callout_is_active(struct ble_npl_callout *callout)
{
    return callout->active;
}

ble_npl_time_t ble_npl_callout_get_ticks(struct ble_npl_callout *callout)
{
    return callout->deadline;
}

ble_npl_time_t ble_npl_callout_remaining_ticks(struct ble_npl_callout *callout, ble_npl_time_t now)
{
    const ble_npl_stime_t remaining = (ble_npl_stime_t)(callout->deadline - now);
    return remaining > 0 ? (ble_npl_time_t)remaining : 0;
}

void ble_npl_callout_set_arg(struct ble_npl_callout *callout, void *arg)
{
    ble_npl_event_set_arg(&callout->event, arg);
}

ble_npl_time_t ble_npl_time_get(void)
{
    return (ble_npl_time_t)(kernel_now_ticks() / PLATFORM_TICKS_PER_MS);
}

ble_npl_error_t ble_npl_time_ms_to_ticks(uint32_t ms, ble_npl_time_t *ticks)
{
    *ticks = ms;
    return BLE_NPL_OK;
}

ble_npl_error_t ble_npl_time_ticks_to_ms(ble_npl_time_t ticks, uint32_t *ms)
{
    *ms = ticks;
    return BLE_NPL_OK;
}

ble_npl_time_t ble_npl_time_ms_to_ticks32(uint32_t ms)
{
    return ms;
}

uint32_t ble_npl_time_ticks_to_ms32(ble_npl_time_t ticks)
{
    return ticks;
}

void ble_npl_time_delay(ble_npl_time_t ticks)
{
    kernel_sleep_ms(ticks);
}

uint32_t ble_npl_hw_enter_critical(void)
{
    return c3_irq_lock();
}

void ble_npl_hw_exit_critical(uint32_t state)
{
    c3_irq_unlock(state);
}

bool ble_npl_hw_is_in_critical(void)
{
    uint32_t state = c3_irq_lock();
    c3_irq_unlock(state);
    return state == 0;
}
