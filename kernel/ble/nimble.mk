NIMBLE := $(IDF_COMPS)/bt/host/nimble/nimble
NIMBLE_ROOT ?= .
NIMBLE_APP ?= gatt_server
NIMBLE_CONFIG := $(NIMBLE_ROOT)/npl/include/esp_nimble_cfg.h
NIMBLE_RULES := $(lastword $(MAKEFILE_LIST))
NIMBLE_PORT := $(NIMBLE)/porting/nimble
NIMBLE_HOST := $(NIMBLE)/nimble/host
NIMBLE_TRANSPORT := $(NIMBLE)/nimble/transport
BT_PORT := $(IDF_COMPS)/bt/porting
HOST_INCLUDES := -I$(NIMBLE_ROOT)/npl/include -I$(NIMBLE_ROOT) -I$(NIMBLE_PORT)/include \
                 -I$(NIMBLE)/nimble/include -I$(NIMBLE_HOST)/include -I$(NIMBLE_HOST)/util/include \
                 -I$(NIMBLE_HOST)/services/gap/include -I$(NIMBLE_HOST)/services/gatt/include \
                 -I$(NIMBLE_TRANSPORT)/include -I$(BT_PORT)/include \
                 -I$(IDF_COMPS)/esp_common/include -include $(NIMBLE_CONFIG)

HOST_SOURCE := $(filter-out ble_aes_ccm.c ble_dtm.c ble_eddystone.c ble_gatts_lcl.c \
                            ble_hs_iso.c ble_hs_iso_hci.c ble_ibeacon.c,\
                   $(notdir $(wildcard $(NIMBLE_HOST)/src/*.c)))
HOST_SOURCE += ble_svc_gap.c ble_svc_gatt.c endian.c mem.c os_mbuf.c \
               $(if $(filter-out esp32c2,$(SOC)),os_mempool.c) \
               os_msys_init.c transport.c
HOST_OBJECTS := $(addprefix $(OUT)/host/,$(HOST_SOURCE:.c=.o)) \
                $(addprefix $(OUT)/,npl.o hci.o $(NIMBLE_APP).o)

vpath %.c $(NIMBLE_HOST)/src $(NIMBLE_HOST)/services/gap/src $(NIMBLE_HOST)/services/gatt/src \
          $(NIMBLE_PORT)/src $(BT_PORT)/mem $(NIMBLE_TRANSPORT)/src

$(OUT)/host: | $(OUT)
	mkdir -p $@

$(OUT)/host/%.o: %.c Makefile $(NIMBLE_RULES) | $(OUT)/host check-sources
	$(CC) $(HOST_INCLUDES) $(CPPFLAGS) $(CFLAGS) -Wno-unused-parameter -Wno-unused-variable \
		-MMD -MP -c $< -o $@

$(addprefix $(OUT)/,npl.o hci.o $(NIMBLE_APP).o): CPPFLAGS := $(HOST_INCLUDES) $(CPPFLAGS)

ifeq ($(NIMBLE_APP),gatt_server)
$(OUT)/gatt_server.elf: $(RADIO_OBJECTS) $(HOST_OBJECTS) $(RADIO_LIBS) $(RADIO_ROM) $(BLE_LDSCRIPTS) | check-sources
	$(LINK_RADIO) -o $@ $(RADIO_OBJECTS) $(HOST_OBJECTS) $(LINK_RADIO_LIBS)
endif

-include $(HOST_OBJECTS:.o=.d)
