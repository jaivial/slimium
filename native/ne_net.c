/* Network: URLs, cookie jar, HTTP/1.1 client (nonblocking, optional TLS, gzip via zlib if
 * present), WebSocket client. Everything runs on the main poll loop. */
#include "ne.h"
#include "../src/b64.h"
#include "../src/crypto.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

int ne_offline;
char **ne_blocked; int ne_nblocked;

/* ================= URL ================= */
static int default_port(const char *sch) {
    if (!strcmp(sch, "https") || !strcmp(sch, "wss")) return 443;
    if (!strcmp(sch, "http") || !strcmp(sch, "ws")) return 80;
    return 0;
}

int url_parse(const char *u, ne_url *o) {
    memset(o, 0, sizeof *o);
    const char *c = strstr(u, "://");
    if (!c || c - u >= (long)sizeof o->scheme) return -1;
    for (int i = 0; u + i < c; i++) o->scheme[i] = (char)tolower((unsigned char)u[i]);
    if (!default_port(o->scheme)) return -1;
    o->secure = !strcmp(o->scheme, "https") || !strcmp(o->scheme, "wss");
    const char *h = c + 3, *e = h + strcspn(h, "/?#");
    const char *at = memchr(h, '@', (size_t)(e - h));
    if (at) h = at + 1;
    const char *hp_end = e, *pc = NULL;
    if (*h == '[') {
        const char *rb = memchr(h, ']', (size_t)(e - h));
        if (!rb) return -1;
        o->host = xstrndup(h + 1, (size_t)(rb - h - 1));
        if (rb[1] == ':') pc = rb + 2;
    } else {
        const char *colon = memchr(h, ':', (size_t)(e - h));
        if (colon) { pc = colon + 1; hp_end = colon; }
        o->host = xstrndup(h, (size_t)(hp_end - h));
        for (char *q = o->host; *q; q++) *q = (char)tolower((unsigned char)*q);
    }
    o->port = default_port(o->scheme);
    if (pc && pc < e && isdigit((unsigned char)*pc)) o->port = atoi(pc);
    if (!*o->host) { free(o->host); o->host = NULL; return -1; }
    size_t pl = strcspn(e, "#");
    if (!pl || *e != '/') {
        o->path = xmalloc(pl + 2);
        o->path[0] = '/';
        memcpy(o->path + 1, e, pl);
        o->path[pl + 1] = 0;
    } else o->path = xstrndup(e, pl);
    return 0;
}
void url_free(ne_url *u) { free(u->host); free(u->path); u->host = u->path = NULL; }

char *url_origin(const char *u) {
    ne_url x;
    if (url_parse(u, &x)) {
        const char *c = strstr(u, "://");
        return c ? xstrndup(u, (size_t)(c - u) + 3 + strcspn(c + 3, "/?#")) : xstrdup("null");
    }
    sbuf b = {0};
    const char *sch = !strcmp(x.scheme, "wss") ? "https" : !strcmp(x.scheme, "ws") ? "http" : x.scheme;
    sb_printf(&b, "%s://%s%s%s", sch, strchr(x.host, ':') ? "[" : "", x.host, strchr(x.host, ':') ? "]" : "");
    if (x.port != default_port(x.scheme)) sb_printf(&b, ":%d", x.port);
    url_free(&x);
    return b.p;
}

static void remove_dots(sbuf *out, const char *path, size_t n) {
    /* path segments with . and .. resolved; keeps trailing slash */
    char **seg = xmalloc(sizeof *seg * (n + 2));
    size_t *sl = xmalloc(sizeof *sl * (n + 2));
    int ns = 0;
    size_t i = 0;
    if (n && path[0] == '/') i = 1;
    int trail = 0;
    while (i <= n) {
        size_t j = i;
        while (j < n && path[j] != '/') j++;
        size_t len = j - i;
        trail = 0;
        if (len == 1 && path[i] == '.') trail = 1;
        else if (len == 2 && path[i] == '.' && path[i + 1] == '.') { if (ns) ns--; trail = 1; }
        else { seg[ns] = (char *)path + i; sl[ns] = len; ns++; }
        if (j >= n) break;
        i = j + 1;
    }
    for (int k = 0; k < ns; k++) { sb_putc(out, '/'); sb_add(out, seg[k], sl[k]); }
    if (trail || !ns) sb_putc(out, '/');
    free(seg); free(sl);
}

char *url_resolve(const char *base, const char *rel) {
    while (*rel == ' ' || *rel == '\t' || *rel == '\n') rel++;
    /* absolute (scheme:) */
    const char *p = rel;
    while (isalnum((unsigned char)*p) || *p == '+' || *p == '-' || *p == '.') p++;
    if (*p == ':' && p > rel) return xstrdup(rel);
    if (!base || !*base) return xstrdup(rel);
    const char *bs = strstr(base, "://");
    if (!bs) {
        /* about:, data: bases: only absolute or fragment */
        if (*rel == '#') { sbuf b = {0}; sb_add(&b, base, strcspn(base, "#")); sb_puts(&b, rel); return b.p; }
        return xstrdup(rel);
    }
    size_t sch_len = (size_t)(bs - base);
    const char *auth = bs + 3;
    size_t auth_len = strcspn(auth, "/?#");
    const char *bpath = auth + auth_len;
    size_t bpath_len = strcspn(bpath, "?#");
    size_t bpq_len = strcspn(bpath, "#");
    sbuf b = {0};
    if (rel[0] == '/' && rel[1] == '/') { sb_add(&b, base, sch_len + 1); sb_puts(&b, rel); return b.p; }
    sb_add(&b, base, sch_len + 3 + auth_len);
    if (!*rel) { sb_add(&b, bpath, bpq_len); return b.p; }
    if (*rel == '#') { sb_add(&b, bpath, bpq_len); sb_puts(&b, rel); return b.p; }
    if (*rel == '?') { if (!bpath_len) sb_putc(&b, '/'); sb_add(&b, bpath, bpath_len); sb_puts(&b, rel); return b.p; }
    size_t rp = strcspn(rel, "?#");
    sbuf merged = {0};
    if (*rel == '/') sb_add(&merged, rel, rp);
    else {
        const char *slash = NULL;
        for (size_t i = 0; i < bpath_len; i++) if (bpath[i] == '/') slash = bpath + i;
        if (slash) sb_add(&merged, bpath, (size_t)(slash - bpath) + 1); else sb_putc(&merged, '/');
        sb_add(&merged, rel, rp);
    }
    remove_dots(&b, merged.p, merged.n);
    sb_free(&merged);
    sb_puts(&b, rel + rp);
    return b.p;
}

/* ================= cookies ================= */
typedef struct { char *name, *value, *domain, *path, *samesite; double expires; int secure, httponly, hostonly; } cookie_t;
struct ne_jar { cookie_t *c; int n, cap; char *file; };

static void ck_free(cookie_t *c) { free(c->name); free(c->value); free(c->domain); free(c->path); free(c->samesite); }

static double now_s(void) { struct timespec ts; clock_gettime(CLOCK_REALTIME, &ts); return (double)ts.tv_sec + ts.tv_nsec / 1e9; }

static void jar_put(ne_jar *j, cookie_t *nc) {
    for (int i = 0; i < j->n; i++) {
        cookie_t *c = &j->c[i];
        if (!strcmp(c->name, nc->name) && !strcmp(c->domain, nc->domain) && !strcmp(c->path, nc->path)) {
            ck_free(c);
            if (nc->expires >= 0 && nc->expires < now_s()) { j->c[i] = j->c[--j->n]; ck_free(nc); return; }
            *c = *nc;
            return;
        }
    }
    if (nc->expires >= 0 && nc->expires < now_s()) { ck_free(nc); return; }
    if (j->n == j->cap) { j->cap = j->cap ? j->cap * 2 : 32; j->c = xrealloc(j->c, sizeof *j->c * (size_t)j->cap); }
    j->c[j->n++] = *nc;
}

