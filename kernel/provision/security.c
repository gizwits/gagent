#include "security.h"
#include "state.h"
#include "wifi_os.h"
#include "crypto/srp_group.h"

#include "tf-psa-crypto/build_info.h"
#include "mbedtls/constant_time.h"
#include "mbedtls/private/bignum.h"
#include "mbedtls/private/gcm.h"
#include "mbedtls/private/sha512.h"

#include <string.h>

enum { GROUP_BYTES = PROV_WIRE_PUBLIC_KEY_MAX, DIGEST_BYTES = 64, EPHEMERAL_BYTES = 32 };
static const uint8_t generator[GROUP_BYTES] = {[GROUP_BYTES - 1] = 5};

static struct {
    mbedtls_gcm_context gcm;
    uint8_t expected_proof[PROV_WIRE_PROOF_LEN];
    uint8_t device_proof[PROV_WIRE_PROOF_LEN];
    uint8_t nonce[PROV_WIRE_NONCE_LEN];
    bool proof_pending;
    bool ready;
} security;

static bool hash_parts(uint8_t digest[DIGEST_BYTES], const struct prov_wire_span *parts, size_t count)
{
    mbedtls_sha512_context context;
    mbedtls_sha512_init(&context);
    int rc = mbedtls_sha512_starts(&context, 0);
    for (size_t i = 0; i < count && rc == 0; ++i) {
        rc = mbedtls_sha512_update(&context, parts[i].data, parts[i].len);
    }
    if (rc == 0) {
        rc = mbedtls_sha512_finish(&context, digest);
    }
    mbedtls_sha512_free(&context);
    return rc == 0;
}

static bool derive_proofs(struct prov_wire_span client_key, struct prov_wire_span device_key,
                          const uint8_t prime[GROUP_BYTES], const uint8_t key[DIGEST_BYTES])
{
    uint8_t group_hash[DIGEST_BYTES], generator_hash[DIGEST_BYTES], username_hash[DIGEST_BYTES];
    if (mbedtls_sha512(prime, GROUP_BYTES, group_hash, 0) ||
        mbedtls_sha512(generator, sizeof(generator), generator_hash, 0) ||
        mbedtls_sha512(fixture_username, sizeof(fixture_username) - 1, username_hash, 0)) {
        return false;
    }
    for (size_t i = 0; i < sizeof(group_hash); ++i) {
        group_hash[i] ^= generator_hash[i];
    }
    const struct prov_wire_span client_transcript[] = {
        {group_hash, sizeof(group_hash)}, {username_hash, sizeof(username_hash)},
        {fixture_salt, sizeof(fixture_salt)}, client_key, device_key, {key, DIGEST_BYTES},
    };
    const struct prov_wire_span device_transcript[] = {
        client_key, {security.expected_proof, sizeof(security.expected_proof)}, {key, DIGEST_BYTES},
    };
    return hash_parts(security.expected_proof, client_transcript,
                      sizeof(client_transcript) / sizeof(client_transcript[0])) &&
           hash_parts(security.device_proof, device_transcript,
                      sizeof(device_transcript) / sizeof(device_transcript[0]));
}

void prov_security_close(void)
{
    mbedtls_gcm_free(&security.gcm);
    prov_zero(&security, sizeof(security));
}

