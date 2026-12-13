BOARD ?= esp32-c3-devkitc-02u
BOARD_DIR := $(PROJECT_ROOT)/boards/$(BOARD)
ifeq ($(wildcard $(BOARD_DIR)/board.mk),)
$(error Unknown BOARD '$(BOARD)')
endif
include $(BOARD_DIR)/board.mk

SOC_DIR := $(PROJECT_ROOT)/soc/$(SOC)
include $(SOC_DIR)/soc.mk
TARGET_CONFIGS := $(PROJECT_ROOT)/boards/target.mk $(BOARD_DIR)/board.mk $(SOC_DIR)/soc.mk
TARGET_BUILD := $(BUILD)/$(BOARD)
ARCH := --target=riscv32-none-elf -march=$(MARCH) -mabi=$(MABI) -mno-relax

IMAGE_FLASH_SIZE_MIB := $(or $(FLASH_SIZE_MIB),$(DEFAULT_FLASH_SIZE_MIB))
FLASH_VARIANT := $(if $(DEFAULT_FLASH_SIZE_MIB),/$(IMAGE_FLASH_SIZE_MIB)mib)
ifneq ($(words $(IMAGE_FLASH_SIZE_MIB)),1)
$(error Set FLASH_SIZE_MIB to a single value)
endif
ifneq ($(filter-out 2 4,$(IMAGE_FLASH_SIZE_MIB)),)
$(error FLASH_SIZE_MIB must be 2 or 4)
endif
ifneq ($(and $(DEFAULT_FLASH_SIZE_MIB),$(filter flash run,$(MAKECMDGOALS))),)
ifeq ($(strip $(FLASH_SIZE_MIB)),)
$(error Confirm the module flash capacity before writing with FLASH_SIZE_MIB=2 or FLASH_SIZE_MIB=4)
endif
endif
ifneq ($(RESET_MODE),classic)
$(error Unsupported board RESET_MODE '$(RESET_MODE)')
endif

TOOL_TARGET := --chip $(SOC)
TOOL_PACK := $(TOOL_TARGET) --flash-size-mib $(IMAGE_FLASH_SIZE_MIB) \
             --flash-mode $(FLASH_MODE) --flash-freq-mhz $(FLASH_FREQ_MHZ)
TOOL_SERIAL := --console-baud $(CONSOLE_BAUD) --download-baud $(DOWNLOAD_BAUD)
TOOL_PORT := $(if $(strip $(PORT)),"$(PORT)")
TOOL_MANUAL := $(if $(filter 1,$(MANUAL)),--manual)
CLI_CPPFLAGS := -I$(PROJECT_ROOT)/cli -I$(PROJECT_ROOT)/soc \
                -DCLI_BOARD='"$(BOARD)"' -DCLI_SOC='"$(SOC)"' -DCLI_BAUD=$(CONSOLE_BAUD)
