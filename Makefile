CLANG ?= $(or $(wildcard /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang),clang)
RISCV_LD ?= ld.lld
CARGO ?= cargo
ESP_EMU ?= esp-emu

PROJECT_ROOT := .
BUILD := build
include boards/target.mk

BARE_BUILD := $(TARGET_BUILD)/bare
FIRMWARE_BUILD := $(BARE_BUILD)/hello$(FLASH_VARIANT)
FIRMWARE_NAME := hello_world
FIRMWARE_MAIN := firmware/main.c
CLI_ENABLED := $(filter 1,$(CLI))
CONCURRENT_ENABLED := $(filter 1,$(CONCURRENT))
PERIODIC_ENABLED := $(filter 1,$(PERIODIC))
DEPFLAGS := -MMD -MP

ifneq ($(strip $(I2C_ADDR)$(I2C_REG)$(filter sim-i2c,$(MAKECMDGOALS))),)
ifeq ($(I2C_SOURCE),)
$(error I2C workloads are unavailable for BOARD=$(BOARD))
endif
endif

ifneq ($(strip $(CLI_ENABLED)$(CONCURRENT_ENABLED)),)
ifneq ($(strip $(PERIODIC_ENABLED)$(I2C_ADDR)$(I2C_REG)),)
$(error CLI=1 and CONCURRENT=1 cannot be combined with PERIODIC=1 or I2C)
endif
ifneq ($(CONCURRENT_ENABLED),)
ifneq ($(CLI_ENABLED),)
$(error Choose either CLI=1 or CONCURRENT=1)
endif
FIRMWARE_NAME := concurrent
else
FIRMWARE_NAME := cli
endif
FIRMWARE_BUILD := $(BARE_BUILD)/$(FIRMWARE_NAME)$(FLASH_VARIANT)
FIRMWARE_MAIN := firmware/cli.c
FIRMWARE_FLAGS := $(CLI_CPPFLAGS) $(if $(CONCURRENT_ENABLED),-DAPP_CONCURRENT)
CLI_OBJECT := $(FIRMWARE_BUILD)/cli.o
else ifneq ($(PERIODIC_ENABLED),)
ifneq ($(strip $(I2C_ADDR)$(I2C_REG)),)
$(error PERIODIC=1 cannot be combined with I2C_ADDR or I2C_REG)
endif
FIRMWARE_BUILD := $(BARE_BUILD)/periodic$(FLASH_VARIANT)
FIRMWARE_NAME := periodic
FIRMWARE_FLAGS := -DAPP_PERIODIC
else ifneq ($(strip $(I2C_ADDR)),)
FIRMWARE_BUILD := $(BARE_BUILD)/i2c/$(strip $(I2C_ADDR))$(if $(strip $(I2C_REG)),-$(strip $(I2C_REG)))
FIRMWARE_NAME := i2c
FIRMWARE_FLAGS := -DI2C_ADDR=$(strip $(I2C_ADDR)) $(if $(strip $(I2C_REG)),-DI2C_REG=$(strip $(I2C_REG)))
I2C_OBJECT := $(FIRMWARE_BUILD)/i2c.o
else ifneq ($(strip $(I2C_REG)),)
$(error I2C_REG requires I2C_ADDR)
endif

IMAGE := $(FIRMWARE_BUILD)/$(FIRMWARE_NAME).bin
OBJECTS := $(FIRMWARE_BUILD)/start.o $(FIRMWARE_BUILD)/main.o $(I2C_OBJECT) $(CLI_OBJECT)
TOOL := $(BUILD)/host-tools/release/c3tool
TOOL_INPUTS := tools/Cargo.toml tools/Cargo.lock $(wildcard tools/src/*.rs tools/src/*/*.rs)
CFLAGS := -std=c11 -Os -ffreestanding -fno-stack-protector -fno-pic -msmall-data-limit=0 -Wall -Wextra

