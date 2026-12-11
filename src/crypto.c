/* SHA-256, HMAC-SHA256, PBKDF2-HMAC-SHA256 and ChaCha20-Poly1305 (RFC 8439). C11, no deps.
 * Poly1305 uses 26-bit limbs (the public-domain "donna" 32-bit layout). */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "crypto.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/random.h>

void sc_wipe(void *p, size_t n) {
    volatile unsigned char *v = p;
    while (n--) *v++ = 0;
}

int sc_random(void *buf, size_t n) {
    unsigned char *b = buf;
    while (n) {
        ssize_t r = getrandom(b, n, 0);
        if (r < 0) { if (errno == EINTR) continue; return -1; }
        b += r; n -= (size_t)r;
    }
    return 0;
}

/* ---- SHA-256 ---- */
typedef struct { uint32_t h[8]; uint64_t len; uint8_t buf[64]; size_t n; } sha256_t;
static const uint32_t K[64] = {
    0x428a2f98,0x71374491,0xb5c0fbcf,0xe9b5dba5,0x3956c25b,0x59f111f1,0x923f82a4,0xab1c5ed5,
    0xd807aa98,0x12835b01,0x243185be,0x550c7dc3,0x72be5d74,0x80deb1fe,0x9bdc06a7,0xc19bf174,
    0xe49b69c1,0xefbe4786,0x0fc19dc6,0x240ca1cc,0x2de92c6f,0x4a7484aa,0x5cb0a9dc,0x76f988da,
    0x983e5152,0xa831c66d,0xb00327c8,0xbf597fc7,0xc6e00bf3,0xd5a79147,0x06ca6351,0x14292967,
    0x27b70a85,0x2e1b2138,0x4d2c6dfc,0x53380d13,0x650a7354,0x766a0abb,0x81c2c92e,0x92722c85,
    0xa2bfe8a1,0xa81a664b,0xc24b8b70,0xc76c51a3,0xd192e819,0xd6990624,0xf40e3585,0x106aa070,
    0x19a4c116,0x1e376c08,0x2748774c,0x34b0bcb5,0x391c0cb3,0x4ed8aa4a,0x5b9cca4f,0x682e6ff3,
    0x748f82ee,0x78a5636f,0x84c87814,0x8cc70208,0x90befffa,0xa4506ceb,0xbef9a3f7,0xc67178f2};
static uint32_t ror(uint32_t x, int k) { return (x >> k) | (x << (32 - k)); }
static void sha_block(sha256_t *s, const uint8_t *p) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4*i] << 24 | (uint32_t)p[4*i+1] << 16 | (uint32_t)p[4*i+2] << 8 | p[4*i+3];
    for (int i = 16; i < 64; i++) {
        uint32_t s0 = ror(w[i-15], 7) ^ ror(w[i-15], 18) ^ (w[i-15] >> 3);
        uint32_t s1 = ror(w[i-2], 17) ^ ror(w[i-2], 19) ^ (w[i-2] >> 10);
        w[i] = w[i-16] + s0 + w[i-7] + s1;
    }
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], f = s->h[5], g = s->h[6], h = s->h[7];
    for (int i = 0; i < 64; i++) {
        uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
    sc_wipe(w, sizeof w);
}
static void sha_init(sha256_t *s) {
    static const uint32_t iv[8] = {0x6a09e667,0xbb67ae85,0x3c6ef372,0xa54ff53a,0x510e527f,0x9b05688c,0x1f83d9ab,0x5be0cd19};
    memcpy(s->h, iv, sizeof iv); s->len = 0; s->n = 0;
}
static void sha_up(sha256_t *s, const uint8_t *p, size_t n) {
    s->len += n;
    while (n) {
        size_t k = 64 - s->n < n ? 64 - s->n : n;
        memcpy(s->buf + s->n, p, k); s->n += k; p += k; n -= k;
        if (s->n == 64) { sha_block(s, s->buf); s->n = 0; }
    }
}
static void sha_fin(sha256_t *s, uint8_t out[32]) {
    uint64_t bits = s->len * 8;
    uint8_t pad = 0x80, z = 0, lb[8];
    sha_up(s, &pad, 1);
    while (s->n != 56) sha_up(s, &z, 1);
    for (int i = 0; i < 8; i++) lb[i] = (uint8_t)(bits >> (56 - 8 * i));
    sha_up(s, lb, 8);
    for (int i = 0; i < 8; i++) { out[4*i] = (uint8_t)(s->h[i] >> 24); out[4*i+1] = (uint8_t)(s->h[i] >> 16); out[4*i+2] = (uint8_t)(s->h[i] >> 8); out[4*i+3] = (uint8_t)s->h[i]; }
    sc_wipe(s, sizeof *s);
}
void sc_sha256(const void *data, size_t n, uint8_t out[32]) {
    sha256_t s; sha_init(&s); sha_up(&s, data, n); sha_fin(&s, out);
}

