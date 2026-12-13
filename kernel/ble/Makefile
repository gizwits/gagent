PROJECT_ROOT := ../..
BUILD := ../../build
include ../../boards/target.mk

ifeq ($(SOC),esp32c2)
ifneq ($(IMAGE_FLASH_SIZE_MIB),4)
$(error The ESP32-C2 BLE port requires FLASH_SIZE_MIB=4)
endif
endif
ifeq ($(filter $(SOC),esp32c2 esp32c3),)
$(error Unsupported BLE target $(SOC))
endif

CROSS ?= riscv32-esp-elf-
ESPTOOL ?= esptool
PYTHON ?= python3
QEMU ?= qemu-system-riscv32
IDF_SOURCE ?= $(HOME)/.espressif/v6.0.1/esp-idf
BLE_DIAG ?= 0

OUT := $(TARGET_BUILD)/kernel/ble$(FLASH_VARIANT)
XIP_OFFSET := 0x10000
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
CFLAGS := -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -g -mno-relax \
          -msmall-data-limit=0 -ffreestanding -fno-stack-protector -fno-pic \
          -ffunction-sections -fdata-sections -Wall -Wextra
CPPFLAGS := $(SOC_CPPFLAGS) -I..
ifeq ($(BLE_DIAG),1)
OUT := $(OUT)/diag
CPPFLAGS += -DGAGENTS_BLE_DIAG
endif
ROM_FORMAT := --flash-mode $(FLASH_MODE) --flash-size $(IMAGE_FLASH_SIZE_MIB)MB \
              --flash-freq $(FLASH_FREQ_MHZ)m
BLE_LDSCRIPTS := link.ld $(SOC_DIR)/ble_memory.ld
LINK_LAYOUT := -L$(SOC_DIR) -Wl,--defsym,XIP_OFFSET=$(XIP_OFFSET),-T,link.ld
BOOT_OBJECTS := $(addprefix $(OUT)/,start.o boot.o irq.o kernel.o context.o kernel_platform.o)
PROBE_OBJECTS := $(BOOT_OBJECTS) $(OUT)/boot_probe.o
IDF_COMPS := $(IDF_SOURCE)/components
PHY_SOURCE := $(IDF_COMPS)/esp_phy/$(SOC)/phy_init_data.c
PHY_INCLUDES := -I. -I$(IDF_COMPS)/esp_phy/$(SOC)/include \
                -I$(IDF_COMPS)/esp_phy/include -I$(IDF_COMPS)/esp_common/include
ifeq ($(SOC),esp32c2)
CPPFLAGS += -DGAGENTS_BLE_C2=1 -DBOARD_UART_BAUD=$(CONSOLE_BAUD)
BTDM := $(IDF_COMPS)/bt/controller/lib_esp32c2/esp32c2-bt-lib/libble_app.a
BOOT_ROM := boot_rom_c2.ld
RADIO_ROM_PARTS := ld api.ld libgcc.ld version.ld eco4.ld ble-eco4.ld libc.ld \
                   libc-suboptimal_for_misaligned_mem.ld
RADIO_DRIVERS := radio_c2.o controller_os_c2.o hci_c2.o
RADIO_LDFLAGS := -Wl,--defsym,printf=ets_printf
RADIO_MIN_REV := 200
else
BTDM := $(IDF_COMPS)/bt/controller/lib_esp32c3_family/esp32c3/libbtdm_app.a
BOOT_ROM := boot_rom.ld
RADIO_ROM_PARTS := ld api.ld bt_funcs.ld libgcc.ld version.ld eco3.ld eco3_bt_funcs.ld \
                   libc.ld libc-suboptimal_for_misaligned_mem.ld
