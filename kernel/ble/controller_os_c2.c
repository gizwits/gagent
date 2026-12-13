#include <stdlib.h>

#include "controller_abi_c2.h"
#include "irq.h"
#include "kernel.h"
#include "peripherals.h"
#include "runtime.h"

#include "nimble/nimble_npl.h"

/* Keep the ROM's pointer-sized handles separate from the Host's inline NPL objects. */
struct controller_event {
    c2_ref *ref;
    struct ble_npl_event *native;
    c2_event_fn callback;
    void *arg;
    bool standalone;
};

struct standalone_event {
    struct controller_event state;
    struct ble_npl_event native;
};

struct controller_callout {
    struct ble_npl_callout native;
    struct controller_event event;
    c2_ref event_ref;
};

static struct ble_npl_eventq timer_queue;
static void (*controller_entry)(void *);
static void *controller_arg;
static void *controller_task_id;
static bool controller_ready;

void ble_controller_task(void)
{
    while (!controller_entry) {
        kernel_sleep_ms(0);
    }
    controller_task_id = kernel_current_task();
    controller_entry(controller_arg);
    ble_fail("controller task exited");
}

static int task_create(void *entry, const char *name, uint32_t stack_depth,
                       void *arg, uint32_t priority, void *handle, uint32_t core)
{
    (void)name;
    (void)priority;
    if (controller_entry || !entry || stack_depth > 4096 || core != 0) {
        return -1;
    }
    controller_arg = arg;
    controller_entry = (void (*)(void *))entry;
    if (handle) {
        *(void **)handle = &controller_entry;
    }
    return 1;
}

static void task_delete(void *handle)
{
    (void)handle;
    ble_fail("controller requested task deletion");
}

static int interrupt_alloc(int source, int flags, void (*handler)(void *), void *arg, void **handle)
{
    (void)flags;
    if (!handle) {
        return -1;
    }
    struct c3_irq *irq = c3_irq_claim((unsigned)source, handler, arg);
    if (!irq) {
        return -1;
    }
    *handle = irq;
    c3_irq_set_enabled(irq, true);
    return 0;
}

static int interrupt_free(void **handle)
{
    c3_irq_release(*handle);
    *handle = NULL;
    return 0;
}

static void assert_fail(uint32_t line, const char *function, uint32_t first, uint32_t second)
{
    ets_printf("BLE assert: %s:%u params=%x,%x\r\n", function, (unsigned)line,
               (unsigned)first, (unsigned)second);
    ble_fail("C2 controller assertion");
}

static uint32_t controller_random(void)
{
    return REG32(0x600260b0); /* SYSCON_RND_DATA_REG on ESP32-C2. */
}

static int ecc_key_pair(uint8_t *public_key, uint8_t *private_key)
{
    (void)public_key;
    (void)private_key;
    return -1;
}

static int ecc_dh_key(const uint8_t *peer_x, const uint8_t *peer_y,
                      const uint8_t *local_key, uint8_t *result)
{
    (void)peer_x;
    (void)peer_y;
    (void)local_key;
    (void)result;
    return -1;
}

static void reset_resolvable_private_address(void)
{
    const uint32_t state = c3_irq_lock();
    enum { CORE_RESET = 0x60026018, BLE_RPA_RESET = BIT(27) };
    REG32(CORE_RESET) |= BLE_RPA_RESET;
    REG32(CORE_RESET) &= ~BLE_RPA_RESET;
    c3_irq_unlock(state);
}

static void coex_status(uint32_t type, uint32_t status)
{
    (void)type;
    (void)status;
}

static void *controller_alloc(size_t size)
{
    void *allocation = calloc(1, size);
    if (!allocation) {
        ble_fail("C2 controller NPL allocation");
    }
    return allocation;
}

static void invoke_event(struct ble_npl_event *native)
{
    struct controller_event *event = ble_npl_event_get_arg(native);
    event->callback(event->ref);
}

static void eventq_init(c2_ref *ref)
{
    if (!ref->object) {
        ref->object = controller_alloc(sizeof(struct ble_npl_eventq));
        ble_npl_eventq_init(ref->object);
    }
}

static void eventq_deinit(c2_ref *ref)
{
    ble_npl_eventq_deinit(ref->object);
    free(ref->object);
    ref->object = NULL;
}

static c2_ref *eventq_get(c2_ref *ref, uint32_t timeout)
{
    if (controller_task_id && kernel_current_task() == controller_task_id) {
        /* The Controller task configures the link-layer HCI callbacks before entering this loop. */
        controller_ready = true;
    }
    const uint64_t start = kernel_now_ticks();
    do {
        /* ROM callouts without a queue still need service during HCI probes. */
        struct ble_npl_event *timer = ble_npl_eventq_get(&timer_queue, 0);
        if (timer) {
            ble_npl_event_run(timer);
        }
        struct ble_npl_event *native = ble_npl_eventq_get(ref->object, 0);
        if (native) {
            struct controller_event *event = ble_npl_event_get_arg(native);
            return event->ref;
        }
    } while (timeout && ble_wait(start, timeout));
    return NULL;
}