/* ---- HMAC / PBKDF2 ---- */
typedef struct { sha256_t in, out; } hmac_t;
static void hmac_init(hmac_t *m, const uint8_t *key, size_t kl) {
    uint8_t k[64] = {0}, ip[64], op[64];
    if (kl > 64) sc_sha256(key, kl, k); else memcpy(k, key, kl);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sha_init(&m->in); sha_up(&m->in, ip, 64);
    sha_init(&m->out); sha_up(&m->out, op, 64);
    sc_wipe(k, sizeof k); sc_wipe(ip, sizeof ip); sc_wipe(op, sizeof op);
}
static void hmac_fin(hmac_t *m, uint8_t out[32]) {
    uint8_t inner[32];
    sha_fin(&m->in, inner);
    sha_up(&m->out, inner, 32);
    sha_fin(&m->out, out);
    sc_wipe(inner, sizeof inner);
}
void sc_hmac_sha256(const uint8_t *key, size_t kl, const uint8_t *msg, size_t ml, uint8_t out[32]) {
    hmac_t m; hmac_init(&m, key, kl); sha_up(&m.in, msg, ml); hmac_fin(&m, out);
}
void sc_pbkdf2_sha256(const uint8_t *pw, size_t pl, const uint8_t *salt, size_t sl,
                      uint32_t iterations, uint8_t *out, size_t outlen) {
    hmac_t base; hmac_init(&base, pw, pl);   /* the keyed state is reused for every round */
    for (uint32_t blk = 1; outlen; blk++) {
        uint8_t u[32], t[32], be[4] = {(uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk};
        hmac_t m = base;
        sha_up(&m.in, salt, sl); sha_up(&m.in, be, 4); hmac_fin(&m, u);
        memcpy(t, u, 32);
        for (uint32_t i = 1; i < iterations; i++) {
            m = base; sha_up(&m.in, u, 32); hmac_fin(&m, u);
            for (int j = 0; j < 32; j++) t[j] ^= u[j];
        }
        size_t k = outlen < 32 ? outlen : 32;
        memcpy(out, t, k); out += k; outlen -= k;
        sc_wipe(u, sizeof u); sc_wipe(t, sizeof t);
    }
    sc_wipe(&base, sizeof base);
}

/* ---- ChaCha20 ---- */
static uint32_t rl(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void st32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
#define QR(a, b, c, d) a += b; d ^= a; d = rl(d, 16); c += d; b ^= c; b = rl(b, 12); a += b; d ^= a; d = rl(d, 8); c += d; b ^= c; b = rl(b, 7)
static void chacha_block(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12], uint8_t out[64]) {
    uint32_t s[16], x[16];
    s[0] = 0x61707865; s[1] = 0x3320646e; s[2] = 0x79622d32; s[3] = 0x6b206574;
    for (int i = 0; i < 8; i++) s[4 + i] = le32(key + 4 * i);
    s[12] = ctr; s[13] = le32(nonce); s[14] = le32(nonce + 4); s[15] = le32(nonce + 8);
    memcpy(x, s, sizeof s);
    for (int i = 0; i < 10; i++) {
        QR(x[0], x[4], x[8], x[12]); QR(x[1], x[5], x[9], x[13]); QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
        QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]); QR(x[2], x[7], x[8], x[13]); QR(x[3], x[4], x[9], x[14]);
    }
    for (int i = 0; i < 16; i++) st32(out + 4 * i, x[i] + s[i]);
    sc_wipe(s, sizeof s); sc_wipe(x, sizeof x);
}
static void chacha_xor(const uint8_t key[32], uint32_t ctr, const uint8_t nonce[12], const uint8_t *in, uint8_t *out, size_t n) {
    uint8_t ks[64];
    while (n) {
        chacha_block(key, ctr++, nonce, ks);
        size_t k = n < 64 ? n : 64;
        for (size_t i = 0; i < k; i++) out[i] = in[i] ^ ks[i];
        in += k; out += k; n -= k;
    }
    sc_wipe(ks, sizeof ks);
}

