PROJECT_ROOT := ../..
BUILD := ../../build
include ../../boards/target.mk

ifeq ($(filter $(SOC),esp32c2 esp32c3),)
$(error Unsupported Wi-Fi target $(SOC))
endif
ifneq ($(IMAGE_FLASH_SIZE_MIB),4)
$(error Wi-Fi requires FLASH_SIZE_MIB=4)
endif

CROSS ?= riscv32-esp-elf-
ESPTOOL ?= esptool
PYTHON ?= python3
IDF_SOURCE ?= $(HOME)/.espressif/v6.0.1/esp-idf

OUT := $(TARGET_BUILD)/kernel/wifi$(FLASH_VARIANT)
WIFI_APP ?= station
WIFI_DIAG ?= 0
WIFI_C2_LP_CLOCK ?= 0
WIFI_WPA_PROFILE ?=
XIP_OFFSET := 0x10000
CC := $(CROSS)gcc
OBJCOPY := $(CROSS)objcopy
CFLAGS := -march=rv32imc_zicsr_zifencei -mabi=ilp32 -Os -g -mno-relax \
          -msmall-data-limit=0 -ffreestanding -fno-stack-protector -fno-pic \
          -ffunction-sections -fdata-sections -Wall -Wextra
IDF := $(IDF_SOURCE)/components
PHY := $(IDF)/esp_phy
WIFI := $(IDF)/esp_wifi
WPA := $(IDF)/wpa_supplicant
LWIP := $(IDF)/lwip/lwip/src
IDF_INCLUDES := $(addprefix -I$(IDF)/,esp_common/include esp_event/include esp_system/include esp_rom/include \
    esp_rom/$(SOC)/include esp_rom/$(SOC)/include/$(SOC) soc/include soc/$(SOC)/include \
    soc/$(SOC)/register esp_phy/include esp_phy/$(SOC)/include esp_wifi/include \
    esp_wifi/include/local esp_wifi/$(SOC)/include esp_wifi/wifi_apps/roaming_app/include)
CPPFLAGS := $(SOC_CPPFLAGS) -Iinclude -I. -I.. -I../ble $(IDF_INCLUDES) \
            -DGAGENTS_WIFI_STATION -DGAGENTS_KERNEL_WAIT
ifneq ($(filter softap provision,$(WIFI_APP)),)
OUT := $(OUT)/$(WIFI_APP)
CPPFLAGS += -DGAGENTS_WIFI_SOFTAP
endif
ifeq ($(WIFI_APP),provision)
ifneq ($(SOC),esp32c3)
$(error Provisioning currently requires ESP32-C3)
endif
CPPFLAGS += -DGAGENTS_WIFI_PROVISION -DGAGENTS_PROVISION_COEX -DKERNEL_TASK_CAPACITY=7 -I../provision
else
CPPFLAGS += -DKERNEL_TASK_CAPACITY=5
endif
ifeq ($(SOC),esp32c2)
CPPFLAGS += -DGAGENTS_WIFI_C2 -DGAGENTS_BLE_C2=1 -DBOARD_UART_BAUD=$(CONSOLE_BAUD) \
            -DRADIO_HEAP_BYTES=106496
RADIO := radio_c2
ROM_ECO := eco4.ld
MIN_ROM_REV := 200
else
CPPFLAGS += -DRADIO_HEAP_BYTES=$(if $(filter provision,$(WIFI_APP)),163840,131072)
RADIO := radio ble_radio
ROM_ECO := eco3.ld
MIN_ROM_REV := 3
endif
ifeq ($(WIFI_C2_LP_CLOCK),1)
ifneq ($(SOC),esp32c2)
$(error WIFI_C2_LP_CLOCK requires ESP32-C2)
endif
OUT := $(OUT)/lp-clock
CPPFLAGS += -DGAGENTS_WIFI_C2_LP_CLOCK
endif
ifeq ($(WIFI_DIAG),1)
OUT := $(OUT)/diag
CPPFLAGS += -DGAGENTS_WIFI_DIAG
endif
ifneq ($(WIFI_WPA_PROFILE),)
ifeq ($(filter $(WIFI_WPA_PROFILE),software hardware),)
$(error WIFI_WPA_PROFILE must be software or hardware)
endif
OUT := $(OUT)/wpa-$(WIFI_WPA_PROFILE)
CPPFLAGS += -DGAGENTS_WIFI_WPA_PROFILE
WPA_WRAP := -Wl,--wrap=wpa_sm_rx_eapol,--wrap=esp_wifi_auth_done_internal
endif
WPA_WRAP += -Wl,--wrap=pbkdf2_sha1