void c2_wait_for_controller(void)
{
    const uint64_t start = kernel_now_ticks();
    while (!controller_ready) {
        if (!ble_wait(start, 2000)) {
            ble_fail("C2 controller task readiness timeout");
        }
    }
}

static void eventq_put(c2_ref *queue, c2_ref *ref)
{
    struct controller_event *event = ref->object;
    ble_npl_eventq_put(queue->object, event->native);
}

static void eventq_remove(c2_ref *queue, c2_ref *ref)
{
    struct controller_event *event = ref->object;
    ble_npl_eventq_remove(queue->object, event->native);
}

static void eventq_put_to_front(c2_ref *queue_ref, c2_ref *ref)
{
    struct ble_npl_eventq *queue = queue_ref->object;
    struct controller_event *event = ref->object;
    struct ble_npl_event *native = event->native;
    const uint32_t state = c3_irq_lock();
    if (!native->queue) {
        native->queue = queue;
        native->next = queue->head;
        queue->head = native;
        if (!queue->tail) {
            queue->tail = native;
        }
    }
    c3_irq_unlock(state);
}

static bool eventq_is_empty(c2_ref *ref)
{
    return ble_npl_eventq_is_empty(ref->object);
}

static void event_run(c2_ref *ref)
{
    struct controller_event *event = ref->object;
    ble_npl_event_run(event->native);
}

static void event_init(c2_ref *ref, c2_event_fn callback, void *arg)
{
    struct controller_event *event = ref->object;
    if (!event) {
        struct standalone_event *allocation = controller_alloc(sizeof(*allocation));
        event = &allocation->state;
        ref->object = event;
        event->native = &allocation->native;
        event->ref = ref;
        event->standalone = true;
        ble_npl_event_init(event->native, invoke_event, event);
    }
    event->callback = callback;
    event->arg = arg;
}

static void event_deinit(c2_ref *ref)
{
    struct controller_event *event = ref->object;
    ble_npl_event_deinit(event->native);
    if (event->standalone) {
        free(event);
    }
    ref->object = NULL;
}

static void event_reset(c2_ref *ref)
{
    struct controller_event *event = ref->object;
    const uint32_t state = c3_irq_lock();
    if (event->native->queue) {
        ble_npl_eventq_remove(event->native->queue, event->native);
    }
    c3_irq_unlock(state);
}

static bool event_is_queued(c2_ref *ref)
{
    struct controller_event *event = ref->object;
    return ble_npl_event_is_queued(event->native);
}

static void *event_get_arg(c2_ref *ref)
{
    struct controller_event *event = ref->object;
    return event->arg;
}

static void event_set_arg(c2_ref *ref, void *arg)
{
    struct controller_event *event = ref->object;
    event->arg = arg;
}

static int mutex_init(c2_ref *ref)
{
    ref->object = controller_alloc(sizeof(struct ble_npl_mutex));
    return ble_npl_mutex_init(ref->object);
}

static int mutex_deinit(c2_ref *ref)
{
    const int result = ble_npl_mutex_deinit(ref->object);
    if (result == BLE_NPL_OK) {
        free(ref->object);
        ref->object = NULL;
    }
    return result;
}

static int mutex_pend(c2_ref *ref, uint32_t timeout)
{
    return ble_npl_mutex_pend(ref->object, timeout);
}

static int mutex_release(c2_ref *ref)
{
    return ble_npl_mutex_release(ref->object);
}

static int sem_init(c2_ref *ref, uint16_t tokens)
{
    ref->object = controller_alloc(sizeof(struct ble_npl_sem));
    return ble_npl_sem_init(ref->object, tokens);
}

static int sem_deinit(c2_ref *ref)
{
    const int result = ble_npl_sem_deinit(ref->object);
    if (result == BLE_NPL_OK) {
        free(ref->object);
        ref->object = NULL;
    }
    return result;
}

static int sem_pend(c2_ref *ref, uint32_t timeout)
{
    return ble_npl_sem_pend(ref->object, timeout);
}

static int sem_release(c2_ref *ref)
{
    return ble_npl_sem_release(ref->object);
}

static uint16_t sem_get_count(c2_ref *ref)
{
    return ble_npl_sem_get_count(ref->object);
}

static int callout_init(c2_ref *ref, c2_ref *queue, c2_event_fn callback, void *arg)
{
    struct controller_callout *callout = controller_alloc(sizeof(*callout));
    callout->event = (struct controller_event){
        .ref = &callout->event_ref,
        .native = &callout->native.event,
        .callback = callback,
        .arg = arg,
    };
    callout->event_ref.object = &callout->event;
    ref->object = callout;
    return ble_npl_callout_init(&callout->native, queue ? queue->object : &timer_queue,
                                invoke_event, &callout->event);
}

static int callout_reset(c2_ref *ref, uint32_t timeout)
{
    struct controller_callout *callout = ref->object;
    return ble_npl_callout_reset(&callout->native, timeout);
}

