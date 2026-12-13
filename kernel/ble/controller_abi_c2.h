/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 * ESP-IDF v6.0.1 C2 parts: components/bt/controller/esp32c2/bt.c,
 * components/bt/include/esp32c2/include/esp_bt.h and
 * components/bt/porting/npl/freertos/include/nimble/nimble_npl_os.h.
 */
#ifndef GAGENTS_BLE_C2_CONTROLLER_ABI_H
#define GAGENTS_BLE_C2_CONTROLLER_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct c2_controller_config {
    uint32_t config_version;
    uint16_t ble_ll_resolv_list_size;
    uint16_t ble_hci_evt_hi_buf_count;
    uint16_t ble_hci_evt_lo_buf_count;
    uint8_t ble_ll_sync_list_cnt;
    uint8_t ble_ll_sync_cnt;
    uint16_t ble_ll_rsp_dup_list_count;
    uint16_t ble_ll_adv_dup_list_count;
    uint8_t ble_ll_tx_pwr_dbm;
    uint64_t rtc_freq;
    uint16_t ble_ll_sca;
    uint8_t ble_ll_scan_phy_number;
    uint16_t ble_ll_conn_def_auth_pyld_tmo;
    uint8_t ble_ll_jitter_usecs;
    uint16_t ble_ll_sched_max_adv_pdu_usecs;
    uint16_t ble_ll_sched_direct_adv_max_usecs;
    uint16_t ble_ll_sched_adv_max_usecs;
    uint16_t ble_scan_rsp_data_max_len;
    uint8_t ble_ll_cfg_num_hci_cmd_pkts;
    uint32_t ble_ll_ctrl_proc_timeout_ms;
    uint16_t nimble_max_connections;
    uint8_t ble_whitelist_size;
    uint16_t ble_acl_buf_size;
    uint16_t ble_acl_buf_count;
    uint16_t ble_hci_evt_buf_size;
    uint16_t ble_multi_adv_instances;
    uint16_t ble_ext_adv_max_size;
    uint16_t controller_task_stack_size;
    uint8_t controller_task_prio;
    uint8_t controller_run_cpu;
    uint8_t enable_qa_test;
    uint8_t enable_bqb_test;
    uint8_t enable_uart_hci;
    uint8_t ble_hci_uart_port;
    uint32_t ble_hci_uart_baud;
    uint8_t ble_hci_uart_data_bits;
    uint8_t ble_hci_uart_stop_bits;
    uint8_t ble_hci_uart_flow_ctrl;
    uint8_t ble_hci_uart_uart_parity;
    uint8_t enable_tx_cca;
    uint8_t cca_rssi_thresh;
    uint8_t sleep_en;
    uint8_t coex_phy_coded_tx_rx_time_limit;
    uint8_t dis_scan_backoff;
    uint8_t ble_scan_classify_filter_enable;
    uint8_t cca_drop_mode;
    int8_t cca_low_tx_pwr;
    uint8_t main_xtal_freq;
    uint8_t version_num;
    uint8_t ignore_wl_for_direct_adv;
    uint8_t csa2_select;
    uint8_t ble_aa_check;
    uint8_t ble_llcp_disc_flag;
    uint16_t scan_backoff_upperlimitmax;
    uint8_t vhci_enabled;
    uint32_t config_magic;
};

struct c2_ext_funcs {
    uint32_t version;
    int (*interrupt_alloc)(int, int, void (*)(void *), void *, void **);
    int (*interrupt_free)(void **);
    void *(*malloc)(size_t);
    void (*free)(void *);
    void (*reserved1)(int);
    int (*reserved2)(int, int (*)(void *), int (*)(void *, uint8_t), int (*)(void *, uint8_t), void *);
    int (*reserved3)(int, int32_t, uint8_t, uint8_t, int, int);
    int (*reserved4)(int);
    void (*reserved5)(int, uint8_t);
    void (*reserved6)(int, void *);
    int (*task_create)(void *, const char *, uint32_t, void *, uint32_t, void *, uint32_t);
    void (*task_delete)(void *);
    void (*assert_fail)(uint32_t, const char *, uint32_t, uint32_t);
    uint32_t (*random)(void);
    int (*ecc_gen_key_pair)(uint8_t *, uint8_t *);
    int (*ecc_gen_dh_key)(const uint8_t *, const uint8_t *, const uint8_t *, uint8_t *);
    void (*reset_rpa)(void);
    void (*track_pll_cap)(void);
    uint32_t magic;
};

/* The Controller ROM embeds one pointer for each NPL object. */
struct c2_npl_ref {
    void *object;
};

typedef struct c2_npl_ref c2_ref;
typedef void (*c2_event_fn)(c2_ref *);