/* ---- Poly1305 ---- */
typedef struct { uint32_t r[5], h[5], pad[4]; uint8_t buf[16]; size_t n; } poly_t;
static void poly_init(poly_t *p, const uint8_t key[32]) {
    p->r[0] = le32(key) & 0x3ffffff;
    p->r[1] = (le32(key + 3) >> 2) & 0x3ffff03;
    p->r[2] = (le32(key + 6) >> 4) & 0x3ffc0ff;
    p->r[3] = (le32(key + 9) >> 6) & 0x3f03fff;
    p->r[4] = (le32(key + 12) >> 8) & 0x00fffff;
    for (int i = 0; i < 5; i++) p->h[i] = 0;
    for (int i = 0; i < 4; i++) p->pad[i] = le32(key + 16 + 4 * i);
    p->n = 0;
}
static void poly_blocks(poly_t *p, const uint8_t *m, size_t bytes, uint32_t hibit) {
    uint32_t r0 = p->r[0], r1 = p->r[1], r2 = p->r[2], r3 = p->r[3], r4 = p->r[4];
    uint32_t s1 = r1 * 5, s2 = r2 * 5, s3 = r3 * 5, s4 = r4 * 5;
    uint32_t h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4];
    while (bytes >= 16) {
        h0 += le32(m) & 0x3ffffff;
        h1 += (le32(m + 3) >> 2) & 0x3ffffff;
        h2 += (le32(m + 6) >> 4) & 0x3ffffff;
        h3 += (le32(m + 9) >> 6) & 0x3ffffff;
        h4 += (le32(m + 12) >> 8) | hibit;
        uint64_t d0 = (uint64_t)h0 * r0 + (uint64_t)h1 * s4 + (uint64_t)h2 * s3 + (uint64_t)h3 * s2 + (uint64_t)h4 * s1;
        uint64_t d1 = (uint64_t)h0 * r1 + (uint64_t)h1 * r0 + (uint64_t)h2 * s4 + (uint64_t)h3 * s3 + (uint64_t)h4 * s2;
        uint64_t d2 = (uint64_t)h0 * r2 + (uint64_t)h1 * r1 + (uint64_t)h2 * r0 + (uint64_t)h3 * s4 + (uint64_t)h4 * s3;
        uint64_t d3 = (uint64_t)h0 * r3 + (uint64_t)h1 * r2 + (uint64_t)h2 * r1 + (uint64_t)h3 * r0 + (uint64_t)h4 * s4;
        uint64_t d4 = (uint64_t)h0 * r4 + (uint64_t)h1 * r3 + (uint64_t)h2 * r2 + (uint64_t)h3 * r1 + (uint64_t)h4 * r0;
        uint32_t c;
        c = (uint32_t)(d0 >> 26); h0 = (uint32_t)d0 & 0x3ffffff; d1 += c;
        c = (uint32_t)(d1 >> 26); h1 = (uint32_t)d1 & 0x3ffffff; d2 += c;
        c = (uint32_t)(d2 >> 26); h2 = (uint32_t)d2 & 0x3ffffff; d3 += c;
        c = (uint32_t)(d3 >> 26); h3 = (uint32_t)d3 & 0x3ffffff; d4 += c;
        c = (uint32_t)(d4 >> 26); h4 = (uint32_t)d4 & 0x3ffffff; h0 += c * 5;
        c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
        m += 16; bytes -= 16;
    }
    p->h[0] = h0; p->h[1] = h1; p->h[2] = h2; p->h[3] = h3; p->h[4] = h4;
}
static void poly_up(poly_t *p, const uint8_t *m, size_t n) {
    if (p->n) {
        size_t k = 16 - p->n < n ? 16 - p->n : n;
        memcpy(p->buf + p->n, m, k); p->n += k; m += k; n -= k;
        if (p->n < 16) return;
        poly_blocks(p, p->buf, 16, 1u << 24); p->n = 0;
    }
    size_t full = n & ~(size_t)15;
    if (full) { poly_blocks(p, m, full, 1u << 24); m += full; n -= full; }
    if (n) { memcpy(p->buf, m, n); p->n = n; }
}
static void poly_fin(poly_t *p, uint8_t mac[16]) {
    if (p->n) {
        p->buf[p->n] = 1;
        for (size_t i = p->n + 1; i < 16; i++) p->buf[i] = 0;
        poly_blocks(p, p->buf, 16, 0);
    }
    uint32_t h0 = p->h[0], h1 = p->h[1], h2 = p->h[2], h3 = p->h[3], h4 = p->h[4], c;
    c = h1 >> 26; h1 &= 0x3ffffff; h2 += c;
    c = h2 >> 26; h2 &= 0x3ffffff; h3 += c;
    c = h3 >> 26; h3 &= 0x3ffffff; h4 += c;
    c = h4 >> 26; h4 &= 0x3ffffff; h0 += c * 5;
    c = h0 >> 26; h0 &= 0x3ffffff; h1 += c;
    uint32_t g0 = h0 + 5; c = g0 >> 26; g0 &= 0x3ffffff;
    uint32_t g1 = h1 + c; c = g1 >> 26; g1 &= 0x3ffffff;
    uint32_t g2 = h2 + c; c = g2 >> 26; g2 &= 0x3ffffff;
    uint32_t g3 = h3 + c; c = g3 >> 26; g3 &= 0x3ffffff;
    uint32_t g4 = h4 + c - (1u << 26);
    uint32_t mask = (g4 >> 31) - 1;   /* all ones when h >= p */
    g0 &= mask; g1 &= mask; g2 &= mask; g3 &= mask; g4 &= mask;
    mask = ~mask;
    h0 = (h0 & mask) | g0; h1 = (h1 & mask) | g1; h2 = (h2 & mask) | g2; h3 = (h3 & mask) | g3; h4 = (h4 & mask) | g4;
    h0 = (h0 | (h1 << 26)) & 0xffffffff;
    h1 = ((h1 >> 6) | (h2 << 20)) & 0xffffffff;
    h2 = ((h2 >> 12) | (h3 << 14)) & 0xffffffff;
    h3 = ((h3 >> 18) | (h4 << 8)) & 0xffffffff;
    uint64_t f;
    f = (uint64_t)h0 + p->pad[0]; h0 = (uint32_t)f;
    f = (uint64_t)h1 + p->pad[1] + (f >> 32); h1 = (uint32_t)f;
    f = (uint64_t)h2 + p->pad[2] + (f >> 32); h2 = (uint32_t)f;
    f = (uint64_t)h3 + p->pad[3] + (f >> 32); h3 = (uint32_t)f;
    st32(mac, h0); st32(mac + 4, h1); st32(mac + 8, h2); st32(mac + 12, h3);
    sc_wipe(p, sizeof *p);
}

