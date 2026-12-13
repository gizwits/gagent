/*
 * SPDX-FileCopyrightText: 2015-2026 Espressif Systems (Shanghai) CO LTD
 * SPDX-License-Identifier: Apache-2.0
 *
 * ESP-IDF v6.0.1 (8c19b156084a0753687347cca1f5355782893533)
 * components/bt/controller/esp32c3/bt.c and
 * components/bt/include/esp32c3/include/esp_bt.h.
 * The field order and the two version words are part of the binary ABI.
 */
#ifndef GAGENTS_BLE_CONTROLLER_ABI_H
#define GAGENTS_BLE_CONTROLLER_ABI_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct btdm_config {
    uint32_t magic;
    uint32_t version;
    uint16_t controller_task_stack_size;
    uint8_t controller_task_prio;
    uint8_t controller_task_run_cpu;
    uint8_t bluetooth_mode;
    uint8_t ble_max_act;
    uint8_t sleep_mode;
    uint8_t sleep_clock;
    uint8_t ble_st_acl_tx_buf_nb;
    uint8_t ble_hw_cca_check;
    uint16_t ble_adv_dup_filt_max;
    bool coex_param_en;
    uint8_t ce_len_type;
    bool coex_use_hooks;
    uint8_t hci_tl_type;
    struct esp_bt_hci_tl *hci_tl_funcs;
    uint8_t txant_dft;
    uint8_t rxant_dft;
    uint8_t txpwr_dft;
    uint32_t cfg_mask;
    uint8_t scan_duplicate_mode;
    uint8_t scan_duplicate_type;
    uint16_t normal_adv_size;
    uint16_t mesh_adv_size;
    uint8_t coex_phy_coded_tx_rx_time_limit;
    uint32_t hw_target_code;
    uint8_t slave_ce_len_min;
    uint8_t hw_recorrect_en;
    uint8_t cca_thresh;
    uint16_t scan_backoff_upperlimitmax;
    uint16_t dup_list_refresh_period;
    bool ble_50_feat_supp;
    uint8_t ble_cca_mode;
    uint8_t ble_data_lenth_zero_aux;
    uint8_t ble_chan_ass_en;
    uint8_t ble_ping_en;
    uint8_t ble_llcp_disc_flag;
    bool run_in_flash;
    bool dtm_en;
    bool enc_en;
    bool qa_test;
    bool connect_en;
    bool scan_en;
    bool ble_aa_check;
    bool adv_en;
};

struct btdm_osi {
    uint32_t magic, version;
    int (*interrupt_alloc)(int, int, void (*)(void *), void *, void **);
    int (*interrupt_free)(void *);
    void (*interrupt_handler_set_rsv)(int, void (*)(void *), void *);
    void (*global_intr_disable)(void);
    void (*global_intr_restore)(void);
    void (*task_yield)(void);
    void (*task_yield_from_isr)(void);
    void *(*semphr_create)(uint32_t, uint32_t);
    void (*semphr_delete)(void *);
    int (*semphr_take_from_isr)(void *, void *);
    int (*semphr_give_from_isr)(void *, void *);
    int (*semphr_take)(void *, uint32_t);
    int (*semphr_give)(void *);
    void *(*mutex_create)(void);
    void (*mutex_delete)(void *);
    int (*mutex_lock)(void *);
    int (*mutex_unlock)(void *);
    void *(*queue_create)(uint32_t, uint32_t);
    void (*queue_delete)(void *);
    int (*queue_send)(void *, void *, uint32_t);
    int (*queue_send_from_isr)(void *, void *, void *);
    int (*queue_recv)(void *, void *, uint32_t);
    int (*queue_recv_from_isr)(void *, void *, void *);
    int (*task_create)(void *, const char *, uint32_t, void *, uint32_t, void *, uint32_t);
    void (*task_delete)(void *);
    bool (*is_in_isr)(void);
    int (*cause_sw_intr_to_core)(int, int);
    void *(*malloc)(size_t);
    void *(*malloc_internal)(size_t);
    void (*free)(void *);
    int (*read_efuse_mac)(uint8_t mac[6]);
    void (*srand)(unsigned int);
    int (*rand)(void);
    uint32_t (*lpcycles_2_hus)(uint32_t, uint32_t *);
    uint32_t (*hus_2_lpcycles)(uint32_t);
    bool (*sleep_check_duration)(int32_t *);
    void (*sleep_enter_phase1)(uint32_t);
    void (*sleep_enter_phase2)(void);
    void (*sleep_exit_phase1)(void);
    void (*sleep_exit_phase2)(void);
    void (*sleep_exit_phase3)(void);
    void (*coex_wifi_sleep_set)(bool);
    int (*coex_core_ble_conn_dyn_prio_get)(bool *, bool *);
    int (*coex_schm_register_btdm_callback)(void *);
    void (*coex_schm_status_bit_set)(uint32_t, uint32_t);
    void (*coex_schm_status_bit_clear)(uint32_t, uint32_t);
    uint32_t (*coex_schm_interval_get)(void);
    uint8_t (*coex_schm_curr_period_get)(void);
    void *(*coex_schm_curr_phase_get)(void);
    int (*interrupt_enable)(void *);
    int (*interrupt_disable)(void *);
    void (*hw_power_down)(void);
    void (*hw_power_up)(void);
    void (*backup_dma_copy)(uint32_t, uint32_t, uint32_t, bool);
    void *(*malloc_retention)(size_t);
    void (*delay_us)(uint32_t);
    void (*rom_table_ready)(void);
    bool (*coex_bt_wakeup_request)(void);
    void (*coex_bt_wakeup_request_end)(void);
    int64_t (*get_time_us)(void);
    void (*assert_fail)(void);
};

_Static_assert(sizeof(struct btdm_config) == 72, "BTDM config ABI size");
_Static_assert(offsetof(struct btdm_config, hw_target_code) == 44, "BTDM config ABI offset");
_Static_assert(offsetof(struct btdm_osi, task_create) == 100, "BTDM OSI task slot");
_Static_assert(offsetof(struct btdm_osi, malloc_internal) == 120, "BTDM OSI allocation slot");
_Static_assert(sizeof(struct btdm_osi) == 252, "BTDM OSI ABI size");

extern int btdm_osi_funcs_register(struct btdm_osi *);
extern void btdm_controller_rom_data_init(void);
extern int btdm_controller_init(struct btdm_config *);
extern int btdm_controller_enable(int);
extern bool btdm_lpclk_select_src(uint32_t);
extern bool btdm_lpclk_set_div(uint32_t);
extern void sdk_config_extend_set_pll_track(bool);
extern void ble_base_funcs_reset(void);
extern void ble_42_adv_funcs_reset(void);
extern void ble_init_funcs_reset(void);
extern void ble_con_funcs_reset(void);
extern void coex_pti_v2(void);

#endif
