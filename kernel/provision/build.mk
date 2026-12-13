IDF_COMPS := $(IDF)
NIMBLE_ROOT := ../ble
NIMBLE_APP := ble
include ../ble/nimble.mk

$(OUT)/host/%.o $(addprefix $(OUT)/,npl.o hci.o ble.o): CPPFLAGS += -DGAGENTS_PROVISION_BLE
$(OUT)/http.o: CPPFLAGS += -I$(LWIP)/include
$(LWIP_DHCPS): CPPFLAGS += -include ../provision/dhcps_timer.h
$(LWIP_DHCPS): ../provision/dhcps_timer.h

TF_PSA := $(IDF)/mbedtls/mbedtls/tf-psa-crypto
TF_PSA_SRC := $(TF_PSA)/drivers/builtin/src
PROVISION_CRYPTO_INCLUDES := -I../provision/crypto -I$(TF_PSA)/include -I$(TF_PSA)/core \
                             -I$(TF_PSA)/drivers/builtin/include \
                             -DTF_PSA_CRYPTO_CONFIG_FILE='"config.h"'
PROVISION_CRYPTO_NAMES := aes gcm block_cipher sha512 bignum bignum_core constant_time platform_util
PROVISION_CRYPTO := $(addprefix $(OUT)/crypto/,$(addsuffix .o,$(PROVISION_CRYPTO_NAMES)))
PROVISION_OBJECTS := $(HOST_OBJECTS) $(PROVISION_CRYPTO)

$(OUT)/security.o: CPPFLAGS += $(PROVISION_CRYPTO_INCLUDES)
$(filter-out $(OUT)/crypto/bignum_core.o,$(PROVISION_CRYPTO)): $(OUT)/crypto/%.o: $(TF_PSA_SRC)/%.c ../provision/build.mk | check-sources
	mkdir -p $(@D)
	$(CC) $(PROVISION_CRYPTO_INCLUDES) $(CFLAGS) -MMD -MP -c $< -o $@

$(OUT)/crypto/bignum_core.c: $(TF_PSA_SRC)/bignum_core.c ../provision/crypto/cooperative.patch | check-sources
	mkdir -p $(@D)
	patch -s -f -F 0 -o $@.tmp "$<" < ../provision/crypto/cooperative.patch
	mv $@.tmp $@

$(OUT)/crypto/bignum_core.o: $(OUT)/crypto/bignum_core.c ../provision/crypto/cooperative.h ../provision/build.mk | check-sources
	$(CC) $(PROVISION_CRYPTO_INCLUDES) -I$(TF_PSA_SRC) -I.. -include ../provision/crypto/cooperative.h \
		$(CFLAGS) -O2 -MMD -MP -c $< -o $@

-include $(PROVISION_CRYPTO:.o=.d)