struct c2_npl_funcs {
    bool (*os_started)(void);
    void *(*get_current_task_id)(void);
    void (*eventq_init)(c2_ref *);
    void (*eventq_deinit)(c2_ref *);
    c2_ref *(*eventq_get)(c2_ref *, uint32_t);
    void (*eventq_put)(c2_ref *, c2_ref *);
    void (*eventq_remove)(c2_ref *, c2_ref *);
    void (*event_run)(c2_ref *);
    bool (*eventq_is_empty)(c2_ref *);
    void (*event_init)(c2_ref *, c2_event_fn, void *);
    void (*event_deinit)(c2_ref *);
    void (*event_reset)(c2_ref *);
    bool (*event_is_queued)(c2_ref *);
    void *(*event_get_arg)(c2_ref *);
    void (*event_set_arg)(c2_ref *, void *);
    int (*mutex_init)(c2_ref *);
    int (*mutex_deinit)(c2_ref *);
    int (*mutex_pend)(c2_ref *, uint32_t);
    int (*mutex_release)(c2_ref *);
    int (*sem_init)(c2_ref *, uint16_t);
    int (*sem_deinit)(c2_ref *);
    int (*sem_pend)(c2_ref *, uint32_t);
    int (*sem_release)(c2_ref *);
    uint16_t (*sem_get_count)(c2_ref *);
    int (*callout_init)(c2_ref *, c2_ref *, c2_event_fn, void *);
    int (*callout_reset)(c2_ref *, uint32_t);
    void (*callout_stop)(c2_ref *);
    void (*callout_deinit)(c2_ref *);
    void (*callout_mem_reset)(c2_ref *);
    bool (*callout_is_active)(c2_ref *);
    uint32_t (*callout_get_ticks)(c2_ref *);
    uint32_t (*callout_remaining_ticks)(c2_ref *, uint32_t);
    void (*callout_set_arg)(c2_ref *, void *);
    uint32_t (*time_get)(void);
    int (*time_ms_to_ticks)(uint32_t, uint32_t *);
    int (*time_ticks_to_ms)(uint32_t, uint32_t *);
    uint32_t (*time_ms_to_ticks32)(uint32_t);
    uint32_t (*time_ticks_to_ms32)(uint32_t);
    void (*time_delay)(uint32_t);
    void (*hw_set_isr)(int, uint32_t);
    uint32_t (*hw_enter_critical)(void);
    void (*hw_exit_critical)(uint32_t);
    uint32_t (*get_time_forever)(void);
    uint8_t (*hw_is_in_critical)(void);
    void (*eventq_put_to_front)(c2_ref *, c2_ref *);
};

struct c2_coex_funcs {
    uint32_t magic;
    uint32_t version;
    void (*wifi_sleep_set)(bool);
    int (*conn_dyn_prio_get)(bool *, bool *);
    void (*status_set)(uint32_t, uint32_t);
    void (*status_clear)(uint32_t, uint32_t);
};

_Static_assert(offsetof(struct c2_controller_config, rtc_freq) == 24, "C2 config RTC ABI");
_Static_assert(offsetof(struct c2_controller_config, config_magic) == 108, "C2 config magic ABI");
_Static_assert(sizeof(struct c2_controller_config) == 112, "C2 config ABI size");
_Static_assert(sizeof(struct c2_ext_funcs) == 80, "C2 ext ABI size");
_Static_assert(offsetof(struct c2_ext_funcs, task_create) == 44, "C2 ext task ABI");
_Static_assert(sizeof(c2_ref) == 4, "C2 NPL handle ABI size");
_Static_assert(offsetof(struct c2_npl_funcs, eventq_put_to_front) == 176, "C2 NPL queue ABI");
_Static_assert(sizeof(struct c2_npl_funcs) == 180, "C2 NPL ABI size");
_Static_assert(sizeof(struct c2_coex_funcs) == 24, "C2 coex ABI size");

extern int esp_register_ext_funcs(struct c2_ext_funcs *);
extern int esp_register_npl_funcs(struct c2_npl_funcs *);
extern int ble_osi_coex_funcs_register(struct c2_coex_funcs *);
extern int esp_ble_rom_func_ptr_init_all(void);
extern int ble_controller_init(struct c2_controller_config *);
extern int ble_controller_enable(uint8_t mode);
extern int esp_ble_ll_set_public_addr(const uint8_t *addr);
extern void bt_bb_v2_init_cmplx(uint8_t);

void c2_register_controller_ext(void);
void c2_register_controller_npl(void);
void c2_register_controller_coex(void);
void c2_wait_for_controller(void);

#endif