ne_jar *jar_new(const char *file) {
    ne_jar *j = calloc(1, sizeof *j);
    if (!file) return j;
    j->file = xstrdup(file);
    char *d; size_t n;
    if (read_file(file, &d, &n, 8u << 20)) return j;
    for (char *l = d; l && *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        char *f[9]; int k = 0;
        for (char *s = l; k < 9;) { f[k++] = s; char *t = strchr(s, '\t'); if (!t) break; *t = 0; s = t + 1; }
        if (k == 9) {
            cookie_t c = {xstrdup(f[0]), xstrdup(f[1]), xstrdup(f[2]), xstrdup(f[3]), xstrdup(f[4]), atof(f[5]), atoi(f[6]), atoi(f[7]), atoi(f[8])};
            jar_put(j, &c);
        }
        l = nl ? nl + 1 : NULL;
    }
    free(d);
    return j;
}
void jar_save(ne_jar *j) {
    if (!j || !j->file) return;
    sbuf b = {0};
    for (int i = 0; i < j->n; i++) {
        cookie_t *c = &j->c[i];
        if (c->expires < 0) continue;   /* session cookies die with the engine, like a browser */
        sb_printf(&b, "%s\t%s\t%s\t%s\t%s\t%.0f\t%d\t%d\t%d\n", c->name, c->value, c->domain, c->path, c->samesite ? c->samesite : "",
                  c->expires, c->secure, c->httponly, c->hostonly);
    }
    write_file(j->file, b.p ? b.p : "", b.n, 1);
    sb_free(&b);
}
void jar_free(ne_jar *j) {
    if (!j) return;
    for (int i = 0; i < j->n; i++) ck_free(&j->c[i]);
    free(j->c); free(j->file); free(j);
}
void jar_clear(ne_jar *j) {
    for (int i = 0; i < j->n; i++) ck_free(&j->c[i]);
    j->n = 0;
    jar_save(j);
}

static int domain_match(const char *host, const cookie_t *c) {
    if (!strcasecmp(host, c->domain)) return 1;
    if (c->hostonly) return 0;
    size_t hl = strlen(host), dl = strlen(c->domain);
    return hl > dl && host[hl - dl - 1] == '.' && !strcasecmp(host + hl - dl, c->domain);
}
static int path_match(const char *rp, const char *cp) {
    size_t cl = strlen(cp);
    if (strncmp(rp, cp, cl)) return 0;
    return cp[cl - 1] == '/' || rp[cl] == 0 || rp[cl] == '/' || rp[cl] == '?';
}

static double parse_date(const char *s) {
    struct tm tm;
    const char *fmts[] = {"%a, %d %b %Y %H:%M:%S", "%a, %d-%b-%Y %H:%M:%S", "%a, %d-%b-%y %H:%M:%S", "%a %b %d %H:%M:%S %Y", NULL};
    for (int i = 0; fmts[i]; i++) {
        memset(&tm, 0, sizeof tm);
        if (strptime(s, fmts[i], &tm)) {
            if (tm.tm_year < 70) tm.tm_year += 100;
            return (double)timegm(&tm);
        }
    }
    return -1;
}

void jar_set(ne_jar *j, const char *url, const char *sc, int from_http) {
    ne_url u;
    int have = url_parse(url, &u) == 0;
    const char *host = have ? u.host : "localhost";
    const char *eq = strchr(sc, '='), *semi = strchr(sc, ';');
    if (semi && eq && eq > semi) eq = NULL;
    size_t nlen = eq ? (size_t)(eq - sc) : 0;
    const char *v = eq ? eq + 1 : sc;
    size_t vlen = semi ? (size_t)(semi - v) : strlen(v);
    while (nlen && isspace((unsigned char)sc[nlen - 1])) nlen--;
    while (*sc == ' ') { sc++; if (nlen) nlen--; }
    while (vlen && isspace((unsigned char)*v)) { v++; vlen--; }
    while (vlen && isspace((unsigned char)v[vlen - 1])) vlen--;
    cookie_t c = {xstrndup(sc, nlen), xstrndup(v, vlen), NULL, NULL, NULL, -1, 0, 0, 1};
    char *dom = NULL, *path = NULL;
    double maxage = -2;
    for (const char *a = semi; a && *a;) {
        a++;
        const char *e = strchr(a, ';');
        size_t al = e ? (size_t)(e - a) : strlen(a);
        while (al && *a == ' ') { a++; al--; }
        const char *aeq = memchr(a, '=', al);
        size_t kl = aeq ? (size_t)(aeq - a) : al;
        char *val = aeq ? xstrndup(aeq + 1, al - kl - 1) : xstrdup("");
        while (kl && a[kl - 1] == ' ') kl--;
        if (kl == 7 && !strncasecmp(a, "expires", 7)) { double t = parse_date(val); if (t >= 0) c.expires = t; }
        else if (kl == 7 && !strncasecmp(a, "max-age", 7)) maxage = atof(val);
        else if (kl == 6 && !strncasecmp(a, "domain", 6)) { free(dom); dom = xstrdup(val[0] == '.' ? val + 1 : val); }
        else if (kl == 4 && !strncasecmp(a, "path", 4)) { free(path); path = xstrdup(val); }
        else if (kl == 6 && !strncasecmp(a, "secure", 6)) c.secure = 1;
        else if (kl == 8 && !strncasecmp(a, "httponly", 8)) c.httponly = 1;
        else if (kl == 8 && !strncasecmp(a, "samesite", 8)) { free(c.samesite); c.samesite = xstrdup(val); }
        free(val);
        a = e;
    }
    if (maxage > -2) c.expires = maxage <= 0 ? 0.5 : now_s() + maxage;
    if (c.httponly && !from_http) { free(dom); free(path); ck_free(&c); if (have) url_free(&u); return; }
    if (dom && *dom) {
        for (char *q = dom; *q; q++) *q = (char)tolower((unsigned char)*q);
        cookie_t probe = {0}; probe.domain = dom; probe.hostonly = 0;
        if (!domain_match(host, &probe)) { free(dom); free(path); ck_free(&c); if (have) url_free(&u); return; }
        c.domain = dom; c.hostonly = 0;
    } else { free(dom); c.domain = xstrdup(host); }
    if (!path || path[0] != '/') {
        free(path);
        const char *rp = have ? u.path : "/";
        size_t l = strcspn(rp, "?");
        const char *ls = NULL;
        for (size_t i = 0; i < l; i++) if (rp[i] == '/') ls = rp + i;
        path = ls && ls > rp ? xstrndup(rp, (size_t)(ls - rp)) : xstrdup("/");
    }
    c.path = path;
    if (!*c.name && !*c.value) { ck_free(&c); if (have) url_free(&u); return; }
    jar_put(j, &c);
    if (have) url_free(&u);
    jar_save(j);
}

char *jar_header(ne_jar *j, const char *url, int for_http) {
    sbuf b = {0};
    sb_puts(&b, "");
    ne_url u;
    if (!j || url_parse(url, &u)) return b.p;
    double now = now_s();
    for (int i = 0; i < j->n; i++) {
        cookie_t *c = &j->c[i];
        if (c->expires >= 0 && c->expires < now) continue;
        if (!domain_match(u.host, c) || !path_match(u.path, c->path)) continue;
        if (c->secure && !u.secure && strcmp(u.host, "localhost") && strcmp(u.host, "127.0.0.1")) continue;
        if (c->httponly && !for_http) continue;
        if (b.n) sb_puts(&b, "; ");
        if (*c->name) { sb_puts(&b, c->name); sb_putc(&b, '='); }
        sb_puts(&b, c->value);
    }
    url_free(&u);
    return b.p;
}

static void ck_json(sbuf *b, cookie_t *c) {
    sb_puts(b, "{\"name\":"); sb_jstrz(b, c->name);
    sb_puts(b, ",\"value\":"); sb_jstrz(b, c->value);
    sb_puts(b, ",\"domain\":");
    if (c->hostonly) sb_jstrz(b, c->domain); else { char *d = xmalloc(strlen(c->domain) + 2); d[0] = '.'; strcpy(d + 1, c->domain); sb_jstrz(b, d); free(d); }
    sb_puts(b, ",\"path\":"); sb_jstrz(b, c->path);
    sb_printf(b, ",\"expires\":%.0f,\"size\":%zu,\"httpOnly\":%s,\"secure\":%s,\"session\":%s",
              c->expires < 0 ? -1.0 : c->expires, strlen(c->name) + strlen(c->value), c->httponly ? "true" : "false",
              c->secure ? "true" : "false", c->expires < 0 ? "true" : "false");
    if (c->samesite && *c->samesite) {
        char s[16]; snprintf(s, sizeof s, "%s", c->samesite);
        s[0] = (char)toupper((unsigned char)s[0]);
        for (char *q = s + 1; *q; q++) *q = (char)tolower((unsigned char)*q);
        sb_puts(b, ",\"sameSite\":"); sb_jstrz(b, s);
    }
    sb_puts(b, ",\"priority\":\"Medium\",\"sameParty\":false,\"sourceScheme\":\"NonSecure\",\"sourcePort\":-1}");
}

