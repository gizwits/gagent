#include "coexist.h"
#include "controller_abi.h"
#include "irq.h"
#include "wifi_os.h"

#include "esp_err.h"
#include "esp_private/wifi_os_adapter.h"

/*
 * C3 adapter ABI from ESP-IDF v6.0.1, components/esp_coex/include/private.
 * The packet arbitration comes from the fixed Espressif libcoexist.a.
 */
struct c3_coexist_osi {
    int32_t version;
    void (*yield_from_isr)(void);
    void *(*sem_create)(uint32_t, uint32_t);
    void (*sem_delete)(void *);
    int32_t (*sem_take_from_isr)(void *, void *);
    int32_t (*sem_give_from_isr)(void *, void *);
    int32_t (*sem_take)(void *, uint32_t);
    int32_t (*sem_give)(void *);
    int (*in_isr)(void);
    void *(*malloc_internal)(size_t);
    void (*free)(void *);
    int64_t (*time_us)(void);
    bool (*env_is_chip)(void);
    void (*timer_disarm)(void *);
    void (*timer_done)(void *);
    void (*timer_setfn)(void *, void *, void *);
    void (*timer_arm_us)(void *, uint32_t, bool);
    int (*debug_matrix_init)(int, int, bool);
    int (*xtal_freq_get)(void);
    int32_t magic;
};

_Static_assert(sizeof(struct c3_coexist_osi) == 80, "C3 coexistence OSI size");
_Static_assert(offsetof(struct c3_coexist_osi, timer_arm_us) == 64, "C3 coexistence timer slot");

extern struct btdm_osi controller_osi;
extern int esp_coex_adapter_register(struct c3_coexist_osi *adapter);
extern int coex_pre_init(void);
extern void coex_deinit(void);
extern void coex_disable(void);
extern uint32_t coex_status_get(uint8_t bitmap);
extern int coex_wifi_request(uint32_t event, uint32_t latency, uint32_t duration);
extern int coex_wifi_release(uint32_t event);
extern int coex_wifi_channel_set(uint8_t primary, uint8_t secondary);
extern int coex_event_duration_get(uint32_t event, uint32_t *duration);
extern int coex_pti_get(uint32_t event, uint8_t *pti);
extern void coex_schm_status_bit_clear(uint32_t type, uint32_t status);
extern void coex_schm_status_bit_set(uint32_t type, uint32_t status);
extern int coex_schm_interval_set(uint32_t interval);
extern uint32_t coex_schm_interval_get(void);
extern uint8_t coex_schm_curr_period_get(void);
extern void *coex_schm_curr_phase_get(void);
extern int coex_schm_process_restart(void);
extern int coex_schm_register_callback(int type, void *callback);
extern int coex_register_start_cb(int (*callback)(void));

enum {
    COEX_OSI_VERSION = 2,
    COEX_RADIO_WIFI = 1u << 0,
    COEX_CALLBACK_BT = 1,
};

static struct c3_coexist_osi coexist_osi;

static int32_t sem_take_from_isr(void *semaphore, void *woken)
{
    // Semaphore give never blocks and leaves no writer to wake here.
    (void)woken;
    return wifi_sem_take(semaphore, 0);
}

static int32_t sem_give_from_isr(void *semaphore, void *woken)
{
    return g_wifi_osi_funcs._queue_send_from_isr(semaphore, NULL, woken);
}

static int in_isr(void)
{
    return c3_irq_in_handler();
}

static int debug_matrix_init(int event, int signal, bool reverse)
{
    (void)event;
    (void)signal;
    (void)reverse;
    return ESP_ERR_NOT_SUPPORTED;
}

static uint32_t wifi_status(void)
{
    return coex_status_get(COEX_RADIO_WIFI);
}

static int register_wifi_callback(int type, int (*callback)(int))
{
    return coex_schm_register_callback(type, (void *)callback);
}

static int register_bt_callback(void *callback)
{
    return coex_schm_register_callback(COEX_CALLBACK_BT, callback);
}

int provision_coexist_prepare(void)
{
    wifi_osi_funcs_t *wifi = &g_wifi_osi_funcs;
    coexist_osi = (struct c3_coexist_osi){
        .version = COEX_OSI_VERSION,
        .yield_from_isr = wifi->_task_yield_from_isr,
        .sem_create = wifi->_semphr_create,
        .sem_delete = wifi->_semphr_delete,
        .sem_take_from_isr = sem_take_from_isr,
        .sem_give_from_isr = sem_give_from_isr,
        .sem_take = wifi->_semphr_take,
        .sem_give = wifi->_semphr_give,
        .in_isr = in_isr,
        .malloc_internal = wifi->_malloc_internal,
        .free = wifi->_free,
        .time_us = wifi->_esp_timer_get_time,
        .timer_disarm = wifi->_timer_disarm,
        .timer_done = wifi->_timer_done,
        .timer_setfn = wifi->_timer_setfn,
        .timer_arm_us = wifi->_timer_arm_us,
        .debug_matrix_init = debug_matrix_init,
        .magic = 0xdeadbeaf,
    };
    int error = esp_coex_adapter_register(&coexist_osi);
    if (error) {
        return error;
    }
    error = coex_pre_init();
    if (error) {
        return error;
    }

    wifi->_coex_init = coex_init;
    wifi->_coex_deinit = coex_deinit;
    wifi->_coex_enable = coex_enable;
    wifi->_coex_disable = coex_disable;
    wifi->_coex_status_get = wifi_status;
    wifi->_coex_wifi_request = coex_wifi_request;
    wifi->_coex_wifi_release = coex_wifi_release;
    wifi->_coex_wifi_channel_set = coex_wifi_channel_set;
    wifi->_coex_event_duration_get = coex_event_duration_get;
    wifi->_coex_pti_get = coex_pti_get;
    wifi->_coex_schm_status_bit_clear = coex_schm_status_bit_clear;
    wifi->_coex_schm_status_bit_set = coex_schm_status_bit_set;
    wifi->_coex_schm_interval_set = coex_schm_interval_set;
    wifi->_coex_schm_interval_get = coex_schm_interval_get;
    wifi->_coex_schm_curr_period_get = coex_schm_curr_period_get;
    wifi->_coex_schm_curr_phase_get = coex_schm_curr_phase_get;
    wifi->_coex_schm_process_restart = coex_schm_process_restart;
    wifi->_coex_schm_register_cb = register_wifi_callback;
    wifi->_coex_register_start_cb = coex_register_start_cb;

    controller_osi.coex_schm_register_btdm_callback = register_bt_callback;
    controller_osi.coex_schm_status_bit_set = coex_schm_status_bit_set;
    controller_osi.coex_schm_status_bit_clear = coex_schm_status_bit_clear;
    controller_osi.coex_schm_interval_get = coex_schm_interval_get;
    controller_osi.coex_schm_curr_period_get = coex_schm_curr_period_get;
    controller_osi.coex_schm_curr_phase_get = coex_schm_curr_phase_get;
    return 0;
}
