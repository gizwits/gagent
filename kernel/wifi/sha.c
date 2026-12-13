#include "irq.h"
#include "wpa_profile.h"

#include "hal/sha_types.h"
#include "soc/hwcrypto_reg.h"
#include "soc/system_reg.h"
#include "utils/common.h"

enum { SHA1_BLOCK = 64, SHA1_WORDS = 5, SHA1_LENGTH_BYTES = 8 };

union sha_block {
    uint8_t bytes[SHA1_BLOCK];
    uint32_t words[SHA1_BLOCK / sizeof(uint32_t)];
};

#ifdef GAGENTS_WIFI_C2
static const uint32_t sha_reset_mask = SYSTEM_CRYPTO_SHA_RST;
#else
// The C3 SHA engine also requires its HMAC and DS reset signals deasserted.
static const uint32_t sha_reset_mask =
    SYSTEM_CRYPTO_SHA_RST | SYSTEM_CRYPTO_DS_RST | SYSTEM_CRYPTO_HMAC_RST;
#endif
static uint32_t saved_reset;
static bool clock_was_enabled;
static bool owned;

bool wifi_sha1_claim(void)
{
    const uint32_t irq = c3_irq_lock();
    if (owned) {
        c3_irq_unlock(irq);
        return false;
    }
    owned = true;
    clock_was_enabled = (REG_READ(SYSTEM_PERIP_CLK_EN1_REG) & SYSTEM_CRYPTO_SHA_CLK_EN) != 0;
    saved_reset = REG_READ(SYSTEM_PERIP_RST_EN1_REG) & sha_reset_mask;
    REG_SET_BIT(SYSTEM_PERIP_CLK_EN1_REG, SYSTEM_CRYPTO_SHA_CLK_EN);
    REG_SET_BIT(SYSTEM_PERIP_RST_EN1_REG, SYSTEM_CRYPTO_SHA_RST);
    REG_CLR_BIT(SYSTEM_PERIP_RST_EN1_REG, sha_reset_mask);
    REG_WRITE(SHA_MODE_REG, SHA1);
    c3_irq_unlock(irq);
    return true;
}

void wifi_sha1_release(void)
{
    const uint32_t irq = c3_irq_lock();
    // Clear any in-flight compression before clearing the message and digest windows.
    REG_SET_BIT(SYSTEM_PERIP_RST_EN1_REG, SYSTEM_CRYPTO_SHA_RST);
    REG_CLR_BIT(SYSTEM_PERIP_RST_EN1_REG, SYSTEM_CRYPTO_SHA_RST);
    for (size_t i = 0; i < SHA1_BLOCK; i += sizeof(uint32_t)) {
        REG_WRITE(SHA_TEXT_BASE + i, 0);
    }
    for (size_t i = 0; i < SHA1_WORDS; ++i) {
        REG_WRITE(SHA_H_BASE + i * sizeof(uint32_t), 0);
    }
    REG_WRITE(SYSTEM_PERIP_RST_EN1_REG,
              (REG_READ(SYSTEM_PERIP_RST_EN1_REG) & ~sha_reset_mask) | saved_reset);
    if (!clock_was_enabled) {
        REG_CLR_BIT(SYSTEM_PERIP_CLK_EN1_REG, SYSTEM_CRYPTO_SHA_CLK_EN);
    }
    owned = false;
    c3_irq_unlock(irq);
}

static bool sha1_compress(const union sha_block *block, bool first)
{
    for (size_t i = 0; i < SHA1_BLOCK / sizeof(uint32_t); ++i) {
        REG_WRITE(SHA_TEXT_BASE + i * sizeof(uint32_t), block->words[i]);
    }
    REG_WRITE(first ? SHA_START_REG : SHA_CONTINUE_REG, 1);
    // Bound the time spent waiting for a block if the engine stalls.
    for (unsigned polls_left = 4096; polls_left; --polls_left) {
        if (REG_READ(SHA_BUSY_REG) == 0) {
            return true;
        }
    }
    return false;
}

int wifi_sha1_vector(size_t count, const uint8_t *data[], const size_t *length,
                     uint8_t *digest)
{
    union sha_block block;
    size_t used = 0;
    uint64_t bit_length = 0;
    bool first = true;
    int result = -1;

    for (size_t i = 0; i < count; ++i) {
        const uint8_t *fragment = data[i];
        size_t remaining = length[i];
        bit_length += (uint64_t)remaining * 8;
        while (remaining) {
            const size_t available = SHA1_BLOCK - used;
            const size_t copy = remaining < available ? remaining : available;
            memcpy(block.bytes + used, fragment, copy);
            fragment += copy;
            remaining -= copy;
            used += copy;
            if (used == SHA1_BLOCK) {
                if (!sha1_compress(&block, first)) {
                    goto done;
                }
                first = false;
                used = 0;
            }
        }
    }

    block.bytes[used++] = 0x80;
    if (used > SHA1_BLOCK - SHA1_LENGTH_BYTES) {
        memset(block.bytes + used, 0, SHA1_BLOCK - used);
        if (!sha1_compress(&block, first)) {
            goto done;
        }
        first = false;
        used = 0;
    }
    memset(block.bytes + used, 0, SHA1_BLOCK - SHA1_LENGTH_BYTES - used);
    for (size_t i = 0; i < SHA1_LENGTH_BYTES; ++i) {
        block.bytes[SHA1_BLOCK - 1 - i] = (uint8_t)bit_length;
        bit_length >>= 8;
    }
    if (sha1_compress(&block, first)) {
        uint32_t nonzero = 0;
        // The hardware presents the digest window in native word order.
        for (size_t i = 0; i < SHA1_WORDS; ++i) {
            block.words[i] = REG_READ(SHA_H_BASE + i * sizeof(uint32_t));
            nonzero |= block.words[i];
        }
        if (nonzero) {
            memcpy(digest, block.bytes, SHA1_WORDS * sizeof(uint32_t));
            result = 0;
        }
    }

done:
    forced_memzero(&block, sizeof(block));
    return result;
}