void jar_json(ne_jar *j, const char *url, sbuf *out) {
    ne_url u; int have = url && url_parse(url, &u) == 0;
    double now = now_s();
    sb_putc(out, '[');
    int first = 1;
    for (int i = 0; i < j->n; i++) {
        cookie_t *c = &j->c[i];
        if (c->expires >= 0 && c->expires < now) continue;
        if (have && (!domain_match(u.host, c) || !path_match(u.path, c->path))) continue;
        if (!first) sb_putc(out, ',');
        first = 0;
        ck_json(out, c);
    }
    sb_putc(out, ']');
    if (have) url_free(&u);
}

int jar_set_cdp(ne_jar *j, const char *name, const char *value, const char *domain, const char *path,
                double expires, int secure, int httponly, const char *samesite, const char *url) {
    cookie_t c = {xstrdup(name), xstrdup(value ? value : ""), NULL, NULL, samesite ? xstrdup(samesite) : NULL,
                  expires > 0 ? expires : -1, secure, httponly, 1};
    if (domain && *domain) {
        c.hostonly = domain[0] != '.';
        c.domain = xstrdup(domain[0] == '.' ? domain + 1 : domain);
    } else if (url) {
        ne_url u;
        if (url_parse(url, &u)) { ck_free(&c); return -1; }
        c.domain = xstrdup(u.host);
        if (u.secure && !secure) c.secure = 0;
        url_free(&u);
    } else { ck_free(&c); return -1; }
    c.path = xstrdup(path && *path ? path : "/");
    jar_put(j, &c);
    jar_save(j);
    return 0;
}

void jar_delete(ne_jar *j, const char *name, const char *domain, const char *path, const char *url) {
    ne_url u; int have = url && url_parse(url, &u) == 0;
    for (int i = 0; i < j->n;) {
        cookie_t *c = &j->c[i];
        int m = !strcmp(c->name, name);
        if (m && domain && *domain) m = !strcasecmp(c->domain, domain[0] == '.' ? domain + 1 : domain);
        if (m && path && *path) m = !strcmp(c->path, path);
        if (m && have) m = domain_match(u.host, c);
        if (m) { ck_free(c); j->c[i] = j->c[--j->n]; } else i++;
    }
    if (have) url_free(&u);
    jar_save(j);
}

/* ================= zlib (optional, dlopen) ================= */
typedef struct {
    const unsigned char *next_in; unsigned avail_in; unsigned long total_in;
    unsigned char *next_out; unsigned avail_out; unsigned long total_out;
    const char *msg; void *state; void *zalloc, *zfree, *opaque;
    int data_type; unsigned long adler, reserved;
} z_stream_t;
static struct { int tried, ok; int (*init2)(z_stream_t *, int, const char *, int); int (*inflate)(z_stream_t *, int); int (*end)(z_stream_t *); const char *(*ver)(void); } Z;
static int zlib_ok(void) {
    if (Z.tried) return Z.ok;
    Z.tried = 1;
    void *h = dlopen("libz.so.1", RTLD_NOW | RTLD_LOCAL);
    if (!h) return 0;
    *(void **)&Z.init2 = dlsym(h, "inflateInit2_");
    *(void **)&Z.inflate = dlsym(h, "inflate");
    *(void **)&Z.end = dlsym(h, "inflateEnd");
    *(void **)&Z.ver = dlsym(h, "zlibVersion");
    Z.ok = Z.init2 && Z.inflate && Z.end && Z.ver;
    return Z.ok;
}
static int inflate_all(const char *in, size_t n, int gzip, char **out, size_t *on) {
    if (!zlib_ok()) return -1;
    z_stream_t z; memset(&z, 0, sizeof z);
    if (Z.init2(&z, gzip ? 47 : 15, Z.ver(), (int)sizeof z) != 0) return -1;
    sbuf b = {0};
    z.next_in = (const unsigned char *)in; z.avail_in = (unsigned)n;
    int r;
    do {
        sb_reserve(&b, 65536);
        z.next_out = (unsigned char *)b.p + b.n; z.avail_out = (unsigned)(b.cap - b.n - 1);
        r = Z.inflate(&z, 0);
        b.n = (size_t)((char *)z.next_out - b.p);
        if (r == -3 && !gzip && b.n == 0) { /* raw deflate */
            Z.end(&z); memset(&z, 0, sizeof z);
            if (Z.init2(&z, -15, Z.ver(), (int)sizeof z) != 0) break;
            z.next_in = (const unsigned char *)in; z.avail_in = (unsigned)n;
            r = 0; continue;
        }
    } while (r == 0 && (z.avail_in || !z.avail_out));
    Z.end(&z);
    if (r != 1 && r != 0) { sb_free(&b); return -1; }
    if (!b.p) sb_puts(&b, "");
    b.p[b.n] = 0;
    *out = b.p; *on = b.n;
    return 0;
}

/* ================= sockets ================= */
static int tcp_connect(const char *host, int port, char *ipout, size_t ipcap) {
    struct addrinfo hints = {0}, *res = NULL, *pick = NULL;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_family = AF_UNSPEC;
    char ps[16]; snprintf(ps, sizeof ps, "%d", port);
    if (getaddrinfo(host, ps, &hints, &res) || !res) return -2;
    for (struct addrinfo *a = res; a; a = a->ai_next) if (a->ai_family == AF_INET) { pick = a; break; }
    if (!pick) pick = res;
    int fd = socket(pick->ai_family, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) { freeaddrinfo(res); return -1; }
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
    if (ipout) {
        void *ad = pick->ai_family == AF_INET ? (void *)&((struct sockaddr_in *)pick->ai_addr)->sin_addr : (void *)&((struct sockaddr_in6 *)pick->ai_addr)->sin6_addr;
        inet_ntop(pick->ai_family, ad, ipout, (socklen_t)ipcap);
    }
    int r = connect(fd, pick->ai_addr, pick->ai_addrlen);
    freeaddrinfo(res);
    if (r < 0 && errno != EINPROGRESS) { close(fd); return -1; }
    return fd;
}

static int blocked_url(const char *url) {
    for (int i = 0; i < ne_nblocked; i++) {
        /* glob with '*' */
        const char *p = ne_blocked[i], *s = url, *star = NULL, *ss = NULL;
        while (*s) {
            if (*p == '*') { star = p++; ss = s; }
            else if (*p == *s) { p++; s++; }
            else if (star) { p = star + 1; s = ++ss; }
            else break;
        }
        while (*p == '*') p++;
        if (!*s && !*p) return 1;
    }
    return 0;
}

/* ================= HTTP client ================= */
enum { R_CONNECT, R_TLS, R_SEND, R_HEAD, R_BODY, R_DONE };
typedef struct hreq {
    long h;
    struct hreq *next;
    char *url, *method, *xheaders, *body, *referrer, *ua, *rtype;
    size_t body_len;
    int no_redirect, credentials, redirects;
    ne_jar *jar;
    void *owner;
    ne_fetch_cb cb; void *ud;
    int fd; ne_tls *tls; int state; int sync;
    sbuf out; size_t off;
    sbuf in;
    size_t head_len;
    int status; char *status_text; char *headers;
    long long clen; int chunked; size_t body_start;
    long timer;
    char reqid[24];
    char ip[64]; int port;
    double t0;
    int head_only;
} hreq;
static hreq *reqs;
static long next_req = 1;
static void req_io(void *ud, int fd, short re);
static void req_start(hreq *r);

static void req_free(hreq *r) {
    if (r->timer) loop_cancel(r->timer);
    if (r->fd >= 0) { if (!r->sync) loop_unwatch(r->fd); close(r->fd); }
    tls_free(r->tls);
    free(r->url); free(r->method); free(r->xheaders); free(r->body); free(r->referrer); free(r->ua); free(r->rtype);
    sb_free(&r->out); sb_free(&r->in);
    free(r->status_text); free(r->headers);
    free(r);
}
static void req_unlink(hreq *r) {
    for (hreq **pp = &reqs; *pp; pp = &(*pp)->next) if (*pp == r) { *pp = r->next; return; }
}