/* ---- AEAD (RFC 8439 2.8) ---- */
static void aead_tag(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al,
                     const uint8_t *ct, size_t n, uint8_t tag[16]) {
    uint8_t blk[64], z[16] = {0}, lens[16];
    chacha_block(key, 0, nonce, blk);
    poly_t p; poly_init(&p, blk);
    poly_up(&p, aad, al); if (al % 16) poly_up(&p, z, 16 - al % 16);
    poly_up(&p, ct, n);  if (n % 16) poly_up(&p, z, 16 - n % 16);
    for (int i = 0; i < 8; i++) { lens[i] = (uint8_t)((uint64_t)al >> (8 * i)); lens[8 + i] = (uint8_t)((uint64_t)n >> (8 * i)); }
    poly_up(&p, lens, 16);
    poly_fin(&p, tag);
    sc_wipe(blk, sizeof blk);
}
void sc_aead_seal(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al,
                  const uint8_t *pt, size_t n, uint8_t *ct, uint8_t tag[16]) {
    chacha_xor(key, 1, nonce, pt, ct, n);
    aead_tag(key, nonce, aad, al, ct, n, tag);
}
int sc_aead_open(const uint8_t key[32], const uint8_t nonce[12], const uint8_t *aad, size_t al,
                 const uint8_t *ct, size_t n, const uint8_t tag[16], uint8_t *pt) {
    uint8_t want[16]; unsigned diff = 0;
    aead_tag(key, nonce, aad, al, ct, n, want);
    for (int i = 0; i < 16; i++) diff |= want[i] ^ tag[i];
    sc_wipe(want, sizeof want);
    if (diff) return -1;
    chacha_xor(key, 1, nonce, ct, pt, n);
    return 0;
}

