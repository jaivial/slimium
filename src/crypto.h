/* SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256 and ChaCha20-Poly1305 (RFC 8439). C11, no deps. */
#ifndef SLIM_CRYPTO_H
#define SLIM_CRYPTO_H
#include <stddef.h>
#include <stdint.h>

void sc_sha256(const void *data, size_t n, uint8_t out[32]);
void sc_hmac_sha256(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[32]);
void sc_pbkdf2_sha256(const uint8_t *pw, size_t pl, const uint8_t *salt, size_t sl,
                      uint32_t iterations, uint8_t *out, size_t outlen);
/* AEAD: ct gets n bytes, tag 16 bytes. open returns 0 when the tag verifies (pt written only then). */
void sc_aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al,
                  const uint8_t *pt, size_t n, uint8_t *ct, uint8_t tag[16]);
int sc_aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al,
                 const uint8_t *ct, size_t n, const uint8_t tag[16], uint8_t *pt);
int sc_random(void *buf, size_t n);          /* getrandom(2); 0 ok */
void sc_wipe(void *p, size_t n);             /* not optimised away */
int sc_selftest(char *why, size_t wn);       /* RFC vectors; 0 ok */

#endif
