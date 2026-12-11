/* Minimal QR decoder for codes rendered on screen (2FA enrollment): axis-aligned, no perspective.
 * Pixels in, text out: grid sampling from the finder pattern, format info (BCH by nearest
 * codeword), unmasking, zigzag read, block de-interleave, Reed-Solomon correction (Berlekamp-
 * Massey, Chien, Forney), numeric / alphanumeric / byte segments. C11, no dependencies. */
#include "qr.h"
#include <stdlib.h>
#include <string.h>
#include "qr_tables.h"

/* ---- GF(256), polynomial 0x11d ---- */
static unsigned char gexp[512], glog[256];
static void gf_init(void) {
    static int done;
    if (done) return;
    int x = 1;
    for (int i = 0; i < 255; i++) { gexp[i] = (unsigned char)x; glog[x] = (unsigned char)i; x <<= 1; if (x & 0x100) x ^= 0x11d; }
    for (int i = 255; i < 512; i++) gexp[i] = gexp[i - 255];
    done = 1;
}
static unsigned char gmul(unsigned a, unsigned b) { return (a && b) ? gexp[glog[a] + glog[b]] : 0; }
static unsigned char gdiv(unsigned a, unsigned b) { return a ? gexp[(glog[a] + 255 - glog[b]) % 255] : 0; }
static unsigned char gpow(int p) { p %= 255; if (p < 0) p += 255; return gexp[p]; }

/* Correct one block in place (r[0] = highest degree). 0 ok (possibly corrected), -1 too damaged. */
static int rs_correct(unsigned char *r, int n, int ec) {
    unsigned char S[70] = {0}, C[71] = {1}, B[71] = {1}, T[71];
    int any = 0;
    for (int j = 0; j < ec; j++) {
        unsigned char s = 0, a = gpow(j);
        for (int i = 0; i < n; i++) s = gmul(s, a) ^ r[i];
        S[j] = s; any |= s;
    }
    if (!any) return 0;
    int L = 0, m = 1; unsigned char b = 1;
    for (int k = 0; k < ec; k++) {
        unsigned char d = S[k];
        for (int i = 1; i <= L; i++) d ^= gmul(C[i], S[k - i]);
        if (!d) { m++; continue; }
        unsigned char coef = gdiv(d, b);
        memcpy(T, C, sizeof T);
        for (int i = 0; i + m <= ec; i++) C[i + m] ^= gmul(coef, B[i]);
        if (2 * L <= k) { L = k + 1 - L; memcpy(B, T, sizeof B); b = d; m = 1; }
        else m++;
    }
    if (L == 0 || 2 * L > ec) return -1;
    /* Omega = S(x) * Lambda(x) mod x^ec */
    unsigned char Om[70] = {0};
    for (int i = 0; i < ec; i++)
        for (int j = 0; j <= L && i + j < ec; j++) Om[i + j] ^= gmul(S[i], C[j]);
    int found = 0;
    for (int i = 0; i < n; i++) {
        int p = n - 1 - i;                 /* degree of this position */
        unsigned char xinv = gpow(-p), v = 0, xp = 1;
        for (int k = 0; k <= L; k++) { v ^= gmul(C[k], xp); xp = gmul(xp, xinv); }
        if (v) continue;
        unsigned char om = 0, dl = 0; xp = 1;
        for (int k = 0; k < ec; k++) { om ^= gmul(Om[k], xp); xp = gmul(xp, xinv); }
        xp = 1;   /* Lambda'(x) = sum over odd k of C[k] x^(k-1) */
        for (int k = 1; k <= L; k += 2) { dl ^= gmul(C[k], xp); xp = gmul(xp, gmul(xinv, xinv)); }
        if (!dl) return -1;
        r[i] ^= gmul(gpow(p), gdiv(om, dl));
        found++;
    }
    if (found != L) return -1;
    for (int j = 0; j < ec; j++) {
        unsigned char s = 0, a = gpow(j);
        for (int i = 0; i < n; i++) s = gmul(s, a) ^ r[i];
        if (s) return -1;
    }
    return 0;
}

/* ---- grid ---- */
typedef struct { int n; unsigned char m[177][177]; unsigned char fn[177][177]; } grid_t;