ROM_DIR := $(IDF)/esp_rom/$(SOC)/ld
ROM_PARTS := ld api.ld libgcc.ld version.ld $(ROM_ECO) libc.ld libc-suboptimal_for_misaligned_mem.ld
ARCHIVES := $(addprefix $(WIFI)/lib/$(SOC)/,libcore.a libnet80211.a libpp.a) \
            $(PHY)/lib/$(SOC)/libphy.a
ifeq ($(WIFI_APP),provision)
ROM_PARTS += bt_funcs.ld eco3_bt_funcs.ld
ARCHIVES += $(IDF)/bt/controller/lib_esp32c3_family/esp32c3/libbtdm_app.a \
            $(PHY)/lib/esp32c3/libbtbb.a $(IDF)/esp_coex/lib/esp32c3/libcoexist.a
PROVISION_LDFLAGS := -Wl,--defsym,coexist_printf=ets_printf
endif
ROM := $(addprefix $(ROM_DIR)/$(SOC).rom.,$(ROM_PARTS))
LAYOUT := ../ble/link.ld $(SOC_DIR)/ble_memory.ld
FORMAT := --flash-mode $(FLASH_MODE) --flash-size $(IMAGE_FLASH_SIZE_MIB)MB \
          --flash-freq $(FLASH_FREQ_MHZ)m
LOCAL := start boot irq kernel context kernel_platform runtime $(RADIO) os driver_support \
         $(WIFI_APP) supplicant_port wpa_profile phy_init_data
ifneq ($(filter softap provision,$(WIFI_APP)),)
LOCAL += softap_driver
endif
ifeq ($(WIFI_APP),provision)
LOCAL += controller_os coexist http protocol security state wire
endif
ifneq ($(WIFI_WPA_PROFILE),software)
LOCAL += sha
CPPFLAGS += -DGAGENTS_WIFI_HW_SHA
endif
OBJECTS := $(addprefix $(OUT)/,$(addsuffix .o,$(LOCAL)))

.DEFAULT_GOAL := $(WIFI_APP)
.DELETE_ON_ERROR:
.PHONY: station softap provision sha-kat check-sources
ifeq ($(WIFI_APP),provision)
provision: $(OUT)/provision.bin
else
provision:
	$(MAKE) WIFI_APP=provision provision
endif
ifeq ($(WIFI_APP),softap)
softap: $(OUT)/softap.bin
else
station: $(OUT)/station.bin
softap:
	$(MAKE) WIFI_APP=softap softap
endif

ifeq ($(WIFI_WPA_PROFILE),software)
sha-kat:
	$(error sha-kat requires the hardware SHA-1 backend)
else
sha-kat: $(OUT)/sha_kat.bin
endif

check-sources:
	$(PYTHON) check_sources.py "$(IDF_SOURCE)" $(SOC)
ifeq ($(WIFI_APP),provision)
	$(PYTHON) ../ble/check_sources.py "$(IDF_SOURCE)" $(SOC)
	$(PYTHON) ../provision/check_sources.py "$(IDF_SOURCE)"
endif

$(OUT):
	mkdir -p $@

VPATH := ../ble:..
ifeq ($(WIFI_APP),provision)
VPATH += ../provision
endif
$(OUT)/%.o: %.c Makefile $(TARGET_CONFIGS) | $(OUT) check-sources
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/%.o: %.S Makefile $(TARGET_CONFIGS) | $(OUT) check-sources
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/ble_radio.o: ../ble/radio.c Makefile $(TARGET_CONFIGS) | $(OUT) check-sources
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/phy_init_data.o: $(PHY)/$(SOC)/phy_init_data.c Makefile | $(OUT) check-sources
	$(CC) $(CPPFLAGS) $(CFLAGS) -MMD -MP -c $< -o $@

WPA_INCLUDES := $(addprefix -I$(WPA)/,include port/include src src/utils src/crypto \
                esp_supplicant/include esp_supplicant/include/esp_private esp_supplicant/src)
WPA_DEFINES := -D__ets__ -DESP_PLATFORM -DESP_SUPPLICANT -DESPRESSIF_USE -DCONFIG_NO_RADIUS \
               -DCONFIG_NO_WPA2_ENTERPRISE -DCONFIG_CRYPTO_INTERNAL \
               -DCONFIG_SHA256 -DCONFIG_IEEE80211W
WPA_SOURCES := port/eloop.c esp_supplicant/src/esp_wpa_main.c \
    esp_supplicant/src/esp_common.c esp_supplicant/src/esp_wpas_glue.c \
    src/rsn_supp/wpa.c src/rsn_supp/wpa_ie.c src/rsn_supp/pmksa_cache.c \
    src/common/wpa_common.c src/common/ieee802_11_common.c \
    src/utils/common.c src/utils/wpabuf.c src/utils/wpa_debug.c \
    src/crypto/crypto_ops.c src/crypto/aes-cbc.c src/crypto/aes-ccm.c \
    src/crypto/aes-internal.c src/crypto/aes-internal-dec.c src/crypto/aes-internal-enc.c \
    src/crypto/aes-omac1.c src/crypto/aes-unwrap.c src/crypto/aes-wrap.c src/crypto/ccmp.c \
    src/crypto/rc4.c src/crypto/md5.c src/crypto/md5-internal.c \
    src/crypto/sha1.c src/crypto/sha1-internal.c src/crypto/sha1-prf.c \
    src/crypto/sha1-pbkdf2.c src/crypto/sha256.c src/crypto/sha256-internal.c src/crypto/sha256-prf.c