/* ---- self-test with the RFC vectors ---- */
static int hexeq(const uint8_t *b, size_t n, const char *hex) {
    for (size_t i = 0; i < n; i++) { unsigned v; if (sscanf(hex + 2 * i, "%2x", &v) != 1 || v != b[i]) return 0; }
    return hex[2 * n] == 0;
}
static void unhex(const char *h, uint8_t *o) { for (size_t i = 0; h[2*i]; i++) { unsigned v; sscanf(h + 2 * i, "%2x", &v); o[i] = (uint8_t)v; } }
int sc_selftest(char *why, size_t wn) {
    uint8_t d[64];
    sc_sha256("abc", 3, d);   /* FIPS 180-2 */
    if (!hexeq(d, 32, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad")) { snprintf(why, wn, "sha256"); return -1; }
    { uint8_t key[20]; memset(key, 0x0b, 20);   /* RFC 4231 case 1 */
      sc_hmac_sha256(key, 20, (const uint8_t *)"Hi There", 8, d);
      if (!hexeq(d, 32, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7")) { snprintf(why, wn, "hmac-sha256"); return -1; } }
    sc_pbkdf2_sha256((const uint8_t *)"password", 8, (const uint8_t *)"salt", 4, 4096, d, 32);  /* RFC 7914 / common vector */
    if (!hexeq(d, 32, "c5e478d59288c841aa530db6845c4c8d962893a001ce4e11a4963873aa98134a")) { snprintf(why, wn, "pbkdf2"); return -1; }
    { /* RFC 8439 2.8.2 */
      uint8_t key[32], nonce[12], aad[12], tag[16], ct[114], pt[114];
      const char *plain = "Ladies and Gentlemen of the class of '99: If I could offer you only one tip for the future, sunscreen would be it.";
      unhex("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f", key);
      unhex("070000004041424344454647", nonce);
      unhex("50515253c0c1c2c3c4c5c6c7", aad);
      sc_aead_seal(key, nonce, aad, 12, (const uint8_t *)plain, 114, ct, tag);
      if (!hexeq(tag, 16, "1ae10b594f09e26a7e902ecbd0600691")) { snprintf(why, wn, "aead tag"); return -1; }
      if (!hexeq(ct, 8, "d31a8d34648e60db")) { snprintf(why, wn, "aead ciphertext"); return -1; }
      if (sc_aead_open(key, nonce, aad, 12, ct, 114, tag, pt) || memcmp(pt, plain, 114)) { snprintf(why, wn, "aead open"); return -1; }
      ct[5] ^= 1;
      if (!sc_aead_open(key, nonce, aad, 12, ct, 114, tag, pt)) { snprintf(why, wn, "aead accepted a forged ciphertext"); return -1; }
    }
    snprintf(why, wn, "sha256, hmac-sha256, pbkdf2-sha256, chacha20-poly1305: ok");
    return 0;
}
