#include "irq.h"
#include "ble_hw.h"
#include "kernel.h"
#include "platform.h"

static KERNEL_TASK_STACK unsigned char probe_stack[2048];
static volatile uint32_t initialized = UINT32_C(0x067251a5);
static volatile uint32_t cleared;
static volatile unsigned irq_deliveries;

static void probe_interrupt(void *arg)
{
    (void)arg;
    REG32(SOFTWARE_IRQ_TRIGGER) = 0;
    if (c3_irq_in_handler()) {
        ++irq_deliveries;
    }
}

static void boot_probe(void)
{
    if (initialized != UINT32_C(0x067251a5) || cleared != 0) {
        uart_write("BLE boot probe: RAM initialization failed\r\n");
        return;
    }
    uart_write("BLE boot probe: XIP, DROM, data and BSS ready\r\n");
    struct c3_irq *irq = c3_irq_claim(SOFTWARE_IRQ_SOURCE, probe_interrupt, 0);
    if (!irq) {
        uart_write("BLE boot probe: interrupt allocation failed\r\n");
        return;
    }
    c3_irq_set_enabled(irq, true);
    REG32(SOFTWARE_IRQ_TRIGGER) = 1;
    kernel_sleep_ms(20);
    c3_irq_release(irq);
    if (irq_deliveries != 1) {
        uart_write("BLE boot probe: interrupt delivery failed\r\n");
        return;
    }
    uart_write("BLE boot probe: interrupt delivered and kernel task woke\r\n");
}

void app_init(void)
{
    c3_irq_init();
    if (!kernel_task_create(boot_probe, probe_stack, sizeof(probe_stack))) {
        uart_write("BLE boot probe: task creation failed\r\n");
    }
}