ifneq ($(filter softap provision,$(WIFI_APP)),)
WPA_SOURCES += esp_supplicant/src/esp_hostap.c src/ap/ap_config.c src/ap/sta_info.c \
    src/ap/wpa_auth.c src/ap/wpa_auth_ie.c src/ap/pmksa_cache_auth.c src/ap/ieee802_11.c
WPA_WRAP += -Wl,--wrap=snprintf
ifeq ($(SOC),esp32c2)
$(OUT)/softap_driver.o: CPPFLAGS += $(WPA_INCLUDES) $(WPA_DEFINES)
$(OUT)/softap_driver.o: CFLAGS += -Wno-unused-parameter
endif
endif
WPA_OBJECTS := $(addprefix $(OUT)/wpa/,$(WPA_SOURCES:.c=.o))
ifneq ($(WIFI_WPA_PROFILE),software)
WPA_HW_OBJECTS := $(addprefix $(OUT)/wpa-hw/,sha1.o sha1-pbkdf2.o)
$(WPA_HW_OBJECTS): $(OUT)/wpa-hw/%.o: $(WPA)/src/crypto/%.c Makefile | check-sources
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(WPA_INCLUDES) $(WPA_DEFINES) $(CFLAGS) \
		-Dsha1_vector=wifi_sha1_vector -Dhmac_sha1=wifi_hmac_sha1 \
		-Dhmac_sha1_vector=wifi_hmac_sha1_vector -Dpbkdf2_sha1=wifi_hw_pbkdf2_sha1 \
		-MMD -MP -c $< -o $@
endif

$(OUT)/supplicant_port.o: CPPFLAGS += $(WPA_INCLUDES) $(WPA_DEFINES)
$(OUT)/wpa_profile.o $(OUT)/sha.o: CPPFLAGS += $(WPA_INCLUDES) $(WPA_DEFINES)
$(OUT)/wpa_profile.o $(OUT)/sha.o $(WPA_HW_OBJECTS): CFLAGS += -Wno-unused-parameter
$(OUT)/sha.o: CPPFLAGS += -I$(IDF)/esp_hal_security/include
$(OUT)/supplicant_port.o: CFLAGS += -Wno-unused-parameter
$(WPA_OBJECTS): $(OUT)/wpa/%.o: $(WPA)/%.c Makefile | check-sources
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) $(WPA_INCLUDES) $(WPA_DEFINES) $(CFLAGS) \
		-Wno-unused-parameter -Wno-sign-compare -MMD -MP -c $< -o $@

LWIP_SOURCES := core/init.c core/def.c core/dns.c core/inet_chksum.c core/ip.c core/mem.c core/memp.c \
    core/netif.c core/pbuf.c core/stats.c core/sys.c core/timeouts.c core/udp.c \
    core/ipv4/dhcp.c core/ipv4/etharp.c core/ipv4/icmp.c core/ipv4/ip4.c \
    core/ipv4/ip4_addr.c netif/ethernet.c
LWIP_CORE_OBJECTS := $(addprefix $(OUT)/lwip/,$(LWIP_SOURCES:.c=.o))
LWIP_ARP_CHECK := $(OUT)/lwip/port/acd_dhcp_check.o
LWIP_OBJECTS := $(LWIP_CORE_OBJECTS) $(LWIP_ARP_CHECK)

$(OUT)/$(WIFI_APP).o: CPPFLAGS += -I$(LWIP)/include
ifneq ($(filter softap provision,$(WIFI_APP)),)
LWIP_CORE_OBJECTS := $(filter-out $(OUT)/lwip/core/dns.o $(OUT)/lwip/core/ipv4/dhcp.o,$(LWIP_CORE_OBJECTS))
LWIP_DHCPS := $(OUT)/lwip/apps/dhcpserver.o
LWIP_OBJECTS := $(LWIP_CORE_OBJECTS) $(LWIP_DHCPS)
$(OUT)/$(WIFI_APP).o $(LWIP_DHCPS): CPPFLAGS += -I$(IDF)/lwip/include/apps
$(LWIP_DHCPS): $(IDF)/lwip/apps/dhcpserver/dhcpserver.c Makefile | check-sources
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -I$(LWIP)/include $(CFLAGS) -DCONFIG_LWIP_DHCPS=1 \
		-DCONFIG_LWIP_DHCPS_LEASE_UNIT=60 -DCONFIG_LWIP_DHCPS_MAX_STATION_NUM=1 \
		-DCONFIG_LWIP_DHCPS_REPORT_CLIENT_HOSTNAME=0 -include runtime.h -Dprintf=ets_printf \
		-Wno-unused-parameter -MMD -MP -c $< -o $@