static void ev_json_headers(sbuf *b, const char *hdrs) {
    sb_putc(b, '{');
    int first = 1;
    for (const char *l = hdrs; l && *l;) {
        const char *nl = strchr(l, '\n'), *c = strchr(l, ':');
        size_t ll = nl ? (size_t)(nl - l) : strlen(l);
        if (c && c < l + ll) {
            if (!first) sb_putc(b, ',');
            first = 0;
            sb_jstr(b, l, (size_t)(c - l));
            const char *v = c + 1; while (*v == ' ') v++;
            size_t vl = (size_t)(l + ll - v);
            if (vl && v[vl - 1] == '\r') vl--;
            sb_putc(b, ':'); sb_jstr(b, v, vl);
        }
        l = nl ? nl + 1 : NULL;
    }
    sb_putc(b, '}');
}

static void finish(hreq *r, const char *err) {
    ne_resp R; memset(&R, 0, sizeof R);
    R.status = err ? 0 : r->status;
    R.status_text = r->status_text ? r->status_text : (char *)"";
    R.url = r->url;
    R.headers = r->headers ? r->headers : (char *)"";
    R.error = (char *)err;
    R.redirects = r->redirects;
    snprintf(R.remote_ip, sizeof R.remote_ip, "%s", r->ip);
    R.remote_port = r->port;
    char *decoded = NULL; size_t dlen = 0;
    if (!err) {
        R.body = r->in.p ? r->in.p + r->body_start : (char *)"";
        R.body_len = r->in.n > r->body_start ? r->in.n - r->body_start : 0;
        size_t el; const char *ce = hdr_get(R.headers, "content-encoding", &el);
        if (ce && R.body_len && ((el >= 4 && !strncasecmp(ce, "gzip", 4)) || (el >= 7 && !strncasecmp(ce, "deflate", 7)))) {
            if (inflate_all(R.body, R.body_len, ce[0] == 'g' || ce[0] == 'G', &decoded, &dlen) == 0) { R.body = decoded; R.body_len = dlen; }
        }
        size_t ml; const char *ct = hdr_get(R.headers, "content-type", &ml);
        R.mime = ct ? xstrndup(ct, strcspn(ct, ";\r\n") < ml ? strcspn(ct, ";\r\n") : ml) : xstrdup("");
        for (char *q = R.mime; *q; q++) *q = (char)tolower((unsigned char)*q);
    }
    if (r->owner && !r->sync) {
        sbuf b = {0};
        double ts = ne_now_hr() / 1000.0;
        if (err) {
            sb_printf(&b, "{\"requestId\":\"%s\",\"timestamp\":%.6f,\"type\":\"%s\",\"errorText\":", r->reqid, ts, r->rtype ? r->rtype : "Other");
            sb_jstrz(&b, err); sb_puts(&b, ",\"canceled\":false}");
            net_event(r->owner, "Network.loadingFailed", b.p);
        } else {
            sb_printf(&b, "{\"requestId\":\"%s\",\"loaderId\":\"\",\"timestamp\":%.6f,\"type\":\"%s\",\"response\":{\"url\":", r->reqid, ts, r->rtype ? r->rtype : "Other");
            sb_jstrz(&b, r->url);
            sb_printf(&b, ",\"status\":%d,\"statusText\":", r->status);
            sb_jstrz(&b, R.status_text);
            sb_puts(&b, ",\"headers\":"); ev_json_headers(&b, R.headers);
            sb_puts(&b, ",\"mimeType\":"); sb_jstrz(&b, R.mime);
            sb_puts(&b, ",\"remoteIPAddress\":"); sb_jstrz(&b, r->ip);
            sb_printf(&b, ",\"remotePort\":%d,\"encodedDataLength\":%zu,\"protocol\":\"http/1.1\",\"connectionReused\":false,\"connectionId\":0,\"fromDiskCache\":false,\"fromServiceWorker\":false,\"securityState\":\"%s\"}}",
                      r->port, r->in.n, r->tls ? "secure" : "neutral");
            net_event(r->owner, "Network.responseReceived", b.p);
            sb_reset(&b);
            sb_printf(&b, "{\"requestId\":\"%s\",\"timestamp\":%.6f,\"encodedDataLength\":%zu}", r->reqid, ne_now_hr() / 1000.0, r->in.n);
            net_event(r->owner, "Network.loadingFinished", b.p);
        }
        sb_free(&b);
    }
    if (r->cb) r->cb(r->ud, r->h, &R);
    free(R.mime);
    free(decoded);
}

static void req_done(hreq *r, const char *err) {
    if (r->sync) { r->state = R_DONE; if (err && !r->status_text) r->status_text = xstrdup(err); if (err) r->status = -1; return; }
    req_unlink(r);
    finish(r, err);
    req_free(r);
}

static void req_timeout(void *ud, long id) {
    (void)id;
    hreq *r = ud;
    r->timer = 0;
    req_done(r, "net::ERR_TIMED_OUT");
}

static void req_watch(hreq *r, short ev) { if (!r->sync) loop_watch(r->fd, ev, req_io, r); }

static void req_build(hreq *r) {
    ne_url u; url_parse(r->url, &u);
    sb_reset(&r->out); r->off = 0;
    sb_printf(&r->out, "%s %s HTTP/1.1\r\nHost: %s", r->method, u.path, u.host);
    if (u.port != (u.secure ? 443 : 80)) sb_printf(&r->out, ":%d", u.port);
    sb_printf(&r->out, "\r\nConnection: close\r\nUser-Agent: %s\r\n", r->ua ? r->ua : NE_DEFAULT_UA);
    int has_accept = r->xheaders && (strncasecmp(r->xheaders, "accept:", 7) == 0 || strcasestr(r->xheaders, "\naccept:"));
    int doc = r->rtype && !strcmp(r->rtype, "Document");
    if (!has_accept) sb_puts(&r->out, doc ? "Accept: text/html,application/xhtml+xml,application/xml;q=0.9,*/*;q=0.8\r\n" : "Accept: */*\r\n");
    if (!r->xheaders || !strcasestr(r->xheaders, "accept-language:")) sb_puts(&r->out, "Accept-Language: en-US,en;q=0.9\r\n");
    sb_puts(&r->out, zlib_ok() ? "Accept-Encoding: gzip, deflate\r\n" : "Accept-Encoding: identity\r\n");
    if (doc) sb_puts(&r->out, "Upgrade-Insecure-Requests: 1\r\nSec-Fetch-Dest: document\r\nSec-Fetch-Mode: navigate\r\nSec-Fetch-User: ?1\r\n");
    else if (r->rtype && !strcmp(r->rtype, "Script")) sb_puts(&r->out, "Sec-Fetch-Dest: script\r\nSec-Fetch-Mode: no-cors\r\n");
    else sb_puts(&r->out, "Sec-Fetch-Dest: empty\r\nSec-Fetch-Mode: cors\r\n");
    if (r->referrer && *r->referrer && strncmp(r->referrer, "about:", 6)) {
        char *ro = url_origin(r->referrer), *uo = url_origin(r->url);
        sb_printf(&r->out, "Sec-Fetch-Site: %s\r\n", !strcmp(ro, uo) ? "same-origin" : "cross-site");
        if (!doc && strcmp(r->method, "GET") && strcmp(r->method, "HEAD")) sb_printf(&r->out, "Origin: %s\r\n", ro);
        else if (!doc && strcmp(ro, uo) && strcmp(r->rtype ? r->rtype : "", "Script")) sb_printf(&r->out, "Origin: %s\r\n", ro);
        sb_printf(&r->out, "Referer: %s\r\n", r->referrer);
        free(ro); free(uo);
    } else sb_puts(&r->out, "Sec-Fetch-Site: none\r\n");
    if (r->credentials && r->jar) {
        char *ck = jar_header(r->jar, r->url, 1);
        if (*ck) sb_printf(&r->out, "Cookie: %s\r\n", ck);
        free(ck);
    }
    if (r->xheaders) sb_puts(&r->out, r->xheaders);
    if (r->body || (strcmp(r->method, "GET") && strcmp(r->method, "HEAD"))) sb_printf(&r->out, "Content-Length: %zu\r\n", r->body_len);
    sb_puts(&r->out, "\r\n");
    if (r->body_len) sb_add(&r->out, r->body, r->body_len);
    snprintf(r->ip, sizeof r->ip, "%s", "");
    r->port = u.port;
    url_free(&u);
}