size_t prov_security_hello(struct prov_wire_span username, struct prov_wire_span client_key,
                           uint8_t device_key[GROUP_BYTES], uint8_t salt[PROV_WIRE_SALT_LEN])
{
    prov_security_close();
    if (!username.data || username.len != sizeof(fixture_username) - 1 ||
        memcmp(username.data, fixture_username, username.len) ||
        !client_key.data || !client_key.len || client_key.len > GROUP_BYTES) {
        return 0;
    }
    enum { N, G, A, B, K, V, SECRET_EXPONENT, U, WORK, MONTGOMERY, MPI_COUNT };
    mbedtls_mpi mpi[MPI_COUNT];
    for (unsigned i = 0; i < MPI_COUNT; ++i) {
        mbedtls_mpi_init(&mpi[i]);
    }
    uint8_t prime[GROUP_BYTES], padded_keys[2][GROUP_BYTES];
    uint8_t random[EPHEMERAL_BYTES], digest[DIGEST_BYTES];
    size_t device_key_len = 0;
    const struct prov_wire_span multiplier[] = {{prime, sizeof(prime)}, {generator, sizeof(generator)}};
    const struct prov_wire_span scrambling[] = {
        {padded_keys[0], GROUP_BYTES}, {padded_keys[1], GROUP_BYTES},
    };

    if (mbedtls_mpi_read_string(&mpi[N], 16, modulus) ||
        mbedtls_mpi_write_binary(&mpi[N], prime, sizeof(prime)) ||
        mbedtls_mpi_lset(&mpi[G], 5) ||
        mbedtls_mpi_read_binary(&mpi[A], client_key.data, client_key.len) ||
        mbedtls_mpi_cmp_int(&mpi[A], 0) <= 0 || mbedtls_mpi_cmp_mpi(&mpi[A], &mpi[N]) >= 0 ||
        mbedtls_mpi_read_string(&mpi[V], 16, fixture_verifier) ||
        !hash_parts(digest, multiplier, 2) || mbedtls_mpi_read_binary(&mpi[K], digest, sizeof(digest)) ||
        wifi_random_bytes(random, sizeof(random))) {
        goto done;
    }

    /* B = (k*v + g^b) % N, where b is a fresh, fixed-width private exponent. */
    random[0] |= 0x80;
    if (mbedtls_mpi_read_binary(&mpi[SECRET_EXPONENT], random, sizeof(random)) ||
        mbedtls_mpi_exp_mod(&mpi[B], &mpi[G], &mpi[SECRET_EXPONENT], &mpi[N], &mpi[MONTGOMERY]) ||
        mbedtls_mpi_mul_mpi(&mpi[WORK], &mpi[K], &mpi[V]) ||
        mbedtls_mpi_add_mpi(&mpi[B], &mpi[B], &mpi[WORK]) ||
        mbedtls_mpi_mod_mpi(&mpi[B], &mpi[B], &mpi[N]) || mbedtls_mpi_cmp_int(&mpi[B], 0) == 0 ||
        mbedtls_mpi_write_binary(&mpi[A], padded_keys[0], GROUP_BYTES) ||
        mbedtls_mpi_write_binary(&mpi[B], padded_keys[1], GROUP_BYTES) ||
        !hash_parts(digest, scrambling, 2) ||
        mbedtls_mpi_read_binary(&mpi[U], digest, sizeof(digest)) || mbedtls_mpi_cmp_int(&mpi[U], 0) == 0) {
        goto done;
    }

    /* S = (A*v^u)^b % N and K = SHA-512(S) with minimal big-endian S. */
    if (mbedtls_mpi_exp_mod(&mpi[WORK], &mpi[V], &mpi[U], &mpi[N], &mpi[MONTGOMERY]) ||
        mbedtls_mpi_mul_mpi(&mpi[WORK], &mpi[WORK], &mpi[A]) ||
        mbedtls_mpi_exp_mod(&mpi[WORK], &mpi[WORK], &mpi[SECRET_EXPONENT], &mpi[N], &mpi[MONTGOMERY])) {
        goto done;
    }
    size_t shared_len = mbedtls_mpi_size(&mpi[WORK]);
    size_t public_len = mbedtls_mpi_size(&mpi[B]);
    if (!shared_len || shared_len > GROUP_BYTES || !public_len || public_len > GROUP_BYTES ||
        mbedtls_mpi_write_binary(&mpi[WORK], prime, shared_len) ||
        mbedtls_sha512(prime, shared_len, digest, 0) ||
        mbedtls_mpi_write_binary(&mpi[N], prime, sizeof(prime)) ||
        mbedtls_mpi_write_binary(&mpi[B], device_key, public_len) ||
        !derive_proofs(client_key, (struct prov_wire_span){device_key, public_len}, prime, digest) ||
        mbedtls_gcm_setkey(&security.gcm, MBEDTLS_CIPHER_ID_AES, digest, 256)) {
        goto done;
    }
    memcpy(salt, fixture_salt, sizeof(fixture_salt));
    security.proof_pending = true;
    device_key_len = public_len;

done:
    prov_zero(random, sizeof(random));
    prov_zero(digest, sizeof(digest));
    prov_zero(prime, sizeof(prime));
    for (unsigned i = 0; i < MPI_COUNT; ++i) {
        mbedtls_mpi_free(&mpi[i]);
    }
    if (!device_key_len) {
        prov_security_close();
    }
    return device_key_len;
}

bool prov_security_proof(const uint8_t *client_proof, uint8_t *device_proof, uint8_t *nonce)
{
    if (!security.proof_pending ||
        mbedtls_ct_memcmp(client_proof, security.expected_proof, sizeof(security.expected_proof)) ||
        wifi_random_bytes(security.nonce, 8)) {
        prov_security_close();
        return false;
    }
    security.nonce[11] = 1;
    memcpy(nonce, security.nonce, sizeof(security.nonce));
    memcpy(device_proof, security.device_proof, sizeof(security.device_proof));
    prov_zero(security.expected_proof, sizeof(security.expected_proof));
    prov_zero(security.device_proof, sizeof(security.device_proof));
    security.proof_pending = false;
    security.ready = true;
    return true;
}

static void advance_nonce(void)
{
    for (size_t i = sizeof(security.nonce); i > 8; --i) {
        if (++security.nonce[i - 1]) {
            return;
        }
    }
    prov_security_close();
}

bool prov_security_decrypt(const uint8_t *ciphertext, size_t length, uint8_t *plaintext)
{
    if (!security.ready || length < PROV_SECURITY_TAG_LEN) {
        return false;
    }
    size_t payload_len = length - PROV_SECURITY_TAG_LEN;
    if (mbedtls_gcm_auth_decrypt(&security.gcm, payload_len, security.nonce, sizeof(security.nonce),
                                NULL, 0, ciphertext + payload_len, PROV_SECURITY_TAG_LEN,
                                ciphertext, plaintext)) {
        prov_zero(plaintext, payload_len);
        return false;
    }
    advance_nonce();
    return true;
}

bool prov_security_encrypt(const uint8_t *plaintext, size_t length, uint8_t *ciphertext)
{
    if (!security.ready ||
        mbedtls_gcm_crypt_and_tag(&security.gcm, MBEDTLS_GCM_ENCRYPT, length,
                                 security.nonce, sizeof(security.nonce), NULL, 0,
                                 plaintext, ciphertext, PROV_SECURITY_TAG_LEN, ciphertext + length)) {
        return false;
    }
    advance_nonce();
    return true;
}