endif
ifeq ($(WIFI_APP),provision)
LWIP_CORE_OBJECTS += $(addprefix $(OUT)/lwip/core/,tcp.o tcp_in.o tcp_out.o ipv4/dhcp.o)
LWIP_OBJECTS := $(LWIP_CORE_OBJECTS) $(LWIP_DHCPS) $(LWIP_ARP_CHECK)
include ../provision/build.mk
endif
# Bind the resolver's UDP PCB to the destination it queries.
$(OUT)/lwip/core/dns.o: CPPFLAGS += -Dudp_sendto=wifi_dns_send_query
$(LWIP_CORE_OBJECTS): $(OUT)/lwip/%.o: $(LWIP)/%.c Makefile | check-sources
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -I$(LWIP)/include $(CFLAGS) -MMD -MP -c $< -o $@

# The IDF port uses the same lwIP DHCP state machine with two short ARP waits.
$(LWIP_ARP_CHECK): $(IDF)/lwip/port/acd_dhcp_check.c Makefile | check-sources
	mkdir -p $(@D)
	$(CC) $(CPPFLAGS) -I$(LWIP)/include $(CFLAGS) -include string.h \
		-Wno-unused-parameter -MMD -MP -c $< -o $@

$(OUT)/$(WIFI_APP).elf: $(OBJECTS) $(WPA_OBJECTS) $(WPA_HW_OBJECTS) $(LWIP_OBJECTS) $(PROVISION_OBJECTS) $(ARCHIVES) $(ROM) $(LAYOUT) | check-sources
	$(CC) $(CFLAGS) -nostdlib -Wl,--gc-sections,-Map,$(@:.elf=.map),--cref \
		-L$(SOC_DIR) -Wl,--defsym,XIP_OFFSET=$(XIP_OFFSET),-T,../ble/link.ld \
		$(addprefix -T,$(ROM)) -Wl,--defsym,phy_printf=ets_printf,--wrap=sprintf \
		$(WPA_WRAP) $(PROVISION_LDFLAGS) -o $@ $(OBJECTS) $(WPA_OBJECTS) $(WPA_HW_OBJECTS) $(LWIP_OBJECTS) $(PROVISION_OBJECTS) \
		-Wl,--start-group $(ARCHIVES) -lgcc -Wl,--end-group

SHA_KAT_OBJECTS := $(addprefix $(OUT)/,start.o boot.o irq.o kernel.o context.o kernel_platform.o \
    sha_kat.o sha.o wpa/src/utils/common.o wpa/src/crypto/sha1.o wpa/src/crypto/sha1-internal.o \
    wpa/src/crypto/sha1-pbkdf2.o) $(WPA_HW_OBJECTS)

$(OUT)/sha_kat.elf: $(SHA_KAT_OBJECTS) $(ROM) $(LAYOUT) | check-sources
	$(CC) $(CFLAGS) -nostdlib -Wl,--gc-sections,-Map,$(@:.elf=.map) \
		-L$(SOC_DIR) -Wl,--defsym,XIP_OFFSET=$(XIP_OFFSET),-T,../ble/link.ld \
		$(addprefix -T,$(ROM)) -o $@ $(SHA_KAT_OBJECTS) -lgcc

$(OUT)/%.rom.elf: $(OUT)/%.elf
	$(OBJCOPY) --only-section=.iram $< $@

$(OUT)/%.rom.bin: $(OUT)/%.rom.elf
	$(ESPTOOL) --chip $(SOC) elf2image $(FORMAT) --min-rev-full $(MIN_ROM_REV) -o $@ $<

$(OUT)/%.xip.bin: $(OUT)/%.elf
	$(OBJCOPY) -O binary --gap-fill 0xff -j .flash_text -j .flash_rodata -j .data $< $@

$(OUT)/%.bin: $(OUT)/%.rom.bin $(OUT)/%.xip.bin
	$(ESPTOOL) --chip $(SOC) merge-bin $(FORMAT) -o $@ 0 $< $(XIP_OFFSET) $(word 2,$^)

# Retain the split image and ELF for layout inspection.
.SECONDARY: $(foreach image,$(WIFI_APP) sha_kat,$(addprefix $(OUT)/$(image),.rom.elf .rom.bin .xip.bin))

-include $(OBJECTS:.o=.d) $(WPA_OBJECTS:.o=.d) $(WPA_HW_OBJECTS:.o=.d) $(LWIP_OBJECTS:.o=.d) \
    $(OUT)/sha_kat.d
