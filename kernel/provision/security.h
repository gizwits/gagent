#ifndef GAGENTS_PROVISION_SECURITY_H
#define GAGENTS_PROVISION_SECURITY_H

#include "wire.h"

enum { PROV_SECURITY_TAG_LEN = 16 };

/* Single Security 2 session. The backend verifies the configured username,
 * authenticates the proof, and clears all key material in close(). */
size_t prov_security_hello(struct prov_wire_span username, struct prov_wire_span client_key,
                           uint8_t device_key[PROV_WIRE_PUBLIC_KEY_MAX],
                           uint8_t salt[PROV_WIRE_SALT_LEN]);
bool prov_security_proof(const uint8_t *client_proof, uint8_t *device_proof, uint8_t *nonce);
void prov_security_close(void);

/* Decrypt length includes the GCM tag. Encrypt writes length plus the tag.
 * Each successful operation advances the shared Security 2 nonce counter. */
bool prov_security_decrypt(const uint8_t *ciphertext, size_t length, uint8_t *plaintext);
bool prov_security_encrypt(const uint8_t *plaintext, size_t length, uint8_t *ciphertext);

#endif