static int utf8_ok(const unsigned char *u, size_t n) {
    for (size_t i = 0; i < n;) {
        unsigned c = u[i];
        int l = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        if (!l || i + (size_t)l > n) return 0;
        for (int k = 1; k < l; k++) if ((u[i + k] & 0xC0) != 0x80) return 0;
        i += (size_t)l;
    }
    return 1;
}
static void emit_will_send(hreq *r) {
    if (!r->owner || r->sync) return;
    sbuf b = {0};
    sb_printf(&b, "{\"requestId\":\"%s\",\"loaderId\":\"\",\"documentURL\":", r->reqid);
    sb_jstrz(&b, r->referrer ? r->referrer : r->url);
    sb_puts(&b, ",\"request\":{\"url\":"); sb_jstrz(&b, r->url);
    sb_puts(&b, ",\"method\":"); sb_jstrz(&b, r->method);
    sb_puts(&b, ",\"headers\":{}");
    if (r->body_len) {
        size_t pl = r->body_len < 65536 ? r->body_len : 65536;
        sb_puts(&b, ",\"hasPostData\":true");
        if (utf8_ok((const unsigned char *)r->body, pl)) { sb_puts(&b, ",\"postData\":"); sb_jstr(&b, r->body, pl); }
    }
    sb_printf(&b, ",\"initialPriority\":\"High\",\"referrerPolicy\":\"strict-origin-when-cross-origin\"},\"timestamp\":%.6f,\"wallTime\":%.3f,\"initiator\":{\"type\":\"other\"},\"redirectHasExtraInfo\":false,\"type\":\"%s\"}",
              ne_now_hr() / 1000.0, now_s(), r->rtype ? r->rtype : "Other");
    net_event(r->owner, "Network.requestWillBeSent", b.p);
    sb_free(&b);
}

static int local_url(hreq *r) {
    /* data:, file:, about: answered without a socket */
    const char *u = r->url;
    sbuf body = {0}; const char *mime = "text/plain";
    char mbuf[128];
    int status = 200;
    if (!strncmp(u, "data:", 5)) {
        const char *comma = strchr(u, ',');
        if (!comma) return -1;
        size_t ml = (size_t)(comma - u - 5);
        int b64 = ml >= 7 && !strncmp(comma - 7, ";base64", 7);
        snprintf(mbuf, sizeof mbuf, "%.*s", (int)(b64 ? ml - 7 : ml), u + 5);
        if (!*mbuf) snprintf(mbuf, sizeof mbuf, "text/plain;charset=US-ASCII");
        mime = mbuf;
        const char *d = comma + 1;
        size_t dl = strcspn(d, "#");
        /* percent-decode */
        char *pd = xmalloc(dl + 1); size_t pn = 0;
        for (size_t i = 0; i < dl; i++) {
            if (d[i] == '%' && i + 2 < dl + 1 && isxdigit((unsigned char)d[i + 1]) && isxdigit((unsigned char)d[i + 2])) {
                char hx[3] = {d[i + 1], d[i + 2], 0}; pd[pn++] = (char)strtol(hx, NULL, 16); i += 2;
            } else pd[pn++] = d[i];
        }
        if (b64) {
            unsigned char *o = xmalloc(pn + 4);
            long k = b64_decode(pd, pn, o);
            if (k < 0) k = 0;
            sb_add(&body, o, (size_t)k);
            free(o);
        } else sb_add(&body, pd, pn);
        free(pd);
    } else if (!strncmp(u, "file://", 7)) {
        char path[4096]; size_t pl = strcspn(u + 7, "?#");
        if (pl >= sizeof path) return -1;
        /* percent-decode path */
        size_t k = 0;
        for (size_t i = 0; i < pl && k + 1 < sizeof path; i++) {
            const char *s = u + 7 + i;
            if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) { char hx[3] = {s[1], s[2], 0}; path[k++] = (char)strtol(hx, NULL, 16); i += 2; }
            else path[k++] = *s;
        }
        path[k] = 0;
        char *d; size_t n;
        if (read_file(path, &d, &n, 256u << 20)) { status = 0; }
        else { sb_add(&body, d, n); free(d); }
        const char *e = strrchr(path, '.');
        mime = !e ? "text/plain" : !strcasecmp(e, ".html") || !strcasecmp(e, ".htm") ? "text/html" : !strcasecmp(e, ".js") || !strcasecmp(e, ".mjs") ? "text/javascript" :
               !strcasecmp(e, ".css") ? "text/css" : !strcasecmp(e, ".json") ? "application/json" : !strcasecmp(e, ".svg") ? "image/svg+xml" :
               !strcasecmp(e, ".png") ? "image/png" : "text/plain";
    } else if (!strncmp(u, "about:", 6)) {
        mime = "text/html";
    } else if (!strncmp(u, "blob:", 5)) {
        return -1;
    } else return 0;
    r->status = status;
    r->status_text = xstrdup(status ? "OK" : "");
    sbuf h = {0};
    sb_printf(&h, "Content-Type: %s\n", mime);
    r->headers = h.p ? h.p : xstrdup("");
    sb_free(&r->in);
    r->in = body;
    if (!r->in.p) sb_puts(&r->in, "");
    r->body_start = 0;
    return status ? 1 : -1;
}

static void local_deliver(void *ud, long id) {
    (void)id;
    hreq *r = ud;
    r->timer = 0;
    int k = local_url(r);
    req_done(r, k == 1 ? NULL : !strncmp(r->url, "file:", 5) ? "net::ERR_FILE_NOT_FOUND" : "net::ERR_INVALID_URL");
}

static void req_start(hreq *r) {
    if (r->fd >= 0) { if (!r->sync) loop_unwatch(r->fd); close(r->fd); r->fd = -1; }
    tls_free(r->tls); r->tls = NULL;
    sb_reset(&r->in); r->head_len = 0; r->body_start = 0; r->clen = -1; r->chunked = 0;
    free(r->status_text); r->status_text = NULL; free(r->headers); r->headers = NULL;
    snprintf(r->reqid, sizeof r->reqid, "%ld.%d", r->h, r->redirects);
    emit_will_send(r);
    if (ne_offline && strncmp(r->url, "data:", 5) && strncmp(r->url, "file:", 5)) { req_done(r, "net::ERR_INTERNET_DISCONNECTED"); return; }
    if (blocked_url(r->url)) { req_done(r, "net::ERR_BLOCKED_BY_CLIENT"); return; }
    if (!strncmp(r->url, "data:", 5) || !strncmp(r->url, "file:", 5) || !strncmp(r->url, "about:", 6) || !strncmp(r->url, "blob:", 5)) {
        if (r->sync) { int k = local_url(r); r->state = R_DONE; if (k != 1) r->status = -1; return; }
        r->timer = loop_timer(0, local_deliver, r, 0);
        return;
    }
    ne_url u;
    if (url_parse(r->url, &u)) { req_done(r, "net::ERR_INVALID_URL"); return; }
    if (u.secure && !tls_available()) { url_free(&u); req_done(r, "net::ERR_SSL_PROTOCOL_ERROR (no libssl)"); return; }
    req_build(r);
    r->fd = tcp_connect(u.host, u.port, r->ip, sizeof r->ip);
    if (r->fd < 0) { int e = r->fd; r->fd = -1; url_free(&u); req_done(r, e == -2 ? "net::ERR_NAME_NOT_RESOLVED" : "net::ERR_CONNECTION_REFUSED"); return; }
    if (u.secure) r->tls = tls_new(r->fd, u.host);
    url_free(&u);
    r->state = R_CONNECT;
    req_watch(r, POLLOUT);
}

/* parse the status line + headers once \r\n\r\n arrived; returns 1 when parsed */
static int parse_head(hreq *r) {
    char *e = r->in.p ? strstr(r->in.p, "\r\n\r\n") : NULL;
    if (!e) return 0;
    size_t hl = (size_t)(e - r->in.p) + 4;
    char *sp = strchr(r->in.p, ' ');
    r->status = sp ? atoi(sp + 1) : 0;
    char *st = sp ? strchr(sp + 1, ' ') : NULL, *eol = strstr(r->in.p, "\r\n");
    r->status_text = st && st < eol ? xstrndup(st + 1, (size_t)(eol - st - 1)) : xstrdup("");
    sbuf h = {0};
    for (char *l = eol + 2; l < e;) {
        char *n = strstr(l, "\r\n");
        sb_add(&h, l, (size_t)(n - l)); sb_putc(&h, '\n');
        l = n + 2;
    }
    r->headers = h.p ? h.p : xstrdup("");
    size_t vl; const char *v;
    r->clen = (v = hdr_get(r->headers, "content-length", &vl)) ? atoll(v) : -1;
    v = hdr_get(r->headers, "transfer-encoding", &vl);
    r->chunked = v && vl >= 7 && strcasestr(v, "chunked") && strcasestr(v, "chunked") < v + vl;
    r->head_len = hl;
    r->body_start = hl;
    if (r->status == 204 || r->status == 304 || (r->status >= 100 && r->status < 200) || !strcmp(r->method, "HEAD")) r->clen = 0;
    return 1;
}

