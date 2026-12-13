#include "irq.h"
#include "kernel.h"
#include "peripherals.h"
#include "platform.h"
#include "radio.h"
#include "runtime.h"

static KERNEL_TASK_STACK unsigned char controller_stack[4096];
static KERNEL_TASK_STACK unsigned char probe_stack[4096];
static volatile bool reset_complete;
static uint8_t complete_frame[7];

#ifndef GAGENTS_BLE_C2
enum {
    TARGET0_SOURCE = 37,
    TARGET0_HI = 0x6002301c,
    TARGET0_LO = 0x60023020,
    TARGET0_CONF = 0x60023034,
    TARGET0_LOAD = 0x60023050,
    TIMER_INT_ENABLE = 0x60023064,
    TIMER_INT_CLEAR = 0x6002306c,
    TARGET0_ENABLE = BIT(24),
};

static void sample_pc(void *arg)
{
    (void)arg;
    REG32(TIMER_INT_CLEAR) = 1;
    REG32(SYSTIMER_CONFIG) &= ~TARGET0_ENABLE;
    uintptr_t pc;
    __asm__ volatile ("csrr %0, mepc" : "=r"(pc));
    ets_printf("BLE controller: one-second PC 0x%08x\r\n", (unsigned)pc);
}

static struct c3_irq *start_sample(void)
{
    struct c3_irq *irq = c3_irq_claim(TARGET0_SOURCE, sample_pc, NULL);
    if (!irq) {
        return NULL;
    }
    uint64_t deadline = kernel_now_ticks() + 1000 * PLATFORM_TICKS_PER_MS;
    REG32(TARGET0_CONF) = 0;
    REG32(TARGET0_HI) = (uint32_t)(deadline >> 32);
    REG32(TARGET0_LO) = (uint32_t)deadline;
    REG32(TARGET0_LOAD) = 1;
    REG32(TIMER_INT_CLEAR) = 1;
    REG32(TIMER_INT_ENABLE) |= 1;
    c3_irq_set_enabled(irq, true);
    REG32(SYSTIMER_CONFIG) |= TARGET0_ENABLE;
    return irq;
}
#endif

static void send_available(void)
{
}

static int receive(uint8_t *packet, uint16_t length)
{
    if (length == sizeof(complete_frame) && packet[0] == 0x04 &&
        packet[1] == 0x0e && packet[2] == 0x04 && packet[4] == 0x03 &&
        packet[5] == 0x0c && packet[6] == 0) {
        for (unsigned i = 0; i < sizeof(complete_frame); ++i) {
            complete_frame[i] = packet[i];
        }
        reset_complete = true;
    } else if (length >= 3) {
        ets_printf("BLE VHCI RX: length=%u type=%02x event=%02x plen=%02x\r\n",
                   (unsigned)length, (unsigned)packet[0], (unsigned)packet[1], (unsigned)packet[2]);
    }
    return 0;
}

static void controller_probe(void)
{
    static const struct vhci_callback callback = {send_available, receive};
    uint8_t reset[] = {0x01, 0x03, 0x0c, 0x00};

#ifndef GAGENTS_BLE_C2
    struct c3_irq *sample = start_sample();
#endif
    c3_radio_start();
#ifndef GAGENTS_BLE_C2
    extern uint32_t g_bt_plf_log_level;
    g_bt_plf_log_level = 3;
#endif
    if (API_vhci_host_register_callback(&callback) != 0) {
        ble_fail("VHCI callback registration");
    }
    uint64_t start = kernel_now_ticks();
    while (!API_vhci_host_check_send_available()) {
        if (!ble_wait(start, 2000)) {
            ble_fail("VHCI command slot timeout");
        }
    }
    API_vhci_host_send_packet(reset, sizeof(reset));
    ets_printf("BLE controller: HCI Reset sent 01030c00\r\n");
    start = kernel_now_ticks();
    while (!reset_complete) {
        if (!ble_wait(start, 2000)) {
            ble_fail("HCI Reset completion timeout");
        }
    }
#ifndef GAGENTS_BLE_C2
    if (sample) {
        REG32(SYSTIMER_CONFIG) &= ~TARGET0_ENABLE;
        REG32(TIMER_INT_ENABLE) &= ~BIT(0);
        c3_irq_release(sample);
    }
#endif
    ets_printf("BLE controller: HCI Reset complete %02x%02x%02x%02x%02x%02x%02x\r\n",
               (unsigned)complete_frame[0], (unsigned)complete_frame[1], (unsigned)complete_frame[2],
               (unsigned)complete_frame[3], (unsigned)complete_frame[4], (unsigned)complete_frame[5],
               (unsigned)complete_frame[6]);
}

void app_init(void)
{
    c3_irq_init();
    if (!kernel_task_create(controller_probe, probe_stack, sizeof(probe_stack)) ||
        !kernel_task_create(ble_controller_task, controller_stack, sizeof(controller_stack))) {
        ble_fail("controller task creation");
    }
}