.PHONY: all ports probe flash run monitor console timing cli-check uart-stress test-cli sim-i2c clean
all: $(IMAGE)

$(sort $(BUILD) $(FIRMWARE_BUILD)):
	mkdir -p $@

$(FIRMWARE_BUILD)/start.o: firmware/start.S Makefile $(TARGET_CONFIGS) | $(FIRMWARE_BUILD)
	$(CLANG) $(ARCH) $(DEPFLAGS) -c $< -o $@

$(FIRMWARE_BUILD)/main.o: $(FIRMWARE_MAIN) Makefile $(TARGET_CONFIGS) | $(FIRMWARE_BUILD)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) $(FIRMWARE_FLAGS) -c $< -o $@

$(FIRMWARE_BUILD)/cli.o: cli/cli.c Makefile $(TARGET_CONFIGS) | $(FIRMWARE_BUILD)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) $(CLI_CPPFLAGS) -c $< -o $@

$(FIRMWARE_BUILD)/i2c.o: $(I2C_SOURCE) Makefile $(TARGET_CONFIGS) | $(FIRMWARE_BUILD)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) -c $< -o $@

$(FIRMWARE_BUILD)/$(FIRMWARE_NAME).elf: $(OBJECTS) firmware/link.ld $(SOC_DIR)/memory.ld Makefile $(TARGET_CONFIGS)
	$(RISCV_LD) -m elf32lriscv $(SOC_LDFLAGS) -T firmware/link.ld -o $@ $(OBJECTS)

$(TOOL): $(TOOL_INPUTS) | $(BUILD)
	$(CARGO) build --locked --release --manifest-path tools/Cargo.toml --target-dir $(BUILD)/host-tools

$(IMAGE): $(FIRMWARE_BUILD)/$(FIRMWARE_NAME).elf $(TOOL)
	$(TOOL) $(TOOL_PACK) pack $< $@

ports: $(TOOL)
	$(TOOL) ports

probe: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) probe $(TOOL_MANUAL) $(TOOL_PORT)

flash run: $(IMAGE)
	$(TOOL) $(TOOL_PACK) $(TOOL_SERIAL) $@ $(TOOL_MANUAL) $(TOOL_PORT) $(IMAGE)

monitor: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) monitor $(TOOL_PORT)

console: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) console $(TOOL_PORT)

timing: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) timing $(if $(PERIODIC_ENABLED),--periodic) $(if $(strip $(STARTUP_SAMPLES)),--startup "$(STARTUP_SAMPLES)") $(if $(strip $(INTERVALS)),--intervals "$(INTERVALS)") $(TOOL_PORT)

cli-check: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) cli-check --board "$(BOARD)" $(TOOL_PORT)

uart-stress: $(TOOL)
	$(TOOL) $(TOOL_TARGET) $(TOOL_SERIAL) uart-stress --load "$(LOAD)" $(if $(strip $(STRESS_SECONDS)),--seconds "$(STRESS_SECONDS)") $(TOOL_PORT)

test-cli: | $(BUILD)
	$(CC) -std=c11 -Wall -Wextra -Werror $(CLI_CPPFLAGS) cli/cli.c cli/tests/cli_test.c -o "$(BUILD)/cli-test"
	"$(BUILD)/cli-test"

sim-i2c:
	$(MAKE) PERIODIC= I2C_ADDR=0x76 I2C_REG=0xd0 all
	$(MAKE) -C kernel SAMPLE=i2c BUILD="$(abspath $(BUILD))" TOOL="$(abspath $(TOOL))" I2C_ADDR=0x76 I2C_REG=0xd0 all
	$(TOOL) simulate-i2c "$(ESP_EMU)" "$(BARE_BUILD)/i2c/0x76-0xd0/i2c.bin"
	$(TOOL) simulate-i2c "$(ESP_EMU)" "$(TARGET_BUILD)/kernel/i2c/0x76-0xd0/i2c.bin"

clean:
	rm -rf $(BUILD)

-include $(OBJECTS:.o=.d)
