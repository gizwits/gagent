#include "controller_abi.h"
#include "irq.h"
#include "kernel.h"
#include "peripherals.h"
#include "platform.h"
#include "runtime.h"

#include <stdlib.h>
#include <string.h>

struct queue {
    uint32_t capacity, item_size, count, read, write;
    unsigned char items[];
};

static void (*controller_entry)(void *);
static void *controller_arg;
static uint32_t saved_irq_state;
static unsigned critical_depth;
extern void c3_read_base_mac(uint8_t mac[6]);

void ble_controller_task(void)
{
    while (!controller_entry) {
        kernel_sleep_ms(0);
    }
    controller_entry(controller_arg);
    ble_fail("controller task exited");
}

static int task_create(void *entry, const char *name, uint32_t stack_depth,
                       void *arg, uint32_t priority, void *handle, uint32_t core)
{
    (void)name;
    (void)priority;
    if (controller_entry || !entry || stack_depth > 4096 || core != 0) {
        return 0;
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

static int interrupt_alloc(int cpu, int source, void (*handler)(void *), void *arg, void **handle)
{
    if (cpu != 0 || !handle) {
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

static int interrupt_free(void *handle)
{
    c3_irq_release(handle);
    return 0;
}

static int interrupt_enable(void *handle)
{
    c3_irq_set_enabled(handle, true);
    return 0;
}

static int interrupt_disable(void *handle)
{
    c3_irq_set_enabled(handle, false);
    return 0;
}

static void global_intr_disable(void)
{
    const uint32_t state = c3_irq_lock();
    if (critical_depth++ == 0) {
        saved_irq_state = state;
    }
}

static void global_intr_restore(void)
{
    if (critical_depth == 0) {
        ble_fail("unbalanced controller interrupt restore");
    }
    if (--critical_depth == 0) {
        c3_irq_unlock(saved_irq_state);
    }
}

static void task_yield(void)
{
    (void)ble_wait(kernel_now_ticks(), UINT32_MAX);
}

static void task_yield_from_isr(void)
{
    /* Runnable tasks resume at the next cooperative dispatch. */
}

static void *queue_create(uint32_t capacity, uint32_t item_size)
{
    if (!capacity || item_size > (SIZE_MAX - sizeof(struct queue)) / capacity) {
        return NULL;
    }
    struct queue *queue = malloc(sizeof(*queue) + capacity * item_size);
    if (queue) {
        *queue = (struct queue){.capacity = capacity, .item_size = item_size};
    }
    return queue;
}

static int queue_transfer(struct queue *queue, void *item, bool put, uint32_t timeout)
{
    const uint64_t start = timeout ? kernel_now_ticks() : 0;
    do {
        const uint32_t state = c3_irq_lock();
        const bool ready = put ? queue->count < queue->capacity : queue->count != 0;
        if (ready) {
            if (put) {
                if (queue->item_size) {
                    memcpy(queue->items + queue->write * queue->item_size, item, queue->item_size);
                }
                queue->write = (queue->write + 1) % queue->capacity;
                ++queue->count;
            } else {
                if (queue->item_size) {
                    memcpy(item, queue->items + queue->read * queue->item_size, queue->item_size);
                }
                queue->read = (queue->read + 1) % queue->capacity;
                --queue->count;
            }
        }
        c3_irq_unlock(state);
        if (ready) {
            return 1;
        }
    } while (timeout && ble_wait(start, timeout));
    return 0;
}

static int queue_send(void *queue, void *item, uint32_t timeout)
{
    return queue_transfer(queue, item, true, timeout);
}

static int queue_recv(void *queue, void *item, uint32_t timeout)
{
    return queue_transfer(queue, item, false, timeout);
}

static int queue_send_from_isr(void *queue, void *item, void *higher_priority_woken)
{
    (void)higher_priority_woken;
    return queue_send(queue, item, 0);
}

static int queue_recv_from_isr(void *queue, void *item, void *higher_priority_woken)
{
    (void)higher_priority_woken;
    return queue_recv(queue, item, 0);
}

static void *semaphore_create(uint32_t max, uint32_t initial)
{
    struct queue *queue = initial <= max ? queue_create(max, 0) : NULL;
    if (queue) {
        queue->count = initial;
    }
    return queue;
}

static int semaphore_take(void *semaphore, uint32_t timeout)
{
    return queue_recv(semaphore, NULL, timeout);
}

static int semaphore_give(void *semaphore)
{
    return queue_send(semaphore, NULL, 0);
}

static int semaphore_take_from_isr(void *semaphore, void *higher_priority_woken)
{
    return queue_recv_from_isr(semaphore, NULL, higher_priority_woken);
}

static int semaphore_give_from_isr(void *semaphore, void *higher_priority_woken)
{
    return queue_send_from_isr(semaphore, NULL, higher_priority_woken);
}

static void *mutex_create(void)
{
    return semaphore_create(1, 1);
}

static int mutex_lock(void *mutex)
{
    return semaphore_take(mutex, UINT32_MAX);
}

static int controller_mac(uint8_t mac[6])
{
    c3_read_base_mac(mac);
    mac[5] += 2; /* Four universal MAC addresses on this ESP32-C3 configuration. */
    return 0;
}

static void seed_random(unsigned seed)
{
    (void)seed;
}

static int controller_random(void)
{
    return (int)REG32(0x600260b0);
}

static uint32_t lpcycles_to_half_us(uint32_t cycles, uint32_t *error)
{
    if (error) {
        *error = 0;
    }
    return cycles * 2; /* 40 MHz XTAL divided to 1 MHz. */
}

static uint32_t half_us_to_lpcycles(uint32_t half_us)
{
    return half_us / 2;
}

static bool sleep_check_duration(int32_t *slots)
{
    (void)slots;
    return false;
}

static void no_action(void)
{
}

static void coex_wifi_sleep(bool sleep)
{
    (void)sleep;
}

static int coex_register(void *callback)
{
    (void)callback;
    return 0;
}

static void coex_status(uint32_t type, uint32_t status)
{
    (void)type;
    (void)status;
}

static uint32_t coex_interval(void)
{
    return 0;
}

static uint8_t coex_period(void)
{
    return 1;
}

static void *coex_phase(void)
{
    return NULL;
}

static bool coex_wakeup(void)
{
    return false;
}

static void rom_table_ready(void)
{
    ble_base_funcs_reset();
    ble_42_adv_funcs_reset();
    ble_init_funcs_reset();
    ble_con_funcs_reset();
}

static int64_t controller_time_us(void)
{
    return (int64_t)(kernel_now_ticks() / (PLATFORM_TICKS_PER_MS / 1000));
}

static void controller_assert(void)
{
    ble_fail("BTDM assertion");
}

struct btdm_osi controller_osi = {
    .magic = 0xfadebead,
    .version = 0x0001000b,
    .interrupt_alloc = interrupt_alloc,
    .interrupt_free = interrupt_free,
    .global_intr_disable = global_intr_disable,
    .global_intr_restore = global_intr_restore,
    .task_yield = task_yield,
    .task_yield_from_isr = task_yield_from_isr,
    .semphr_create = semaphore_create,
    .semphr_delete = free,
    .semphr_take_from_isr = semaphore_take_from_isr,
    .semphr_give_from_isr = semaphore_give_from_isr,
    .semphr_take = semaphore_take,
    .semphr_give = semaphore_give,
    .mutex_create = mutex_create,
    .mutex_delete = free,
    .mutex_lock = mutex_lock,
    .mutex_unlock = semaphore_give,
    .queue_create = queue_create,
    .queue_delete = free,
    .queue_send = queue_send,
    .queue_send_from_isr = queue_send_from_isr,
    .queue_recv = queue_recv,
    .queue_recv_from_isr = queue_recv_from_isr,
    .task_create = task_create,
    .task_delete = task_delete,
    .is_in_isr = c3_irq_in_handler,
    .malloc = malloc,
    .malloc_internal = malloc,
    .free = free,
    .read_efuse_mac = controller_mac,
    .srand = seed_random,
    .rand = controller_random,
    .lpcycles_2_hus = lpcycles_to_half_us,
    .hus_2_lpcycles = half_us_to_lpcycles,
    .sleep_check_duration = sleep_check_duration,
    .coex_wifi_sleep_set = coex_wifi_sleep,
    .coex_schm_register_btdm_callback = coex_register,
    .coex_schm_status_bit_set = coex_status,
    .coex_schm_status_bit_clear = coex_status,
    .coex_schm_interval_get = coex_interval,
    .coex_schm_curr_period_get = coex_period,
    .coex_schm_curr_phase_get = coex_phase,
    .interrupt_enable = interrupt_enable,
    .interrupt_disable = interrupt_disable,
    .hw_power_down = no_action,
    .hw_power_up = no_action,
    .delay_us = ets_delay_us,
    .rom_table_ready = rom_table_ready,
    .coex_bt_wakeup_request = coex_wakeup,
    .coex_bt_wakeup_request_end = no_action,
    .get_time_us = controller_time_us,
    .assert_fail = controller_assert,
};