/* streaming de-chunker state kept in the request: we only de-chunk once the full body arrived */
static int chunk_complete(hreq *r) {
    const char *b = r->in.p + r->head_len;
    size_t n = r->in.n - r->head_len, pos = 0;
    for (;;) {
        const char *crlf = NULL;
        for (size_t i = pos; i + 1 < n; i++) if (b[i] == '\r' && b[i + 1] == '\n') { crlf = b + i; break; }
        if (!crlf) return 0;
        long sz = strtol(b + pos, NULL, 16);
        size_t data = (size_t)(crlf - b) + 2;
        if (sz <= 0) return 1;
        if (data + (size_t)sz + 2 > n) return 0;
        pos = data + (size_t)sz + 2;
    }
}
static void chunk_flatten(hreq *r) {
    char *b = r->in.p + r->head_len;
    size_t n = r->in.n - r->head_len, pos = 0, wr = 0;
    for (;;) {
        char *crlf = NULL;
        for (size_t i = pos; i + 1 < n; i++) if (b[i] == '\r' && b[i + 1] == '\n') { crlf = b + i; break; }
        if (!crlf) break;
        long sz = strtol(b + pos, NULL, 16);
        size_t data = (size_t)(crlf - b) + 2;
        if (sz <= 0 || data + (size_t)sz > n) break;
        memmove(b + wr, b + data, (size_t)sz);
        wr += (size_t)sz;
        pos = data + (size_t)sz + 2;
    }
    r->in.n = r->head_len + wr;
    r->in.p[r->in.n] = 0;
}

static void body_complete(hreq *r) {
    if (r->chunked) chunk_flatten(r);
    /* cookies */
    if (r->credentials && r->jar) {
        for (const char *l = r->headers; l && *l;) {
            const char *nl = strchr(l, '\n');
            size_t ll = nl ? (size_t)(nl - l) : strlen(l);
            if (ll > 11 && !strncasecmp(l, "set-cookie:", 11)) {
                char *v = xstrndup(l + 11, ll - 11);
                char *s = v; while (*s == ' ') s++;
                size_t sl = strlen(s); if (sl && s[sl - 1] == '\r') s[sl - 1] = 0;
                jar_set(r->jar, r->url, s, 1);
                free(v);
            }
            l = nl ? nl + 1 : NULL;
        }
    }
    /* redirects */
    size_t ll; const char *loc = hdr_get(r->headers, "location", &ll);
    if (!r->no_redirect && loc && (r->status == 301 || r->status == 302 || r->status == 303 || r->status == 307 || r->status == 308)) {
        if (++r->redirects > 20) { req_done(r, "net::ERR_TOO_MANY_REDIRECTS"); return; }
        char *l = xstrndup(loc, ll);
        char *nu = url_resolve(r->url, l);
        free(l);
        if (r->owner && !r->sync) {
            sbuf b = {0};
            sb_printf(&b, "{\"requestId\":\"%s\",\"timestamp\":%.6f,\"encodedDataLength\":0}", r->reqid, ne_now_hr() / 1000.0);
            net_event(r->owner, "Network.loadingFinished", b.p);
            sb_free(&b);
        }
        free(r->referrer); r->referrer = r->referrer ? xstrdup(r->url) : NULL;
        free(r->url); r->url = nu;
        if (r->status == 303 || ((r->status == 301 || r->status == 302) && strcmp(r->method, "GET") && strcmp(r->method, "HEAD"))) {
            free(r->method); r->method = xstrdup("GET");
            free(r->body); r->body = NULL; r->body_len = 0;
        }
        req_start(r);
        return;
    }
    req_done(r, NULL);
}

