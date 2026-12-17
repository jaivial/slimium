/* TLS through the system libssl, loaded with dlopen(3) only when the first https/wss URL is
 * used. Nothing is linked at build time: the binary stays libc-only, and an engine that never
 * leaves http:// never maps libssl. Implementing TLS 1.3 + X.509 validation from scratch is out
 * of scope (and would be a security liability), see docs/NATIVE.md. */
#include "ne.h"
#include <dlfcn.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef void SSL_CTX; typedef void SSL; typedef void SSL_METHOD;
static struct {
    int tried, ok;
    void *ssl, *crypto;
    int (*init)(uint64_t, const void *);
    const SSL_METHOD *(*method)(void);
    SSL_CTX *(*ctx_new)(const SSL_METHOD *);
    int (*verify_paths)(SSL_CTX *);
    void (*set_verify)(SSL_CTX *, int, void *);
    long (*ctx_ctrl)(SSL_CTX *, int, long, void *);
    int (*alpn)(SSL_CTX *, const unsigned char *, unsigned);
    SSL *(*new_)(SSL_CTX *);
    int (*set_fd)(SSL *, int);
    long (*ctrl)(SSL *, int, long, void *);
    int (*set1_host)(SSL *, const char *);
    int (*connect)(SSL *);
    int (*read)(SSL *, void *, int);
    int (*write)(SSL *, const void *, int);
    int (*get_error)(const SSL *, int);
    int (*pending)(const SSL *);
    int (*shutdown)(SSL *);
    void (*free_)(SSL *);
    unsigned long (*err_get)(void);
    void (*err_str)(unsigned long, char *, size_t);
    long (*verify_result)(const SSL *);
    SSL_CTX *ctx;
} L;

struct ne_tls { SSL *s; short want; };
static char tls_err[256];
const char *tls_error(void) { return tls_err; }

#define SYM(lib, f, name) do { *(void **)&L.f = dlsym(lib, name); if (!L.f) { snprintf(tls_err, sizeof tls_err, "libssl: missing %s", name); return 0; } } while (0)

static int load(void) {
    if (L.tried) return L.ok;
    L.tried = 1;
    const char *env = getenv("SLIM_NATIVE_LIBSSL");
    const char *names[] = {env, "libssl.so.3", "libssl.so", "libssl.so.4", NULL};
    for (int i = 0; i < 4 && !L.ssl; i++) if (names[i]) L.ssl = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
    if (!L.ssl) { snprintf(tls_err, sizeof tls_err, "TLS unavailable: no libssl.so.3 (%s)", dlerror()); return 0; }
    SYM(L.ssl, init, "OPENSSL_init_ssl");
    SYM(L.ssl, method, "TLS_client_method");
    SYM(L.ssl, ctx_new, "SSL_CTX_new");
    SYM(L.ssl, verify_paths, "SSL_CTX_set_default_verify_paths");
    SYM(L.ssl, set_verify, "SSL_CTX_set_verify");
    SYM(L.ssl, ctx_ctrl, "SSL_CTX_ctrl");
    SYM(L.ssl, alpn, "SSL_CTX_set_alpn_protos");
    SYM(L.ssl, new_, "SSL_new");
    SYM(L.ssl, set_fd, "SSL_set_fd");
    SYM(L.ssl, ctrl, "SSL_ctrl");
    SYM(L.ssl, set1_host, "SSL_set1_host");
    SYM(L.ssl, connect, "SSL_connect");
    SYM(L.ssl, read, "SSL_read");
    SYM(L.ssl, write, "SSL_write");
    SYM(L.ssl, get_error, "SSL_get_error");
    SYM(L.ssl, pending, "SSL_pending");
    SYM(L.ssl, shutdown, "SSL_shutdown");
    SYM(L.ssl, free_, "SSL_free");
    SYM(L.ssl, verify_result, "SSL_get_verify_result");
    *(void **)&L.err_get = dlsym(L.ssl, "ERR_get_error");
    *(void **)&L.err_str = dlsym(L.ssl, "ERR_error_string_n");
    L.init(0, NULL);
    L.ctx = L.ctx_new(L.method());
    if (!L.ctx) { snprintf(tls_err, sizeof tls_err, "SSL_CTX_new failed"); return 0; }
    L.verify_paths(L.ctx);
    const char *nv = getenv("SLIM_NATIVE_INSECURE");
    L.set_verify(L.ctx, nv && *nv == '1' ? 0 : 1 /* SSL_VERIFY_PEER */, NULL);
    L.ctx_ctrl(L.ctx, 123 /* SSL_CTRL_SET_MIN_PROTO_VERSION */, 0x0303 /* TLS1.2 */, NULL);
    static const unsigned char h11[] = "\x08http/1.1";
    L.alpn(L.ctx, h11, 9);
    L.ok = 1;
    return 1;
}

int tls_available(void) { return load(); }

ne_tls *tls_new(int fd, const char *host) {
    if (!load()) return NULL;
    SSL *s = L.new_(L.ctx);
    if (!s) return NULL;
    L.set_fd(s, fd);
    L.ctrl(s, 55 /* SSL_CTRL_SET_TLSEXT_HOSTNAME */, 0 /* TLSEXT_NAMETYPE_host_name */, (void *)host);
    L.set1_host(s, host);
    ne_tls *t = xmalloc(sizeof *t);
    t->s = s; t->want = POLLOUT;
    return t;
}

static void grab_err(const char *what) {
    unsigned long e = L.err_get ? L.err_get() : 0;
    char b[200] = "";
    if (e && L.err_str) L.err_str(e, b, sizeof b);
    snprintf(tls_err, sizeof tls_err, "%s%s%s", what, *b ? ": " : "", b);
}

static int io_result(ne_tls *t, int r, const char *what) {
    int e = L.get_error(t->s, r);
    if (e == 2 /* WANT_READ */) { t->want = POLLIN; return -2; }
    if (e == 3 /* WANT_WRITE */) { t->want = POLLOUT; return -2; }
    if (e == 6 /* ZERO_RETURN */) return 0;
    grab_err(what);
    return -1;
}

int tls_handshake(ne_tls *t) {
    int r = L.connect(t->s);
    if (r == 1) { t->want = POLLIN; return 1; }
    int x = io_result(t, r, "TLS handshake");
    if (x == -1 && L.verify_result(t->s) != 0) snprintf(tls_err, sizeof tls_err, "net::ERR_CERT_INVALID (verify code %ld)", L.verify_result(t->s));
    return x == -2 ? 0 : -1;
}
long tls_read(ne_tls *t, void *b, size_t n) {
    int r = L.read(t->s, b, n > 1 << 30 ? 1 << 30 : (int)n);
    if (r > 0) return r;
    int x = io_result(t, r, "TLS read");
    if (x == -1 && L.get_error(t->s, r) == 5 /* SYSCALL */) return 0; /* unclean EOF */
    return x;
}
long tls_write(ne_tls *t, const void *b, size_t n) {
    int r = L.write(t->s, b, n > 1 << 30 ? 1 << 30 : (int)n);
    if (r > 0) return r;
    return io_result(t, r, "TLS write");
}
short tls_want(ne_tls *t) { return t->want; }
int tls_pending(ne_tls *t) { return L.pending(t->s); }
void tls_free(ne_tls *t) {
    if (!t) return;
    L.free_(t->s);
    free(t);
}
