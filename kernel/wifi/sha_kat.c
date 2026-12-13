#include "irq.h"
#include "runtime.h"
#include "wpa_profile.h"

extern int pbkdf2_sha1(const char *password, const uint8_t *ssid, size_t ssid_len,
                       int iterations, uint8_t *key, size_t key_len);

static const char *const sha_answers[] = {
    "da39a3ee5e6b4b0d3255bfef95601890afd80709",
    "a9993e364706816aba3e25717850c26c9cd0d89d",
    "8ae2d46729cfe68ff927af5eec9c7d1b66d65ac2",
    "636e2ec698dac903498e648bd2f3af641d3c88cb",
    "6d942da0c4392b123528f2905c713a3ce28364bd",
    "c6138d514ffa2135bfce0ed0b8fac65669917ec7",
    "69bd728ad6e13cd76ff19751fde427b00e395746",
    "41c89d06001bab4ab78736b44efe7ce18ce6ae08",
    "d3dbd653bd8597b7475321b60a36891278e6a04a",
    "e6434bc401f98603d7eda504790c98c67385d535",
};
static const size_t sha_lengths[] = { 0, 3, 55, 56, 63, 64, 65, 119, 120, 128 };
static volatile uint32_t boot_cookie = UINT32_C(0x1801f1a5);

struct pbkdf2_case {
    const char *password;
    const uint8_t *ssid;
    size_t ssid_len;
    const char *answer;
};

_Static_assert(sizeof(sha_lengths) / sizeof(sha_lengths[0]) ==
               sizeof(sha_answers) / sizeof(sha_answers[0]), "SHA-1 vector count");

static bool matches(const uint8_t *output, size_t length, const char *expected)
{
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        if (hex[output[i] >> 4] != expected[2 * i] ||
            hex[output[i] & 15] != expected[2 * i + 1]) {
            return false;
        }
    }
    return true;
}

static _Noreturn void halt(void)
{
    for (;;) {
        __asm__ volatile ("wfi");
    }
}

static _Noreturn void fail(const char *stage, unsigned index)
{
    ets_printf("WIFI SHA_KAT fail stage=%s case=%u\r\n", stage, index + 1);
    halt();
}

static void sha_vectors(const uint8_t data[128])
{
    static const uint8_t abc[] = { 'a', 'b', 'c' };
    const uint8_t *abc_parts[] = { abc };
    const size_t abc_lengths[] = { sizeof(abc) };

    for (unsigned i = 0; i < sizeof(sha_lengths) / sizeof(sha_lengths[0]); ++i) {
        const uint8_t *input = i == 1 ? abc : data;
        size_t part = sha_lengths[i] / 3;
        const uint8_t *pieces[] = { input, input + part, input + 2 * part };
        const size_t lengths[] = { part, part, sha_lengths[i] - 2 * part };
        uint8_t digest[20];
        if (!wifi_sha1_claim() || wifi_sha1_claim()) {
            fail("claim", i);
        }
        if (wifi_sha1_vector(3, pieces, lengths, digest) ||
            !matches(digest, sizeof(digest), sha_answers[i])) {
            fail("sha1_vector", i);
        }
        if (wifi_sha1_vector(1, abc_parts, abc_lengths, digest) ||
            !matches(digest, sizeof(digest), sha_answers[1])) {
            fail("sha1_reuse", i);
        }
        wifi_sha1_release();
    }
}

static void pbkdf2_vectors(const uint8_t data[128])
{
    // Public WPA vector and two vectors computed independently with hashlib.pbkdf2_hmac.
    const struct pbkdf2_case tests[] = {
        { "password", (const uint8_t *)"IEEE", 4,
          "f42c6fc52df0ebef9ebb4b90b38a5f902e83fe1b135a70e23aed762e9710a12e" },
        { "espressif", (const uint8_t *)"espressif", 9,
          "e790d06567f0bfcaca10880b85b233e5e1d5e5b8d0fd946056955e415a7ffafa" },
        { "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", data, 32,
          "92b2eaadb14cabdd766bdee9513be42de720f6ef11cf43390c31debe081c1149" },
    };
    enum { ITERATIONS = 4096 };
    uint8_t key[32];

    for (unsigned i = 0; i < sizeof(tests) / sizeof(tests[0]); ++i) {
        const struct pbkdf2_case *test = &tests[i];
        if (pbkdf2_sha1(test->password, test->ssid, test->ssid_len, ITERATIONS, key, sizeof(key)) ||
            !matches(key, sizeof(key), test->answer)) {
            fail("pbkdf2_software", i);
        }
        if (!wifi_sha1_claim()) {
            fail("pbkdf2_claim", i);
        }
        int error = wifi_hw_pbkdf2_sha1(test->password, test->ssid, test->ssid_len,
                                       ITERATIONS, key, sizeof(key));
        wifi_sha1_release();
        if (error || !matches(key, sizeof(key), test->answer)) {
            fail("pbkdf2_hardware", i);
        }
    }
}

void app_init(void)
{
    c3_irq_init();
    if (boot_cookie != UINT32_C(0x1801f1a5)) {
        fail("loaded_data", 0);
    }
    uint8_t data[128];
    for (size_t i = 0; i < sizeof(data); ++i) {
        data[i] = (uint8_t)i;
    }
    sha_vectors(data);
    pbkdf2_vectors(data);
    ets_printf("WIFI SHA_KAT pass sha1_cases=10 pbkdf2_cases=3\r\n");
    halt();
}