static void req_io(void *ud, int fd, short re) {
    (void)fd;
    hreq *r = ud;
    if (r->state == R_CONNECT) {
        int err = 0; socklen_t el = sizeof err;
        getsockopt(r->fd, SOL_SOCKET, SO_ERROR, &err, &el);
        if (err || (re & (POLLERR | POLLHUP) && !(re & POLLOUT))) { req_done(r, "net::ERR_CONNECTION_REFUSED"); return; }
        r->state = r->tls ? R_TLS : R_SEND;
    }
    if (r->state == R_TLS) {
        int k = tls_handshake(r->tls);
        if (k < 0) { char e[300]; snprintf(e, sizeof e, "net::ERR_SSL_PROTOCOL_ERROR (%s)", tls_error()); req_done(r, e); return; }
        if (k == 0) { req_watch(r, tls_want(r->tls)); return; }
        r->state = R_SEND;
    }
    if (r->state == R_SEND) {
        while (r->off < r->out.n) {
            long w = r->tls ? tls_write(r->tls, r->out.p + r->off, r->out.n - r->off) : write(r->fd, r->out.p + r->off, r->out.n - r->off);
            if (w > 0) { r->off += (size_t)w; continue; }
            if (r->tls && w == -2) { req_watch(r, tls_want(r->tls)); return; }
            if (!r->tls && w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { req_watch(r, POLLOUT); return; }
            req_done(r, "net::ERR_CONNECTION_RESET");
            return;
        }
        sb_reset(&r->out);
        r->state = R_HEAD;
        req_watch(r, POLLIN);
    }
    if (r->state == R_HEAD || r->state == R_BODY) {
        for (;;) {
            sb_reserve(&r->in, 65536);
            long n = r->tls ? tls_read(r->tls, r->in.p + r->in.n, r->in.cap - r->in.n - 1) : read(r->fd, r->in.p + r->in.n, r->in.cap - r->in.n - 1);
            if (n > 0) {
                r->in.n += (size_t)n; r->in.p[r->in.n] = 0;
                if (r->state == R_HEAD && parse_head(r)) {
                    if (r->status >= 100 && r->status < 200 && r->status != 101) {
                        /* drop interim response */
                        memmove(r->in.p, r->in.p + r->head_len, r->in.n - r->head_len);
                        r->in.n -= r->head_len; r->in.p[r->in.n] = 0;
                        free(r->status_text); r->status_text = NULL; free(r->headers); r->headers = NULL;
                        continue;
                    }
                    r->state = R_BODY;
                }
                if (r->state == R_BODY) {
                    if (r->chunked ? chunk_complete(r) : (r->clen >= 0 && (long long)(r->in.n - r->head_len) >= r->clen)) {
                        if (!r->chunked && r->clen >= 0) { r->in.n = r->head_len + (size_t)r->clen; r->in.p[r->in.n] = 0; }
                        body_complete(r);
                        return;
                    }
                }
                continue;
            }
            if (n == 0 || (!r->tls && n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) || (r->tls && n == -1)) {
                if (r->state == R_HEAD) { req_done(r, n == 0 ? "net::ERR_EMPTY_RESPONSE" : "net::ERR_CONNECTION_RESET"); return; }
                body_complete(r);
                return;
            }
            if (r->tls) req_watch(r, tls_want(r->tls));
            else req_watch(r, POLLIN);
            return;
        }
    }
}

static hreq *req_new(const char *url, const ne_fetch_opts *o, ne_fetch_cb cb, void *ud) {
    hreq *r = calloc(1, sizeof *r);
    r->h = next_req++;
    r->fd = -1;
    r->url = xstrndup(url, strcspn(url, "#"));
    if (!strncmp(url, "data:", 5)) { free(r->url); r->url = xstrdup(url); }
    r->method = xstrdup(o && o->method ? o->method : "GET");
    for (char *q = r->method; *q; q++) *q = (char)toupper((unsigned char)*q);
    r->xheaders = o && o->headers && *o->headers ? xstrdup(o->headers) : NULL;
    if (o && o->body) { r->body = xmalloc(o->body_len + 1); memcpy(r->body, o->body, o->body_len); r->body[o->body_len] = 0; r->body_len = o->body_len; }
    r->referrer = o && o->referrer ? xstrdup(o->referrer) : NULL;
    r->ua = o && o->ua ? xstrdup(o->ua) : NULL;
    r->rtype = xstrdup(o && o->rtype ? o->rtype : "Other");
    r->no_redirect = o ? o->no_redirect : 0;
    r->credentials = o ? o->credentials : 1;
    r->jar = o ? o->jar : NULL;
    r->owner = o ? o->net_owner : NULL;
    r->cb = cb; r->ud = ud;
    r->clen = -1;
    return r;
}

long net_fetch(const char *url, const ne_fetch_opts *o, ne_fetch_cb cb, void *ud) {
    hreq *r = req_new(url, o, cb, ud);
    r->next = reqs; reqs = r;
    long h = r->h;
    r->timer = 0;
    req_start(r);
    /* req_start may have completed (and freed) r already */
    for (hreq *x = reqs; x; x = x->next)
        if (x->h == h && !x->timer && x->state != R_DONE) { x->timer = loop_timer(120000, req_timeout, x, 0); break; }
    return h;
}
void net_abort(long h) {
    for (hreq *r = reqs; r; r = r->next)
        if (r->h == h) { req_unlink(r); req_free(r); return; }
}
void net_abort_ud(void *ud) {
    for (hreq **pp = &reqs; *pp;) {
        hreq *r = *pp;
        if (r->ud == ud || r->owner == ud) { *pp = r->next; req_free(r); }
        else pp = &r->next;
    }
}

int net_fetch_sync(const char *url, const ne_fetch_opts *o, ne_resp *out, int timeout_ms) {
    memset(out, 0, sizeof *out);
    hreq *r = req_new(url, o, NULL, NULL);
    r->sync = 1;
    long long dl = ne_now_ms() + timeout_ms;
    req_start(r);
    while (r->state != R_DONE && r->status != -1) {
        if (r->fd < 0) break;
        short ev = r->state == R_CONNECT || r->state == R_SEND ? POLLOUT : POLLIN;
        if (r->tls && r->state != R_CONNECT) ev = tls_want(r->tls);
        if (r->state == R_SEND && !r->tls) ev = POLLOUT;
        struct pollfd pf = {r->fd, ev, 0};
        int left = (int)(dl - ne_now_ms());
        if (left <= 0) { r->status = -1; r->status_text = xstrdup("net::ERR_TIMED_OUT"); break; }
        if (r->tls && tls_pending(r->tls)) pf.revents = POLLIN;
        else if (poll(&pf, 1, left) <= 0) continue;
        req_io(r, r->fd, pf.revents ? pf.revents : POLLIN);
    }
    int ok = r->state == R_DONE && r->status > 0;
    if (ok) {
        out->status = r->status;
        out->status_text = xstrdup(r->status_text ? r->status_text : "");
        out->url = xstrdup(r->url);
        out->headers = xstrdup(r->headers ? r->headers : "");
        size_t bl = r->in.n > r->body_start ? r->in.n - r->body_start : 0;
        char *dec = NULL; size_t dn = 0; size_t el;
        const char *ce = hdr_get(out->headers, "content-encoding", &el);
        if (ce && bl && inflate_all(r->in.p + r->body_start, bl, ce[0] == 'g' || ce[0] == 'G', &dec, &dn) == 0) { out->body = dec; out->body_len = dn; }
        else { out->body = xmalloc(bl + 1); memcpy(out->body, r->in.p + r->body_start, bl); out->body[bl] = 0; out->body_len = bl; }
    } else out->error = xstrdup(r->status_text ? r->status_text : "net::ERR_FAILED");
    req_free(r);
    return ok ? 0 : -1;
}

void resp_free(ne_resp *r) {
    free(r->status_text); free(r->url); free(r->headers); free(r->body); free(r->error); free(r->mime);
    memset(r, 0, sizeof *r);
}

const char *hdr_get(const char *h, const char *name, size_t *len) {
    size_t nl = strlen(name);
    for (const char *l = h; l && *l;) {
        const char *e = strchr(l, '\n');
        size_t ll = e ? (size_t)(e - l) : strlen(l);
        if (ll > nl && l[nl] == ':' && !strncasecmp(l, name, nl)) {
            const char *v = l + nl + 1;
            while (*v == ' ' || *v == '\t') v++;
            size_t vl = (size_t)(l + ll - v);
            if (vl && v[vl - 1] == '\r') vl--;
            if (len) *len = vl;
            return v;
        }
        l = e ? e + 1 : NULL;
    }
    return NULL;
}

/* ================= WebSocket client ================= */
enum { W_CONNECT, W_TLS, W_HANDSHAKE, W_OPEN, W_CLOSED };
typedef struct wsc {
    long id; struct wsc *next;
    int fd; ne_tls *tls; int state;
    sbuf out; size_t off; sbuf in;
    sbuf frag; int frag_op;
    char key[32];
    char *url;
    ne_jar *jar;
    ne_ws_cb cb; void *ud;
    int close_sent;
} wsc;
static wsc *wss_;
static long next_ws = 1;
static void ws_io(void *ud, int fd, short re);

static wsc *ws_find(long id) { for (wsc *w = wss_; w; w = w->next) if (w->id == id) return w; return NULL; }
static void ws_destroy(wsc *w) {
    for (wsc **pp = &wss_; *pp; pp = &(*pp)->next) if (*pp == w) { *pp = w->next; break; }
    if (w->fd >= 0) { loop_unwatch(w->fd); close(w->fd); }
    tls_free(w->tls);
    sb_free(&w->out); sb_free(&w->in); sb_free(&w->frag);
    free(w->url); free(w);
}
static void ws_fail(wsc *w, int code, const char *why) {
    ne_ws_cb cb = w->cb; void *ud = w->ud; long id = w->id;
    int was_open = w->state == W_OPEN;
    ws_destroy(w);
    if (!was_open) cb(ud, id, WS_ERROR, why, strlen(why), 0, 0);
    cb(ud, id, WS_CLOSE, why, strlen(why), 0, code);
}
/* -1 on a write error (caller decides), 0 otherwise */
static int ws_flush(wsc *w) {
    while (w->off < w->out.n) {
        long k = w->tls ? tls_write(w->tls, w->out.p + w->off, w->out.n - w->off) : write(w->fd, w->out.p + w->off, w->out.n - w->off);
        if (k > 0) { w->off += (size_t)k; continue; }
        if ((w->tls && k == -2) || (!w->tls && k < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))) {
            loop_watch(w->fd, (short)(POLLIN | (w->tls ? tls_want(w->tls) : POLLOUT)), ws_io, w);
            return 0;
        }
        return -1;
    }
    sb_reset(&w->out); w->off = 0;
    loop_watch(w->fd, POLLIN, ws_io, w);
    return 0;
}
static void ws_frame(wsc *w, int op, const void *d, size_t n) {
    unsigned char h[14]; size_t hl = 2;
    h[0] = (unsigned char)(0x80 | op);
    if (n < 126) h[1] = (unsigned char)(0x80 | n);
    else if (n < 65536) { h[1] = 0x80 | 126; h[2] = (unsigned char)(n >> 8); h[3] = (unsigned char)n; hl = 4; }
    else { h[1] = 0x80 | 127; for (int i = 0; i < 8; i++) h[2 + i] = (unsigned char)((uint64_t)n >> (56 - 8 * i)); hl = 10; }
    unsigned char m[4]; sc_random(m, 4);
    memcpy(h + hl, m, 4); hl += 4;
    sb_add(&w->out, h, hl);
    sb_reserve(&w->out, n);
    unsigned char *o = (unsigned char *)w->out.p + w->out.n;
    for (size_t i = 0; i < n; i++) o[i] = ((const unsigned char *)d)[i] ^ m[i & 3];
    w->out.n += n;
}