static void callout_stop(c2_ref *ref)
{
    struct controller_callout *callout = ref->object;
    ble_npl_callout_stop(&callout->native);
}

static void callout_deinit(c2_ref *ref)
{
    struct controller_callout *callout = ref->object;
    ble_npl_callout_deinit(&callout->native);
    free(callout);
    ref->object = NULL;
}

static void callout_mem_reset(c2_ref *ref)
{
    struct controller_callout *callout = ref->object;
    event_reset(&callout->event_ref);
}

static bool callout_is_active(c2_ref *ref)
{
    struct controller_callout *callout = ref->object;
    return ble_npl_callout_is_active(&callout->native);
}

static uint32_t callout_get_ticks(c2_ref *ref)
{
    struct controller_callout *callout = ref->object;
    return ble_npl_callout_get_ticks(&callout->native);
}

static uint32_t callout_remaining_ticks(c2_ref *ref, uint32_t now)
{
    struct controller_callout *callout = ref->object;
    return ble_npl_callout_remaining_ticks(&callout->native, now);
}

static void callout_set_arg(c2_ref *ref, void *arg)
{
    struct controller_callout *callout = ref->object;
    callout->event.arg = arg;
}

static int time_convert(uint32_t value, uint32_t *result)
{
    *result = value;
    return BLE_NPL_OK;
}

static uint32_t time_forever(void)
{
    return BLE_NPL_TIME_FOREVER;
}

static uint8_t is_critical(void)
{
    return ble_npl_hw_is_in_critical();
}

void c2_register_controller_ext(void)
{
    static struct c2_ext_funcs extensions = {
        .version = 0x20221122,
        .interrupt_alloc = interrupt_alloc,
        .interrupt_free = interrupt_free,
        .malloc = malloc,
        .free = free,
        .task_create = task_create,
        .task_delete = task_delete,
        .assert_fail = assert_fail,
        .random = controller_random,
        .ecc_gen_key_pair = ecc_key_pair,
        .ecc_gen_dh_key = ecc_dh_key,
        .reset_rpa = reset_resolvable_private_address,
        .magic = 0xa5a5a5a5,
    };
    if (esp_register_ext_funcs(&extensions) != 0) {
        ble_fail("C2 controller extension registration");
    }
}

void c2_register_controller_npl(void)
{
    static struct c2_npl_funcs functions = {
        .os_started = ble_npl_os_started,
        .get_current_task_id = ble_npl_get_current_task_id,
        .eventq_init = eventq_init,
        .eventq_deinit = eventq_deinit,
        .eventq_get = eventq_get,
        .eventq_put = eventq_put,
        .eventq_remove = eventq_remove,
        .event_run = event_run,
        .eventq_is_empty = eventq_is_empty,
        .event_init = event_init,
        .event_deinit = event_deinit,
        .event_reset = event_reset,
        .event_is_queued = event_is_queued,
        .event_get_arg = event_get_arg,
        .event_set_arg = event_set_arg,
        .mutex_init = mutex_init,
        .mutex_deinit = mutex_deinit,
        .mutex_pend = mutex_pend,
        .mutex_release = mutex_release,
        .sem_init = sem_init,
        .sem_deinit = sem_deinit,
        .sem_pend = sem_pend,
        .sem_release = sem_release,
        .sem_get_count = sem_get_count,
        .callout_init = callout_init,
        .callout_reset = callout_reset,
        .callout_stop = callout_stop,
        .callout_deinit = callout_deinit,
        .callout_mem_reset = callout_mem_reset,
        .callout_is_active = callout_is_active,
        .callout_get_ticks = callout_get_ticks,
        .callout_remaining_ticks = callout_remaining_ticks,
        .callout_set_arg = callout_set_arg,
        .time_get = ble_npl_time_get,
        .time_ms_to_ticks = time_convert,
        .time_ticks_to_ms = time_convert,
        .time_ms_to_ticks32 = ble_npl_time_ms_to_ticks32,
        .time_ticks_to_ms32 = ble_npl_time_ticks_to_ms32,
        .time_delay = ble_npl_time_delay,
        .hw_enter_critical = ble_npl_hw_enter_critical,
        .hw_exit_critical = ble_npl_hw_exit_critical,
        .get_time_forever = time_forever,
        .hw_is_in_critical = is_critical,
        .eventq_put_to_front = eventq_put_to_front,
    };
    ble_npl_eventq_init(&timer_queue);
    if (esp_register_npl_funcs(&functions) != 0) {
        ble_fail("C2 controller NPL registration");
    }
}

void c2_register_controller_coex(void)
{
    static struct c2_coex_funcs functions = {
        .magic = 0xfadebead,
        .version = 0x00010006,
        .status_set = coex_status,
        .status_clear = coex_status,
    };
    if (ble_osi_coex_funcs_register(&functions) != 0) {
        ble_fail("C2 controller coexistence registration");
    }
}