RADIO_DRIVERS := controller_os.o radio.o
RADIO_MIN_REV := 3
endif
PHY := $(IDF_COMPS)/esp_phy/lib/$(SOC)/libphy.a
BTBB := $(IDF_COMPS)/esp_phy/lib/$(SOC)/libbtbb.a
RADIO_LIBS := $(BTDM) $(PHY) $(BTBB)
ROM_DIR := $(IDF_COMPS)/esp_rom/$(SOC)/ld
RADIO_ROM := $(addprefix $(ROM_DIR)/$(SOC).rom.,$(RADIO_ROM_PARTS))
RADIO_OBJECTS := $(BOOT_OBJECTS) $(addprefix $(OUT)/,runtime.o $(RADIO_DRIVERS) phy_init_data.o)
ifeq ($(SOC),esp32c2)
RADIO_OBJECTS += $(OUT)/host/os_mempool.o
endif
CONTROLLER_OBJECTS := $(RADIO_OBJECTS) $(OUT)/controller_probe.o
ifeq ($(SOC),esp32c2)
CONTROLLER_OBJECTS += $(OUT)/npl.o
endif
LINK_RADIO = $(CC) $(CFLAGS) -nostdlib -Wl,--gc-sections,-Map,$(@:.elf=.map),--cref \
             $(LINK_LAYOUT) -Wl,--defsym,phy_printf=ets_printf $(RADIO_LDFLAGS) \
             $(addprefix -T,$(RADIO_ROM))
LINK_RADIO_LIBS := -Wl,--start-group $(RADIO_LIBS) -lgcc -Wl,--end-group

.DELETE_ON_ERROR:
.PHONY: all boot-probe test-boot controller-probe gatt-server check-sources
all: boot-probe
boot-probe: $(OUT)/boot_probe.bin
controller-probe: $(OUT)/controller_probe.bin
gatt-server: $(OUT)/gatt_server.bin

$(OUT):
	mkdir -p $@

$(OUT)/%.o: %.c Makefile $(TARGET_CONFIGS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/%.o: %.S Makefile $(TARGET_CONFIGS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/%.o: ../%.c Makefile $(TARGET_CONFIGS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/context.o: ../context.S Makefile $(TARGET_CONFIGS) | $(OUT)
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/boot_probe.elf: $(PROBE_OBJECTS) $(BLE_LDSCRIPTS) $(BOOT_ROM)
	$(CC) $(CFLAGS) -nostdlib -Wl,--gc-sections,-Map,$(@:.elf=.map) \
		$(LINK_LAYOUT) -T$(BOOT_ROM) \
		-o $@ $(PROBE_OBJECTS) -lgcc

check-sources:
	$(PYTHON) check_sources.py "$(IDF_SOURCE)" $(SOC)

$(OUT)/radio.o $(OUT)/radio_c2.o: CPPFLAGS += $(PHY_INCLUDES)
$(OUT)/phy_init_data.o: $(PHY_SOURCE) sdkconfig.h Makefile | $(OUT) check-sources
	$(CC) $(CPPFLAGS) $(PHY_INCLUDES) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/controller_probe.elf: $(CONTROLLER_OBJECTS) $(RADIO_LIBS) $(RADIO_ROM) $(BLE_LDSCRIPTS) | check-sources
	$(LINK_RADIO) -o $@ $(CONTROLLER_OBJECTS) $(LINK_RADIO_LIBS)

$(OUT)/%.rom.elf: $(OUT)/%.elf
	$(OBJCOPY) --only-section=.iram $< $@

$(OUT)/controller_probe.rom.bin $(OUT)/gatt_server.rom.bin: MIN_ROM_REV := --min-rev-full $(RADIO_MIN_REV)

$(OUT)/%.rom.bin: $(OUT)/%.rom.elf
	$(ESPTOOL) --chip $(SOC) elf2image $(ROM_FORMAT) $(MIN_ROM_REV) -o $@ $<

$(OUT)/%.xip.bin: $(OUT)/%.elf
	$(OBJCOPY) -O binary --gap-fill 0xff -j .flash_text -j .flash_rodata -j .data $< $@

$(OUT)/%.bin: $(OUT)/%.rom.bin $(OUT)/%.xip.bin
	$(ESPTOOL) --chip $(SOC) merge-bin $(ROM_FORMAT) -o $@ 0 $< $(XIP_OFFSET) $(word 2,$^)

test-boot: boot-probe
ifeq ($(SOC),esp32c3)
	$(PYTHON) test_boot.py "$(QEMU)" $(OUT)/boot_probe.bin
else
	$(error The BLE boot probe for $(SOC) requires real hardware)
endif

-include $(sort $(PROBE_OBJECTS:.o=.d) $(CONTROLLER_OBJECTS:.o=.d))
include nimble.mk

$(OUT)/controller_os_c2.o $(OUT)/hci_c2.o: CPPFLAGS += $(HOST_INCLUDES)