static void ws_parse(wsc *w) {
    for (;;) {
        unsigned char *b = (unsigned char *)w->in.p;
        size_t n = w->in.n;
        if (n < 2) return;
        int fin = b[0] & 0x80, op = b[0] & 15, masked = b[1] & 0x80;
        uint64_t len = b[1] & 127; size_t hl = 2;
        if (len == 126) { if (n < 4) return; len = (uint64_t)b[2] << 8 | b[3]; hl = 4; }
        else if (len == 127) { if (n < 10) return; len = 0; for (int i = 0; i < 8; i++) len = len << 8 | b[2 + i]; hl = 10; }
        if (masked) hl += 4;
        if (n < hl + len) return;
        unsigned char *p = b + hl;
        if (masked) for (uint64_t i = 0; i < len; i++) p[i] ^= b[hl - 4 + (i & 3)];
        long id = w->id; ne_ws_cb cb = w->cb; void *ud = w->ud;
        if (op == 8) {
            int code = len >= 2 ? p[0] << 8 | p[1] : 1005;
            if (!w->close_sent) { ws_frame(w, 8, p, len >= 2 ? 2 : 0); w->close_sent = 1; (void)ws_flush(w); }
            char *reason = xstrndup((char *)p + (len >= 2 ? 2 : 0), len >= 2 ? (size_t)len - 2 : 0);
            ws_destroy(w);
            cb(ud, id, WS_CLOSE, reason, strlen(reason), 0, code);
            free(reason);
            return;
        }
        if (op == 9) { ws_frame(w, 10, p, (size_t)len); if (ws_flush(w)) { ws_fail(w, 1006, "write failed"); return; } }
        else if (op == 0 || op == 1 || op == 2) {
            if (op) { sb_reset(&w->frag); w->frag_op = op; }
            sb_add(&w->frag, p, (size_t)len);
            if (fin) {
                char *data = w->frag.p;
                size_t dl = w->frag.n;
                w->frag.p = NULL; w->frag.n = w->frag.cap = 0;
                int bin = w->frag_op == 2;
                size_t consumed = hl + (size_t)len;
                memmove(w->in.p, w->in.p + consumed, w->in.n - consumed);
                w->in.n -= consumed;
                cb(ud, id, WS_MSG, data ? data : "", dl, bin, 0);
                free(data);
                if (!ws_find(id)) return;
                continue;
            }
        }
        size_t consumed = hl + (size_t)len;
        memmove(w->in.p, w->in.p + consumed, w->in.n - consumed);
        w->in.n -= consumed;
    }
}

static void ws_io(void *ud, int fd, short re) {
    (void)fd;
    wsc *w = ud;
    if (w->state == W_CONNECT) {
        int err = 0; socklen_t el = sizeof err;
        getsockopt(w->fd, SOL_SOCKET, SO_ERROR, &err, &el);
        if (err || ((re & (POLLERR | POLLHUP)) && !(re & POLLOUT))) { ws_fail(w, 1006, "connection refused"); return; }
        w->state = w->tls ? W_TLS : W_HANDSHAKE;
    }
    if (w->state == W_TLS) {
        int k = tls_handshake(w->tls);
        if (k < 0) { ws_fail(w, 1015, tls_error()); return; }
        if (k == 0) { loop_watch(w->fd, tls_want(w->tls), ws_io, w); return; }
        w->state = W_HANDSHAKE;
    }
    if (w->out.n > w->off) {
        if (ws_flush(w)) { ws_fail(w, 1006, "write failed"); return; }
        if (w->out.n > w->off) return;
    }
    for (;;) {
        sb_reserve(&w->in, 65536);
        long n = w->tls ? tls_read(w->tls, w->in.p + w->in.n, w->in.cap - w->in.n - 1) : read(w->fd, w->in.p + w->in.n, w->in.cap - w->in.n - 1);
        if (n > 0) {
            w->in.n += (size_t)n; w->in.p[w->in.n] = 0;
            if (w->state == W_HANDSHAKE) {
                char *e = strstr(w->in.p, "\r\n\r\n");
                if (!e) continue;
                if (strncmp(w->in.p, "HTTP/1.1 101", 12) && strncmp(w->in.p, "HTTP/1.0 101", 12)) { ws_fail(w, 1006, "websocket handshake rejected"); return; }
                size_t hl = (size_t)(e - w->in.p) + 4;
                char *hdr = xstrndup(w->in.p, hl);
                if (w->jar) {
                    for (char *l = strstr(hdr, "\r\n"); l && l[2];) {
                        l += 2;
                        char *ne = strstr(l, "\r\n");
                        if (!ne) break;
                        if (!strncasecmp(l, "set-cookie:", 11)) { char *v = xstrndup(l + 11, (size_t)(ne - l - 11)); char *s = v; while (*s == ' ') s++; jar_set(w->jar, w->url, s, 1); free(v); }
                        l = ne;
                    }
                }
                const char *proto = strcasestr(hdr, "\r\nsec-websocket-protocol:");
                char pbuf[128] = "";
                if (proto) { proto += 25; while (*proto == ' ') proto++; snprintf(pbuf, sizeof pbuf, "%.*s", (int)strcspn(proto, "\r\n"), proto); }
                free(hdr);
                memmove(w->in.p, w->in.p + hl, w->in.n - hl);
                w->in.n -= hl;
                w->state = W_OPEN;
                long id = w->id;
                w->cb(w->ud, id, WS_OPEN, pbuf, strlen(pbuf), 0, 0);
                if (!ws_find(id)) return;
            }
            long id = w->id;
            ws_parse(w);
            if (!ws_find(id)) return;
            continue;
        }
        if (n == 0 || (!w->tls && n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) || (w->tls && n == -1)) { ws_fail(w, 1006, "connection closed"); return; }
        loop_watch(w->fd, (short)(w->tls ? tls_want(w->tls) | POLLIN : POLLIN), ws_io, w);
        return;
    }
}

long ws_open(const char *url, const char *protocols, ne_jar *jar, const char *origin, const char *ua, ne_ws_cb cb, void *ud) {
    ne_url u;
    if (url_parse(url, &u) || (strcmp(u.scheme, "ws") && strcmp(u.scheme, "wss"))) { if (u.host) url_free(&u); return -1; }
    if (ne_offline || blocked_url(url)) { url_free(&u); return -1; }
    if (u.secure && !tls_available()) { url_free(&u); return -1; }
    wsc *w = calloc(1, sizeof *w);
    w->id = next_ws++;
    w->fd = tcp_connect(u.host, u.port, NULL, 0);
    if (w->fd < 0) { url_free(&u); free(w); return -1; }
    if (u.secure) w->tls = tls_new(w->fd, u.host);
    w->url = xstrdup(url); w->jar = jar; w->cb = cb; w->ud = ud;
    unsigned char k[16]; sc_random(k, 16);
    b64_encode(k, 16, w->key);
    sb_printf(&w->out, "GET %s HTTP/1.1\r\nHost: %s", u.path, u.host);
    if (u.port != (u.secure ? 443 : 80)) sb_printf(&w->out, ":%d", u.port);
    sb_printf(&w->out, "\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: %s\r\nPragma: no-cache\r\nCache-Control: no-cache\r\nAccept-Language: en-US,en;q=0.9\r\n", w->key, ua ? ua : NE_DEFAULT_UA);
    if (origin && *origin) sb_printf(&w->out, "Origin: %s\r\n", origin);
    if (protocols && *protocols) sb_printf(&w->out, "Sec-WebSocket-Protocol: %s\r\n", protocols);
    if (jar) { char *c = jar_header(jar, url, 1); if (*c) sb_printf(&w->out, "Cookie: %s\r\n", c); free(c); }
    sb_puts(&w->out, "\r\n");
    url_free(&u);
    w->state = W_CONNECT;
    w->next = wss_; wss_ = w;
    loop_watch(w->fd, POLLOUT, ws_io, w);
    return w->id;
}
int ws_send(long id, const void *data, size_t n, int binary) {
    wsc *w = ws_find(id);
    if (!w || w->state != W_OPEN || w->close_sent) return -1;
    ws_frame(w, binary ? 2 : 1, data, n);
    if (ws_flush(w)) { ws_fail(w, 1006, "write failed"); return -1; }
    return 0;
}
void ws_close(long id, int code, const char *reason) {
    wsc *w = ws_find(id);
    if (!w) return;
    if (w->state != W_OPEN) { ne_ws_cb cb = w->cb; void *ud = w->ud; ws_destroy(w); cb(ud, id, WS_CLOSE, "", 0, 0, 1006); return; }
    if (w->close_sent) return;
    unsigned char b[128]; size_t n = 0;
    if (code) { b[0] = (unsigned char)(code >> 8); b[1] = (unsigned char)code; n = 2; if (reason) { size_t rl = strlen(reason); if (rl > 120) rl = 120; memcpy(b + 2, reason, rl); n += rl; } }
    ws_frame(w, 8, b, n);
    w->close_sent = 1;
    if (ws_flush(w)) ws_fail(w, 1006, "write failed");
}
void ws_drop_ud(void *ud) {
    for (wsc *w = wss_, *nx; w; w = nx) { nx = w->next; if (w->ud == ud) ws_destroy(w); }
}