static void mark(grid_t *g, int r0, int c0, int h, int w) {
    for (int r = r0; r < r0 + h; r++) for (int c = c0; c < c0 + w; c++)
        if (r >= 0 && c >= 0 && r < g->n && c < g->n) g->fn[r][c] = 1;
}
static void function_patterns(grid_t *g, int ver) {
    int n = g->n;
    memset(g->fn, 0, sizeof g->fn);
    mark(g, 0, 0, 9, 9); mark(g, 0, n - 8, 9, 8); mark(g, n - 8, 0, 8, 9);
    mark(g, 6, 0, 1, n); mark(g, 0, 6, n, 1);
    const unsigned char *a = QR_ALIGN[ver - 1];
    int na = 0; while (na < 8 && a[na]) na++;
    for (int i = 0; i < na; i++) for (int j = 0; j < na; j++) {
        if ((i == 0 && j == 0) || (i == 0 && j == na - 1) || (i == na - 1 && j == 0)) continue;
        mark(g, a[i] - 2, a[j] - 2, 5, 5);
    }
    if (ver >= 7) { mark(g, 0, n - 11, 6, 3); mark(g, n - 11, 0, 3, 6); }
}
static int mask_bit(int k, int i, int j) {
    switch (k) {
    case 0: return (i + j) % 2 == 0;
    case 1: return i % 2 == 0;
    case 2: return j % 3 == 0;
    case 3: return (i + j) % 3 == 0;
    case 4: return ((i / 2) + (j / 3)) % 2 == 0;
    case 5: return (i * j) % 2 + (i * j) % 3 == 0;
    case 6: return ((i * j) % 2 + (i * j) % 3) % 2 == 0;
    default: return ((i * j) % 3 + (i + j) % 2) % 2 == 0;
    }
}
static int popcount(unsigned v) { int c = 0; while (v) { c += v & 1; v >>= 1; } return c; }
static int read_format(const grid_t *g, int *ecc, int *mask) {
    static const int xs[15] = {8, 8, 8, 8, 8, 8, 8, 8, 7, 5, 4, 3, 2, 1, 0};
    static const int ys[15] = {0, 1, 2, 3, 4, 5, 7, 8, 8, 8, 8, 8, 8, 8, 8};
    unsigned f1 = 0, f2 = 0; int n = g->n;
    for (int i = 14; i >= 0; i--) f1 = (f1 << 1) | g->m[ys[i]][xs[i]];
    for (int i = 0; i < 7; i++) f2 = (f2 << 1) | g->m[n - 1 - i][8];
    for (int i = 0; i < 8; i++) f2 = (f2 << 1) | g->m[8][n - 8 + i];
    int best = -1, bd = 99;
    for (unsigned d = 0; d < 32; d++) {
        unsigned code = d << 10;
        for (int i = 14; i >= 10; i--) if (code & (1u << i)) code ^= 0x537u << (i - 10);
        code = ((d << 10) | code) ^ 0x5412;
        int e = popcount(code ^ f1), e2 = popcount(code ^ f2);
        if (e2 < e) e = e2;
        if (e < bd) { bd = e; best = (int)d; }
    }
    if (bd > 3) return -1;
    *ecc = best >> 3; *mask = best & 7;
    return 0;
}

