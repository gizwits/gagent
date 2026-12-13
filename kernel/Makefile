CLANG ?= $(or $(wildcard /opt/homebrew/opt/llvm/bin/clang /usr/local/opt/llvm/bin/clang),clang)
RISCV_LD ?= ld.lld
CARGO ?= cargo
QEMU ?= qemu-system-riscv32
PYTHON ?= python3

PROJECT_ROOT := ..
BUILD := ../build
include ../boards/target.mk
ifneq ($(filter test-qemu,$(MAKECMDGOALS)),)
ifneq ($(SOC),esp32c3)
$(error The kernel QEMU test supports BOARD=esp32-c3-devkitc-02u)
endif
endif

CONFIG_INPUTS := Makefile $(TARGET_CONFIGS)
SOC_MEMORY := $(SOC_DIR)/memory.ld

SAMPLE ?= ticks
KERNEL_BUILD := $(TARGET_BUILD)/kernel
COMMON := $(KERNEL_BUILD)/common
SAMPLE_BUILD := $(KERNEL_BUILD)/$(SAMPLE)
KERNEL_OBJECT := $(COMMON)/kernel.o

ifneq ($(words $(SAMPLE)),1)
$(error SAMPLE must be ticks, hello, i2c, cli, or concurrent)
endif
ifeq ($(SAMPLE),i2c)
ifeq ($(I2C_SOURCE),)
$(error SAMPLE=i2c is unavailable for BOARD=$(BOARD))
endif
ifeq ($(strip $(I2C_ADDR)),)
$(error SAMPLE=i2c requires I2C_ADDR)
endif
SAMPLE_BUILD := $(SAMPLE_BUILD)/$(strip $(I2C_ADDR))$(if $(strip $(I2C_REG)),-$(strip $(I2C_REG)))
SAMPLE_FLAGS := -DI2C_ADDR=$(strip $(I2C_ADDR)) $(if $(strip $(I2C_REG)),-DI2C_REG=$(strip $(I2C_REG)))
I2C_OBJECT := $(COMMON)/i2c_driver.o
else ifeq ($(filter ticks hello cli concurrent,$(SAMPLE)),)
$(error SAMPLE must be ticks, hello, i2c, cli, or concurrent)
else ifneq ($(strip $(I2C_ADDR) $(I2C_REG)),)
$(error I2C_ADDR and I2C_REG require SAMPLE=i2c)
endif

SAMPLE_BUILD := $(SAMPLE_BUILD)$(FLASH_VARIANT)
ifneq ($(filter cli concurrent,$(SAMPLE)),)
SAMPLE_FLAGS := $(CLI_CPPFLAGS)
CLI_OBJECT := $(SAMPLE_BUILD)/cli.o
SAMPLE_SOURCE := examples/cli.c
endif
ifeq ($(SAMPLE),concurrent)
SAMPLE_FLAGS += -DAPP_CONCURRENT
KERNEL_OBJECT := $(COMMON)/kernel-concurrent.o
endif
SAMPLE_SOURCE ?= examples/$(SAMPLE).c
ELF := $(SAMPLE_BUILD)/$(SAMPLE).elf
IMAGE := $(ELF:.elf=.bin)
OBJECTS := $(addprefix $(COMMON)/,start.o kernel_platform.o) $(KERNEL_OBJECT) $(COMMON)/context.o $(SAMPLE_BUILD)/sample.o $(I2C_OBJECT) $(CLI_OBJECT)
TOOL := ../build/host-tools/release/c3tool
TOOL_INPUTS := ../tools/Cargo.toml ../tools/Cargo.lock $(wildcard ../tools/src/*.rs ../tools/src/*/*.rs)

CFLAGS := -std=c11 -Os -ffreestanding -fno-stack-protector -fno-pic -msmall-data-limit=0 \
          -ffunction-sections -fdata-sections -Wall -Wextra
DEPFLAGS := -MMD -MP

.PHONY: all flash run test-qemu clean
all: $(IMAGE)

$(COMMON) $(SAMPLE_BUILD):
	mkdir -p $@

$(COMMON)/%.o: %.S $(CONFIG_INPUTS) | $(COMMON)
	$(CLANG) $(ARCH) $(DEPFLAGS) -c $< -o $@

$(COMMON)/%.o: %.c $(CONFIG_INPUTS) | $(COMMON)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) -c $< -o $@

$(COMMON)/kernel-concurrent.o: kernel.c $(CONFIG_INPUTS) | $(COMMON)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) -DKERNEL_TASK_CAPACITY=3 -c $< -o $@

$(COMMON)/i2c_driver.o: $(I2C_SOURCE) $(CONFIG_INPUTS) | $(COMMON)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) -c $< -o $@

$(SAMPLE_BUILD)/sample.o: $(SAMPLE_SOURCE) $(CONFIG_INPUTS) | $(SAMPLE_BUILD)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) -I. $(SAMPLE_FLAGS) -c $< -o $@

$(SAMPLE_BUILD)/cli.o: ../cli/cli.c $(CONFIG_INPUTS) | $(SAMPLE_BUILD)
	$(CLANG) $(ARCH) $(CFLAGS) $(DEPFLAGS) $(SOC_CPPFLAGS) $(CLI_CPPFLAGS) -c $< -o $@

$(ELF): $(OBJECTS) link.ld $(SOC_MEMORY) $(CONFIG_INPUTS)
	$(RISCV_LD) -m elf32lriscv --gc-sections $(SOC_LDFLAGS) -T link.ld -Map=$(@:.elf=.map) -o $@ $(OBJECTS)

$(TOOL): $(TOOL_INPUTS)
	$(CARGO) build --locked --release --manifest-path ../tools/Cargo.toml --target-dir ../build/host-tools

$(IMAGE): $(ELF) $(TOOL)
	$(TOOL) $(TOOL_PACK) pack $< $@

flash run: $(IMAGE)
	$(TOOL) $(TOOL_PACK) $(TOOL_SERIAL) $@ $(TOOL_MANUAL) $(TOOL_PORT) $(IMAGE)

test-qemu:
	$(MAKE) SAMPLE=ticks I2C_ADDR= I2C_REG= all
	$(MAKE) SAMPLE=hello I2C_ADDR= I2C_REG= all
	$(MAKE) SAMPLE=i2c I2C_ADDR=0x76 I2C_REG= all
	$(MAKE) SAMPLE=i2c I2C_ADDR=0x76 I2C_REG=0xd0 all
	$(PYTHON) tests/qemu.py --qemu "$(QEMU)" --sample ticks $(KERNEL_BUILD)/ticks/ticks.bin
	$(PYTHON) tests/qemu.py --qemu "$(QEMU)" --sample hello $(KERNEL_BUILD)/hello/hello.bin
	$(PYTHON) tests/qemu.py --qemu "$(QEMU)" --sample i2c $(KERNEL_BUILD)/i2c/0x76/i2c.bin
	$(PYTHON) tests/qemu.py --qemu "$(QEMU)" --sample i2c $(KERNEL_BUILD)/i2c/0x76-0xd0/i2c.bin

clean:
	rm -rf $(KERNEL_BUILD)

-include $(OBJECTS:.o=.d)