/* ---- bitstream ---- */
typedef struct { const unsigned char *d; size_t n, pos; } bits_t;
static int take(bits_t *b, int k) {
    int v = 0;
    for (int i = 0; i < k; i++) {
        if (b->pos >= b->n * 8) return -1;
        v = (v << 1) | ((b->d[b->pos / 8] >> (7 - b->pos % 8)) & 1);
        b->pos++;
    }
    return v;
}
static int parse_data(const unsigned char *d, size_t n, int ver, char *out, size_t outn) {
    static const char AN[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
    bits_t b = {d, n, 0}; size_t o = 0;
    int sz = ver <= 9 ? 0 : ver <= 26 ? 1 : 2;
#define PUT(ch) do { if (o + 1 >= outn) return -1; out[o++] = (char)(ch); } while (0)
    for (;;) {
        int mode = take(&b, 4);
        if (mode <= 0) break;
        if (mode == 7) { int e = take(&b, 8); if (e < 0) return -1; if (e & 0x80) take(&b, (e & 0x40) ? 16 : 8); continue; }
        if (mode == 1) {
            int cnt = take(&b, (int[]){10, 12, 14}[sz]);
            if (cnt < 0) return -1;
            for (; cnt >= 3; cnt -= 3) { int v = take(&b, 10); if (v < 0 || v > 999) return -1; PUT('0' + v / 100); PUT('0' + v / 10 % 10); PUT('0' + v % 10); }
            if (cnt == 2) { int v = take(&b, 7); if (v < 0 || v > 99) return -1; PUT('0' + v / 10); PUT('0' + v % 10); }
            else if (cnt == 1) { int v = take(&b, 4); if (v < 0 || v > 9) return -1; PUT('0' + v); }
        } else if (mode == 2) {
            int cnt = take(&b, (int[]){9, 11, 13}[sz]);
            if (cnt < 0) return -1;
            for (; cnt >= 2; cnt -= 2) { int v = take(&b, 11); if (v < 0 || v >= 45 * 45) return -1; PUT(AN[v / 45]); PUT(AN[v % 45]); }
            if (cnt == 1) { int v = take(&b, 6); if (v < 0 || v >= 45) return -1; PUT(AN[v]); }
        } else if (mode == 4) {
            int cnt = take(&b, sz ? 16 : 8);
            if (cnt < 0) return -1;
            for (int i = 0; i < cnt; i++) { int v = take(&b, 8); if (v < 0) return -1; PUT(v); }
        } else return -1;   /* kanji / structured append: not needed for otpauth */
    }
    out[o] = 0;
#undef PUT
    return o ? (int)o : -1;
}

static int decode_grid(grid_t *g, char *out, size_t outn) {
    int n = g->n, ver = (n - 17) / 4, ecc, mask;
    if (read_format(g, &ecc, &mask)) return -1;
    function_patterns(g, ver);
    unsigned char raw[3706]; size_t nb = 0; int bit = 0; unsigned char cur = 0;
    int dir = -1, y = n - 1;
    for (int x = n - 1; x > 0; x -= 2) {
        if (x == 6) x--;
        for (;;) {
            for (int k = 0; k < 2; k++) {
                int c = x - k;
                if (g->fn[y][c]) continue;
                cur = (unsigned char)((cur << 1) | (g->m[y][c] ^ mask_bit(mask, y, c)));
                if (++bit == 8) { if (nb < sizeof raw) raw[nb++] = cur; bit = 0; cur = 0; }
            }
            y += dir;
            if (y < 0 || y >= n) { dir = -dir; y += dir; break; }
        }
    }
    const unsigned char *rs = QR_RS[ver - 1][ecc ^ 1];   /* format L=1,M=0,Q=3,H=2 -> table L,M,Q,H */
    int nblk = rs[0] + rs[3], total = 0, maxd = rs[5] > rs[2] ? rs[5] : rs[2];
    if (nblk > 81) return -1;
    unsigned char blk[81][153]; int bn[81], bd[81];
    for (int i = 0; i < nblk; i++) { bn[i] = i < rs[0] ? rs[1] : rs[4]; bd[i] = i < rs[0] ? rs[2] : rs[5]; total += bn[i]; }
    if ((size_t)total > nb) return -1;
    size_t p = 0;
    for (int i = 0; i < maxd; i++) for (int k = 0; k < nblk; k++) if (i < bd[k]) blk[k][i] = raw[p++];
    int maxe = 0; for (int k = 0; k < nblk; k++) if (bn[k] - bd[k] > maxe) maxe = bn[k] - bd[k];
    for (int i = 0; i < maxe; i++) for (int k = 0; k < nblk; k++) if (i < bn[k] - bd[k]) blk[k][bd[k] + i] = raw[p++];
    unsigned char data[3706]; size_t dn = 0;
    gf_init();
    for (int k = 0; k < nblk; k++) {
        if (rs_correct(blk[k], bn[k], bn[k] - bd[k])) return -1;
        memcpy(data + dn, blk[k], (size_t)bd[k]); dn += (size_t)bd[k];
    }
    return parse_data(data, dn, ver, out, outn);
}

/* ---- pixels -> grid ---- */
static int px(const unsigned char *bits, int w, int x, int y) {
    size_t i = (size_t)y * (size_t)w + (size_t)x;
    return (bits[i / 8] >> (7 - i % 8)) & 1;
}
int qr_decode(const unsigned char *bits, int w, int h, char *out, size_t outn) {
    if (w < 21 || h < 21) return -1;
    int top = -1, bot = -1, left = w, right = -1;
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) if (px(bits, w, x, y)) {
        if (top < 0) top = y;
        bot = y; if (x < left) left = x; if (x > right) right = x;
    }
    if (top < 0) return -1;
    double bw = right - left + 1, bh = bot - top + 1;
    /* module size from the top-left finder's 7-module dark run, rescanned through its middle */
    int y0 = top, run = 0;
    for (int pass = 0; pass < 2; pass++) {
        run = 0;
        for (;;) {   /* tolerate 1-2 px seams (adjacent squares drawn separately and antialiased) */
            while (left + run < w && px(bits, w, left + run, y0)) run++;
            int g = 0;   /* a real separator is one module after seven (8g > run); a seam is far thinner */
            while (left + run + g < w && !px(bits, w, left + run + g, y0) && g < 3) g++;
            if (g && g < 3 && 8 * g <= run && left + run + g < w && px(bits, w, left + run + g, y0)) run += g;
            else break;
        }
        if (run < 7) return -1;
        y0 = top + (int)(run / 14.0);
    }
    static grid_t g;
    double m0 = run / 7.0;
    int n0 = (int)(bw / m0 + 0.5);
    for (int d = 0; d <= 8; d++) for (int sgn = -1; sgn <= 1; sgn += 2) {
        int n = n0 + sgn * d;
        if (n < 21 || n > 177 || (n - 17) % 4) continue;
        double mw = bw / n, mh = bh / n;
        if (mw - mh > 0.25 * mw || mh - mw > 0.25 * mw) continue;
        g.n = n;
        for (int r = 0; r < n; r++) for (int c = 0; c < n; c++) {
            int votes = 0, tot = 0;
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int sx = left + (int)((c + 0.5 + dx * 0.2) * mw), sy = top + (int)((r + 0.5 + dy * 0.2) * mh);
                if (sx < 0 || sy < 0 || sx >= w || sy >= h) continue;
                votes += px(bits, w, sx, sy); tot++;
            }
            g.m[r][c] = (unsigned char)(2 * votes > tot);
        }
        int k = decode_grid(&g, out, outn);
        if (k > 0) return k;
        if (d == 0) break;
    }
    return -1;
}
