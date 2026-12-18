/* Pages: JS contexts on one QuickJS runtime, the __ne host API used by dom.js, navigation,
 * history, and page-scoped CDP methods (the rest is forwarded to dom.js's __ne_cdp). */
#include "ne.h"
#include "../src/b64.h"
#include "../src/crypto.h"
#include "../src/json.h"
#include <ctype.h>
#include <errno.h>
#include <limits.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <fcntl.h>
#include <linux/magic.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <time.h>
#include <unistd.h>

static JSRuntime *rt;
char *ne_udd;
int ne_port;
static long long js_deadline;
static int js_budget_ms = 30000;

/* per JS context state: owner of timers, fetches and sockets started by page JS. A dedicated
 * worker is one more context of the same page (worker=1): same runtime, same loop, same thread. */
typedef struct jsc {
    page_t *p;
    JSContext *ctx;
    int gen;
    int dead;
    void *wasm;             /* ne_wasm.c per-context state */
    int worker, module;     /* worker context; module worker */
    long wid;
    struct jsc *parent;     /* the context that created this worker (page or worker) */
    struct jsc *wnext;      /* live workers */
    char *wurl, *wname;
} jsc;
static jsc *WK;             /* live (not yet freed) workers */
static long wseq;

/* pending async CDP replies (JS answers later through __ne.reply) */
typedef struct tok { long id; page_t *p; cdp_conn *c; char sid[40]; long msg; struct tok *next; } tok;
static tok *toks;
static long next_tok = 1;

static void js_flush_jobs(void);
static void report_exc(JSContext *ctx);
static void schedule_trim(int ms);

/* ---------------- helpers ---------------- */
static int ne_debug(void) {
    static int dbg = -1;
    if (dbg < 0) { const char *e = getenv("SLIM_NATIVE_DEBUG"); dbg = e && *e && strcmp(e, "0"); }
    return dbg;
}
static jsc *J(JSContext *ctx) { return JS_GetContextOpaque(ctx); }
static page_t *P(JSContext *ctx) { jsc *j = J(ctx); return j && !j->dead ? j->p : NULL; }

static char *jstr(JSContext *ctx, JSValueConst v, size_t *len) {
    size_t n; const char *s = JS_ToCStringLen(ctx, &n, v);
    if (!s) { JS_FreeValue(ctx, JS_GetException(ctx)); if (len) *len = 0; return xstrdup(""); }
    char *r = xmalloc(n + 1); memcpy(r, s, n); r[n] = 0;
    JS_FreeCString(ctx, s);
    if (len) *len = n;
    return r;
}
/* bytes of a string / ArrayBuffer / typed array (malloc copy) */
static char *jbytes(JSContext *ctx, JSValueConst v, size_t *len) {
    size_t n; uint8_t *b;
    if (JS_IsString(v)) return jstr(ctx, v, len);
    if ((b = JS_GetArrayBuffer(ctx, &n, v))) { char *r = xmalloc(n + 1); memcpy(r, b, n); r[n] = 0; *len = n; return r; }
    JS_FreeValue(ctx, JS_GetException(ctx));
    size_t off, bl, bpe;
    JSValue ab = JS_GetTypedArrayBuffer(ctx, v, &off, &bl, &bpe);
    if (!JS_IsException(ab)) {
        b = JS_GetArrayBuffer(ctx, &n, ab);
        char *r = xmalloc(bl + 1);
        if (b && off + bl <= n) memcpy(r, b + off, bl); else bl = 0;
        r[bl] = 0; *len = bl;
        JS_FreeValue(ctx, ab);
        return r;
    }
    JS_FreeValue(ctx, JS_GetException(ctx));
    return jstr(ctx, v, len);
}

static void js_enter(void) { js_deadline = ne_now_ms() + js_budget_ms; }
int ne_js_interrupted(void) { return js_deadline && ne_now_ms() > js_deadline; }
static int interrupt(JSContext *r, void *op) {
    (void)r; (void)op;
    return ne_js_interrupted();
}
void **ne_js_slot(JSContext *ctx) { jsc *j = J(ctx); return j ? &j->wasm : NULL; }

/* call global function name(args) in ctx; reports exceptions; returns value (caller frees) */
static JSValue call_global(JSContext *ctx, const char *name, int argc, JSValueConst *argv) {
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue f = JS_GetPropertyStr(ctx, g, name);
    JSValue r = JS_UNDEFINED;
    if (JS_IsFunction(ctx, f)) {
        js_enter();
        r = JS_Call(ctx, f, g, argc, argv);
        if (JS_IsException(r)) { report_exc(ctx); r = JS_UNDEFINED; }
    }
    JS_FreeValue(ctx, f);
    JS_FreeValue(ctx, g);
    return r;
}

static void report_exc(JSContext *ctx) {
    JSValue e = JS_GetException(ctx);
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue f = JS_GetPropertyStr(ctx, g, "__ne_reportError");
    if (JS_IsFunction(ctx, f)) {
        js_enter();
        JSValue r = JS_Call(ctx, f, g, 1, (JSValueConst *)&e);
        if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, r);
    } else {
        const char *s = JS_ToCString(ctx, e);
        fprintf(stderr, "slimium-native: uncaught: %s\n", s ? s : "?");
        if (s) JS_FreeCString(ctx, s);
    }
    JS_FreeValue(ctx, f); JS_FreeValue(ctx, g); JS_FreeValue(ctx, e);
}

static void js_flush_jobs(void) {
    JSContext *c;
    for (int i = 0; i < 100000; i++) {
        js_enter();
        int r = JS_ExecutePendingJob(rt, &c);
        if (r == 0) break;
        if (r < 0) report_exc(c);
    }
    js_deadline = 0;
}

/* ---------------- tokens ---------------- */
static long tok_new(page_t *p, cdp_conn *c, const char *sid, long msg) {
    tok *t = calloc(1, sizeof *t);
    t->id = next_tok++; t->p = p; t->c = c; t->msg = msg;
    snprintf(t->sid, sizeof t->sid, "%s", sid ? sid : "");
    t->next = toks; toks = t;
    return t->id;
}
static tok *tok_take(long id) {
    for (tok **pp = &toks; *pp; pp = &(*pp)->next) if ((*pp)->id == id) { tok *t = *pp; *pp = t->next; return t; }
    return NULL;
}
static void tok_fail_page(page_t *p, const char *msg) {
    for (tok **pp = &toks; *pp;) {
        tok *t = *pp;
        if (t->p == p) { *pp = t->next; cdp_reply_err(t->c, t->sid, t->msg, -32000, msg); free(t); }
        else pp = &t->next;
    }
}

/* ---------------- __ne natives ---------------- */
#define FN(name) static JSValue name(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv)
#define UNUSED_ARGS (void)this_val; (void)argc; (void)argv; (void)ctx

FN(n_log) {
    UNUSED_ARGS; char *s = jstr(ctx, argv[0], NULL);
    jsc *j = J(ctx);
    if (j && j->worker) fprintf(stderr, "[worker %ld %s] %s\n", j->wid, j->wname, s); else fprintf(stderr, "[js] %s\n", s);
    free(s); return JS_UNDEFINED;
}

FN(n_emit) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_UNDEFINED;
    char *d = JS_IsNull(argv[0]) || JS_IsUndefined(argv[0]) ? NULL : jstr(ctx, argv[0], NULL);
    /* a worker is not the page's execution context: only its network events reach the page */
    if (J(ctx)->worker && (!d || strcmp(d, "Network"))) { free(d); return JS_UNDEFINED; }
    char *m = jstr(ctx, argv[1], NULL), *pr = jstr(ctx, argv[2], NULL);
    cdp_event_page(p, d, m, pr);
    free(d); free(m); free(pr);
    return JS_UNDEFINED;
}
FN(n_has) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_FALSE;
    char *d = jstr(ctx, argv[0], NULL);
    int r = cdp_page_has(p, d);
    free(d);
    return JS_NewBool(ctx, r);
}
FN(n_reply) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    tok *t = tok_take((long)id);
    if (!t) return JS_UNDEFINED;
    char *s = jstr(ctx, argv[1], NULL);
    if (argc > 2 && JS_ToBool(ctx, argv[2])) cdp_reply_err(t->c, t->sid, t->msg, -32000, s);
    else cdp_reply(t->c, t->sid, t->msg, s);
    free(s); free(t);
    return JS_UNDEFINED;
}

static void timer_fire(void *ud, long id) {
    jsc *j = ud;
    if (j->dead) return;
    JSValue a = JS_NewInt64(j->ctx, id);
    JSValue r = call_global(j->ctx, "__ne_timer", 1, &a);
    JS_FreeValue(j->ctx, r);
    js_flush_jobs();
}
/* timers: id -> loop handle, kept in a small open table on the context */
typedef struct { long id, h; } tmap;
static tmap *TM; static int ntm, ctm;
static jsc **TMJ;
FN(n_setTimer) {
    UNUSED_ARGS;
    int64_t id; double ms;
    JS_ToInt64(ctx, &id, argv[0]); JS_ToFloat64(ctx, &ms, argv[1]);
    if (ms < 0 || ms != ms) ms = 0;
    if (ms > 2147483647.0) ms = 2147483647.0;
    long h = loop_timer((int)ms, timer_fire, J(ctx), (long)id);
    if (ntm == ctm) { ctm = ctm ? ctm * 2 : 64; TM = xrealloc(TM, sizeof *TM * (size_t)ctm); TMJ = xrealloc(TMJ, sizeof *TMJ * (size_t)ctm); }
    /* compact fired entries lazily: keep table bounded */
    TM[ntm] = (tmap){(long)id, h}; TMJ[ntm] = J(ctx); ntm++;
    if (ntm > 4096) { int k = 0; for (int i = ntm - 2048; i < ntm; i++) { TM[k] = TM[i]; TMJ[k] = TMJ[i]; k++; } ntm = k; }
    return JS_UNDEFINED;
}
FN(n_clearTimer) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    jsc *j = J(ctx);
    for (int i = ntm - 1; i >= 0; i--) if (TM[i].id == id && TMJ[i] == j) { loop_cancel(TM[i].h); TM[i] = TM[--ntm]; TMJ[i] = TMJ[ntm]; break; }
    return JS_UNDEFINED;
}

/* fetch */
typedef struct fmap { long h; double id; jsc *j; struct fmap *next; } fmap;
static fmap *FM, *f_starting;
static void fetch_done(void *ud, long h, ne_resp *r) {
    jsc *j = ud;
    fmap *f = NULL;
    for (fmap **pp = &FM; *pp; pp = &(*pp)->next) if ((*pp)->h == h || (*pp == f_starting && f_starting)) { f = *pp; *pp = f->next; break; }
    if (f == f_starting) f_starting = NULL;
    if (!f) return;
    double id = f->id;
    free(f);
    if (j->dead) return;
    JSContext *ctx = j->ctx;
    if (r->error) {
        JSValue a[7] = {JS_NewFloat64(ctx, id), JS_NewInt32(ctx, 0), JS_NewString(ctx, ""), JS_NewString(ctx, r->url ? r->url : ""), JS_NewString(ctx, ""), JS_NULL, JS_NewString(ctx, r->error)};
        JS_FreeValue(ctx, call_global(ctx, "__ne_fetchDone", 7, a));
        for (int i = 0; i < 7; i++) JS_FreeValue(ctx, a[i]);
    } else {
        JSValue a[7] = {JS_NewFloat64(ctx, id), JS_NewInt32(ctx, r->status), JS_NewString(ctx, r->status_text), JS_NewString(ctx, r->url),
                        JS_NewString(ctx, r->headers), JS_NewArrayBufferCopy(ctx, (const uint8_t *)r->body, r->body_len), JS_NULL};
        JS_FreeValue(ctx, call_global(ctx, "__ne_fetchDone", 7, a));
        for (int i = 0; i < 7; i++) JS_FreeValue(ctx, a[i]);
    }
    js_flush_jobs();
}
static int jbool_prop(JSContext *ctx, JSValueConst o, const char *k) {
    JSValue v = JS_GetPropertyStr(ctx, o, k);
    int b = JS_ToBool(ctx, v);
    JS_FreeValue(ctx, v);
    return b;
}
static char *jstr_prop(JSContext *ctx, JSValueConst o, const char *k) {
    JSValue v = JS_GetPropertyStr(ctx, o, k);
    char *s = JS_IsUndefined(v) || JS_IsNull(v) ? NULL : jstr(ctx, v, NULL);
    JS_FreeValue(ctx, v);
    return s;
}
/* fetch(id, method, url, headers, body, opts{credentials, manual, rtype}) */
FN(n_fetch) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_UNDEFINED;
    double id; JS_ToFloat64(ctx, &id, argv[0]);
    char *m = jstr(ctx, argv[1], NULL), *u = jstr(ctx, argv[2], NULL), *h = jstr(ctx, argv[3], NULL);
    size_t bl = 0; char *body = JS_IsNull(argv[4]) || JS_IsUndefined(argv[4]) ? NULL : jbytes(ctx, argv[4], &bl);
    ne_fetch_opts o = {0};
    o.method = m; o.headers = h; o.body = body; o.body_len = bl;
    o.referrer = J(ctx)->worker ? J(ctx)->wurl : p->url;
    o.credentials = argc > 5 ? jbool_prop(ctx, argv[5], "credentials") : 1;
    o.no_redirect = argc > 5 ? jbool_prop(ctx, argv[5], "manual") : 0;
    char *rtype = argc > 5 ? jstr_prop(ctx, argv[5], "rtype") : NULL;
    o.rtype = rtype ? rtype : "Fetch";
    o.jar = page_jar(p); o.ua = page_ua(p); o.net_owner = p;
    fmap *f = calloc(1, sizeof *f);
    f->id = id; f->j = J(ctx);
    f->next = FM; FM = f;
    f->h = -1;
    f_starting = f;   /* a synchronous failure calls fetch_done before the handle is known */
    long hh = net_fetch(u, &o, fetch_done, J(ctx));
    if (f_starting == f) { f_starting = NULL; f->h = hh; }
    free(m); free(u); free(h); free(body); free(rtype);
    return JS_UNDEFINED;
}
FN(n_abortFetch) {
    UNUSED_ARGS;
    double id; JS_ToFloat64(ctx, &id, argv[0]);
    for (fmap **pp = &FM; *pp; pp = &(*pp)->next)
        if ((*pp)->id == id && (*pp)->j == J(ctx)) { fmap *f = *pp; *pp = f->next; net_abort(f->h); free(f); break; }
    return JS_UNDEFINED;
}
/* fetchSync(method, url, headers, body) -> [status, statusText, url, headers, ArrayBuffer] */
FN(n_fetchSync) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_ThrowTypeError(ctx, "no page");
    char *m = jstr(ctx, argv[0], NULL), *u = jstr(ctx, argv[1], NULL), *h = jstr(ctx, argv[2], NULL);
    size_t bl = 0; char *body = JS_IsNull(argv[3]) || JS_IsUndefined(argv[3]) ? NULL : jbytes(ctx, argv[3], &bl);
    ne_fetch_opts o = {0};
    o.method = m; o.headers = h; o.body = body; o.body_len = bl; o.referrer = p->url; o.credentials = 1;
    o.jar = page_jar(p); o.ua = page_ua(p); o.rtype = "XHR";
    ne_resp r;
    int rc = net_fetch_sync(u, &o, &r, 30000);
    free(m); free(u); free(h); free(body);
    if (rc) { JSValue e = JS_ThrowTypeError(ctx, "NetworkError: %s", r.error ? r.error : "failed"); resp_free(&r); return e; }
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, r.status));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewString(ctx, r.status_text));
    JS_SetPropertyUint32(ctx, a, 2, JS_NewString(ctx, r.url));
    JS_SetPropertyUint32(ctx, a, 3, JS_NewString(ctx, r.headers));
    JS_SetPropertyUint32(ctx, a, 4, JS_NewArrayBufferCopy(ctx, (uint8_t *)r.body, r.body_len));
    resp_free(&r);
    return a;
}

/* websockets */
static void ws_cb(void *ud, long id, int kind, const char *data, size_t n, int binary, int code) {
    jsc *j = ud;
    if (j->dead) return;
    JSContext *ctx = j->ctx;
    JSValue a[5];
    a[0] = JS_NewInt64(ctx, id);
    a[1] = JS_NewInt32(ctx, kind);
    a[2] = binary ? JS_NewArrayBufferCopy(ctx, (const uint8_t *)data, n) : JS_NewStringLen(ctx, data, n);
    a[3] = JS_NewBool(ctx, binary);
    a[4] = JS_NewInt32(ctx, code);
    JS_FreeValue(ctx, call_global(ctx, "__ne_ws", 5, a));
    for (int i = 0; i < 5; i++) JS_FreeValue(ctx, a[i]);
    js_flush_jobs();
}
FN(n_wsOpen) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_NewInt32(ctx, -1);
    char *u = jstr(ctx, argv[0], NULL), *pr = jstr(ctx, argv[1], NULL);
    char *o = url_origin(p->url);
    long id = ws_open(u, pr, page_jar(p), o, page_ua(p), ws_cb, J(ctx));
    free(u); free(pr); free(o);
    return JS_NewInt64(ctx, id);
}
FN(n_wsSend) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    size_t n; int bin = !JS_IsString(argv[1]);
    char *d = jbytes(ctx, argv[1], &n);
    int r = ws_send((long)id, d, n, bin);
    free(d);
    return JS_NewBool(ctx, r == 0);
}
FN(n_wsClose) {
    UNUSED_ARGS;
    int64_t id; int32_t code = 0;
    JS_ToInt64(ctx, &id, argv[0]);
    if (argc > 1) JS_ToInt32(ctx, &code, argv[1]);
    char *r = argc > 2 ? jstr(ctx, argv[2], NULL) : NULL;
    ws_close((long)id, code, r);
    free(r);
    return JS_UNDEFINED;
}

/* HTML parse into a JS builder {o(tag, attrs, ns), c(), t(text), m(comment), d(name)} */
typedef struct { JSContext *ctx; JSValue b, fo, fc, ft, fm, fd; int err; } hb;
static void hb_call(hb *h, JSValue f, int argc, JSValue *argv) {
    if (h->err) { for (int i = 0; i < argc; i++) JS_FreeValue(h->ctx, argv[i]); return; }
    JSValue r = JS_Call(h->ctx, f, h->b, argc, (JSValueConst *)argv);
    if (JS_IsException(r)) { h->err = 1; }
    JS_FreeValue(h->ctx, r);
    for (int i = 0; i < argc; i++) JS_FreeValue(h->ctx, argv[i]);
}
static void hb_open(void *ud, const char *tag, size_t tl, const char **at, size_t *al, int na, int ns) {
    hb *h = ud;
    JSValue a[3];
    a[0] = JS_NewStringLen(h->ctx, tag, tl);
    a[1] = JS_NewArray(h->ctx);
    for (int i = 0; i < 2 * na; i++) JS_SetPropertyUint32(h->ctx, a[1], (uint32_t)i, JS_NewStringLen(h->ctx, at[i], al[i]));
    a[2] = JS_NewInt32(h->ctx, ns);
    hb_call(h, h->fo, 3, a);
}
static void hb_close(void *ud) { hb *h = ud; hb_call(h, h->fc, 0, NULL); }
static void hb_text(void *ud, const char *s, size_t n) { hb *h = ud; JSValue a = JS_NewStringLen(h->ctx, s, n); hb_call(h, h->ft, 1, &a); }
static void hb_comment(void *ud, const char *s, size_t n) { hb *h = ud; JSValue a = JS_NewStringLen(h->ctx, s, n); hb_call(h, h->fm, 1, &a); }
static void hb_doctype(void *ud, const char *s, size_t n) { hb *h = ud; JSValue a = JS_NewStringLen(h->ctx, s, n); hb_call(h, h->fd, 1, &a); }
FN(n_parseHTML) {
    UNUSED_ARGS;
    size_t n; char *s = jstr(ctx, argv[0], &n);
    char *fc = JS_IsNull(argv[1]) || JS_IsUndefined(argv[1]) ? NULL : jstr(ctx, argv[1], NULL);
    hb h = {ctx, argv[2], JS_GetPropertyStr(ctx, argv[2], "o"), JS_GetPropertyStr(ctx, argv[2], "c"), JS_GetPropertyStr(ctx, argv[2], "t"),
            JS_GetPropertyStr(ctx, argv[2], "m"), JS_GetPropertyStr(ctx, argv[2], "d"), 0};
    html_sink k = {&h, hb_open, hb_close, hb_text, hb_comment, hb_doctype};
    html_parse(s, n, fc, &k);
    JS_FreeValue(ctx, h.fo); JS_FreeValue(ctx, h.fc); JS_FreeValue(ctx, h.ft); JS_FreeValue(ctx, h.fm); JS_FreeValue(ctx, h.fd);
    free(s); free(fc);
    return h.err ? JS_EXCEPTION : JS_UNDEFINED;
}

FN(n_cookie) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_NewString(ctx, "");
    char *u = jstr(ctx, argv[0], NULL);
    char *c = jar_header(page_jar(p), u, 0);
    JSValue r = JS_NewString(ctx, c);
    free(u); free(c);
    return r;
}
FN(n_setCookie) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_UNDEFINED;
    char *u = jstr(ctx, argv[0], NULL), *s = jstr(ctx, argv[1], NULL);
    jar_set(page_jar(p), u, s, 0);
    free(u); free(s);
    return JS_UNDEFINED;
}

/* localStorage: one JSON file per origin under <udd>/storage */
static void origin_file(const char *origin, char *out, size_t cap) {
    uint8_t h[32]; sc_sha256(origin, strlen(origin), h);
    char hex[17]; for (int i = 0; i < 8; i++) snprintf(hex + 2 * i, 3, "%02x", h[i]);
    snprintf(out, cap, "%s/storage/%s.json", ne_udd ? ne_udd : "/tmp", hex);
}
char *ne_storage_load(const char *origin) {
    if (!ne_udd) return NULL;
    char f[4200]; origin_file(origin, f, sizeof f);
    char *d; size_t n;
    if (read_file(f, &d, &n, 64u << 20)) return NULL;
    return d;
}
void ne_storage_save(const char *origin, const char *json, size_t n) {
    if (!ne_udd) return;
    char d[4200]; snprintf(d, sizeof d, "%s/storage", ne_udd);
    mkdir_p(d, 0700);
    char f[4200]; origin_file(origin, f, sizeof f);
    write_file(f, json, n, 1);
}
FN(n_storageLoad) {
    UNUSED_ARGS;
    char *o = jstr(ctx, argv[0], NULL);
    char *d = ne_storage_load(o);
    free(o);
    if (!d) return JS_NULL;
    JSValue r = JS_NewString(ctx, d);
    free(d);
    return r;
}
FN(n_storageSave) {
    UNUSED_ARGS;
    char *o = jstr(ctx, argv[0], NULL);
    size_t n; char *d = jstr(ctx, argv[1], &n);
    ne_storage_save(o, d, n);
    free(o); free(d);
    return JS_UNDEFINED;
}
FN(n_sessionLoad) {
    UNUSED_ARGS;
    page_t *p = P(ctx);
    return p && p->session_store ? JS_NewString(ctx, p->session_store) : JS_NULL;
}
FN(n_sessionSave) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_UNDEFINED;
    free(p->session_store);
    p->session_store = jstr(ctx, argv[0], NULL);
    return JS_UNDEFINED;
}

/* navigation requested by page JS: run after the current task */
typedef struct { page_t *p; char *url, *method, *body, *ctype; size_t blen; int mode; } navreq;
static void nav_later(void *ud, long id) {
    (void)id;
    navreq *n = ud;
    page_t *p;
    for (p = ne_pages; p && p != n->p; p = p->next) {}
    if (p && !p->closed) page_navigate(p, n->url, n->method, n->body, n->blen, n->ctype, n->mode);
    free(n->url); free(n->method); free(n->body); free(n->ctype); free(n);
}
FN(n_navigate) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p || J(ctx)->worker) return JS_UNDEFINED;
    navreq *n = calloc(1, sizeof *n);
    n->p = p;
    n->url = jstr(ctx, argv[0], NULL);
    n->method = argc > 1 && !JS_IsUndefined(argv[1]) ? jstr(ctx, argv[1], NULL) : xstrdup("GET");
    n->body = argc > 2 && !JS_IsUndefined(argv[2]) && !JS_IsNull(argv[2]) ? jbytes(ctx, argv[2], &n->blen) : NULL;
    n->ctype = argc > 3 && !JS_IsUndefined(argv[3]) && !JS_IsNull(argv[3]) ? jstr(ctx, argv[3], NULL) : NULL;
    n->mode = argc > 4 && JS_ToBool(ctx, argv[4]) ? 1 : 0;
    loop_timer(0, nav_later, n, 0);
    return JS_UNDEFINED;
}
static void hist_push(page_t *p, const char *url, int replace);
FN(n_pushState) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p || J(ctx)->worker) return JS_UNDEFINED;
    char *u = jstr(ctx, argv[0], NULL);
    int rep = JS_ToBool(ctx, argv[1]);
    hist_push(p, u, rep);
    free(p->url); p->url = u;
    sbuf b = {0};
    sb_printf(&b, "{\"frameId\":\"%s\",\"url\":", p->id); sb_jstrz(&b, u); sb_puts(&b, ",\"navigationType\":\"historyApi\"}");
    cdp_event_page(p, "Page", "Page.navigatedWithinDocument", b.p);
    sb_free(&b);
    cdp_targets_changed(p);
    return JS_UNDEFINED;
}
FN(n_historyGo) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p || J(ctx)->worker) return JS_UNDEFINED;
    int32_t d; JS_ToInt32(ctx, &d, argv[0]);
    int ni = p->hidx + d;
    if (d == 0 || ni < 0 || ni >= p->nhist) { if (!d) { navreq *n = calloc(1, sizeof *n); n->p = p; n->url = xstrdup(p->url); n->method = xstrdup("GET"); n->mode = 1; loop_timer(0, nav_later, n, 0); } return JS_UNDEFINED; }
    p->hidx = ni;
    navreq *n = calloc(1, sizeof *n);
    n->p = p; n->url = xstrdup(p->hist[ni]); n->method = xstrdup("GET"); n->mode = 2;
    loop_timer(0, nav_later, n, 0);
    return JS_UNDEFINED;
}
FN(n_histInfo) {
    UNUSED_ARGS;
    page_t *p = P(ctx);
    return JS_NewInt32(ctx, p ? p->nhist : 1);
}

FN(n_evalScript) {
    UNUSED_ARGS;
    size_t n; char *s = jstr(ctx, argv[0], &n);
    char *f = argc > 1 ? jstr(ctx, argv[1], NULL) : xstrdup("<script>");
    int module = argc > 2 && JS_ToBool(ctx, argv[2]);
    js_enter();
    JSValue r;
    if (module) {
        /* compile first so import.meta.url is the script's URL (module workers resolve with it) */
        r = JS_Eval(ctx, s, n, f, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
        if (!JS_IsException(r)) {
            JSValue meta = JS_GetImportMeta(ctx, JS_VALUE_GET_PTR(r));
            if (!JS_IsException(meta)) JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, f));
            JS_FreeValue(ctx, meta);
            r = JS_EvalFunction(ctx, r);
        }
    } else r = JS_Eval(ctx, s, n, f, JS_EVAL_TYPE_GLOBAL);
    free(s); free(f);
    return r;
}
FN(n_now) { UNUSED_ARGS; return JS_NewFloat64(ctx, ne_now_hr()); }
FN(n_random) {
    UNUSED_ARGS;
    int32_t n; JS_ToInt32(ctx, &n, argv[0]);
    if (n < 0 || n > 65536) return JS_ThrowRangeError(ctx, "bad length");
    uint8_t *b = xmalloc((size_t)n + 1);
    sc_random(b, (size_t)n);
    JSValue r = JS_NewArrayBufferCopy(ctx, b, (size_t)n);
    free(b);
    return r;
}
FN(n_title) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p || J(ctx)->worker) return JS_UNDEFINED;
    char *t = jstr(ctx, argv[0], NULL);
    if (!p->title || strcmp(p->title, t)) { free(p->title); p->title = t; cdp_targets_changed(p); }
    else free(t);
    return JS_UNDEFINED;
}
FN(n_loaded) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p || J(ctx)->worker) return JS_UNDEFINED;
    char *st = jstr(ctx, argv[0], NULL);
    char b[160];
    snprintf(b, sizeof b, "{\"timestamp\":%.6f}", ne_now_hr() / 1000.0);
    if (!strcmp(st, "dom")) {
        cdp_event_page(p, "Page", "Page.domContentEventFired", b);
        char l[200]; snprintf(l, sizeof l, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"name\":\"DOMContentLoaded\",\"timestamp\":%.6f}", p->id, p->loader, ne_now_hr() / 1000.0);
        cdp_event_page(p, "Page", "Page.lifecycleEvent", l);
    } else if (!strcmp(st, "load")) {
        p->loading = 0;
        cdp_event_page(p, "Page", "Page.loadEventFired", b);
        char l[200]; snprintf(l, sizeof l, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"name\":\"load\",\"timestamp\":%.6f}", p->id, p->loader, ne_now_hr() / 1000.0);
        cdp_event_page(p, "Page", "Page.lifecycleEvent", l);
        snprintf(l, sizeof l, "{\"frameId\":\"%s\"}", p->id);
        cdp_event_page(p, "Page", "Page.frameStoppedLoading", l);
        schedule_trim(1000);
    }
    free(st);
    return JS_UNDEFINED;
}
/* SHA-512 / SHA-384 (FIPS 180-4) for crypto.subtle.digest */
static const uint64_t K512[80] = {
    0x428a2f98d728ae22ULL,0x7137449123ef65cdULL,0xb5c0fbcfec4d3b2fULL,0xe9b5dba58189dbbcULL,0x3956c25bf348b538ULL,0x59f111f1b605d019ULL,0x923f82a4af194f9bULL,0xab1c5ed5da6d8118ULL,
    0xd807aa98a3030242ULL,0x12835b0145706fbeULL,0x243185be4ee4b28cULL,0x550c7dc3d5ffb4e2ULL,0x72be5d74f27b896fULL,0x80deb1fe3b1696b1ULL,0x9bdc06a725c71235ULL,0xc19bf174cf692694ULL,
    0xe49b69c19ef14ad2ULL,0xefbe4786384f25e3ULL,0x0fc19dc68b8cd5b5ULL,0x240ca1cc77ac9c65ULL,0x2de92c6f592b0275ULL,0x4a7484aa6ea6e483ULL,0x5cb0a9dcbd41fbd4ULL,0x76f988da831153b5ULL,
    0x983e5152ee66dfabULL,0xa831c66d2db43210ULL,0xb00327c898fb213fULL,0xbf597fc7beef0ee4ULL,0xc6e00bf33da88fc2ULL,0xd5a79147930aa725ULL,0x06ca6351e003826fULL,0x142929670a0e6e70ULL,
    0x27b70a8546d22ffcULL,0x2e1b21385c26c926ULL,0x4d2c6dfc5ac42aedULL,0x53380d139d95b3dfULL,0x650a73548baf63deULL,0x766a0abb3c77b2a8ULL,0x81c2c92e47edaee6ULL,0x92722c851482353bULL,
    0xa2bfe8a14cf10364ULL,0xa81a664bbc423001ULL,0xc24b8b70d0f89791ULL,0xc76c51a30654be30ULL,0xd192e819d6ef5218ULL,0xd69906245565a910ULL,0xf40e35855771202aULL,0x106aa07032bbd1b8ULL,
    0x19a4c116b8d2d0c8ULL,0x1e376c085141ab53ULL,0x2748774cdf8eeb99ULL,0x34b0bcb5e19b48a8ULL,0x391c0cb3c5c95a63ULL,0x4ed8aa4ae3418acbULL,0x5b9cca4f7763e373ULL,0x682e6ff3d6b2b8a3ULL,
    0x748f82ee5defb2fcULL,0x78a5636f43172f60ULL,0x84c87814a1f0ab72ULL,0x8cc702081a6439ecULL,0x90befffa23631e28ULL,0xa4506cebde82bde9ULL,0xbef9a3f7b2c67915ULL,0xc67178f2e372532bULL,
    0xca273eceea26619cULL,0xd186b8c721c0c207ULL,0xeada7dd6cde0eb1eULL,0xf57d4f7fee6ed178ULL,0x06f067aa72176fbaULL,0x0a637dc5a2c898a6ULL,0x113f9804bef90daeULL,0x1b710b35131c471bULL,
    0x28db77f523047d84ULL,0x32caab7b40c72493ULL,0x3c9ebe0a15c9bebcULL,0x431d67c49c100d4cULL,0x4cc5d4becb3e42b6ULL,0x597f299cfc657e2aULL,0x5fcb6fab3ad6faecULL,0x6c44198c4a475817ULL};
#define RR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))
static void sha512_block(uint64_t h[8], const unsigned char *p) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) { w[i] = 0; for (int k = 0; k < 8; k++) w[i] = w[i] << 8 | p[8 * i + k]; }
    for (int i = 16; i < 80; i++) {
        uint64_t s0 = RR64(w[i - 15], 1) ^ RR64(w[i - 15], 8) ^ (w[i - 15] >> 7), s1 = RR64(w[i - 2], 19) ^ RR64(w[i - 2], 61) ^ (w[i - 2] >> 6);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
        uint64_t t1 = hh + (RR64(e, 14) ^ RR64(e, 18) ^ RR64(e, 41)) + ((e & f) ^ (~e & g)) + K512[i] + w[i];
        uint64_t t2 = (RR64(a, 28) ^ RR64(a, 34) ^ RR64(a, 39)) + ((a & b) ^ (a & c) ^ (b & c));
        hh = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e; h[5] += f; h[6] += g; h[7] += hh;
}
static void sha512(const void *data, size_t n, unsigned char *out, int is384) {
    uint64_t h[8];
    static const uint64_t i512[8] = {0x6a09e667f3bcc908ULL,0xbb67ae8584caa73bULL,0x3c6ef372fe94f82bULL,0xa54ff53a5f1d36f1ULL,0x510e527fade682d1ULL,0x9b05688c2b3e6c1fULL,0x1f83d9abfb41bd6bULL,0x5be0cd19137e2179ULL};
    static const uint64_t i384[8] = {0xcbbb9d5dc1059ed8ULL,0x629a292a367cd507ULL,0x9159015a3070dd17ULL,0x152fecd8f70e5939ULL,0x67332667ffc00b31ULL,0x8eb44a8768581511ULL,0xdb0c2e0d64f98fa7ULL,0x47b5481dbefa4fa4ULL};
    memcpy(h, is384 ? i384 : i512, sizeof h);
    const unsigned char *p = data;
    size_t left = n;
    while (left >= 128) { sha512_block(h, p); p += 128; left -= 128; }
    unsigned char buf[256] = {0};
    memcpy(buf, p, left);
    buf[left] = 0x80;
    size_t tot = left + 1 + 16 <= 128 ? 128 : 256;
    uint64_t bits = (uint64_t)n * 8;
    for (int i = 0; i < 8; i++) buf[tot - 1 - i] = (unsigned char)(bits >> (8 * i));
    sha512_block(h, buf);
    if (tot == 256) sha512_block(h, buf + 128);
    int words = is384 ? 6 : 8;
    for (int i = 0; i < words; i++) for (int k = 0; k < 8; k++) out[8 * i + k] = (unsigned char)(h[i] >> (56 - 8 * k));
}
FN(n_digest) {
    UNUSED_ARGS;
    char *alg = jstr(ctx, argv[0], NULL);
    size_t n; char *d = jbytes(ctx, argv[1], &n);
    JSValue r;
    if (!strcasecmp(alg, "SHA-256")) { uint8_t o[32]; sc_sha256(d, n, o); r = JS_NewArrayBufferCopy(ctx, o, 32); }
    else if (!strcasecmp(alg, "SHA-1")) { uint8_t o[20]; sha1(d, n, o); r = JS_NewArrayBufferCopy(ctx, o, 20); }
    else if (!strcasecmp(alg, "SHA-512")) { uint8_t o[64]; sha512(d, n, o, 0); r = JS_NewArrayBufferCopy(ctx, o, 64); }
    else if (!strcasecmp(alg, "SHA-384")) { uint8_t o[48]; sha512(d, n, o, 1); r = JS_NewArrayBufferCopy(ctx, o, 48); }
    else r = JS_ThrowTypeError(ctx, "NotSupportedError: digest %s", alg);
    free(alg); free(d);
    return r;
}
/* HMAC over SHA-1/256/384/512 (RFC 2104) with the one-shot hashes above */
static size_t hash_any(const char *alg, const unsigned char *d, size_t n, unsigned char *o) {
    if (!strcasecmp(alg, "SHA-1")) { sha1(d, n, o); return 20; }
    if (!strcasecmp(alg, "SHA-384")) { sha512(d, n, o, 1); return 48; }
    if (!strcasecmp(alg, "SHA-512")) { sha512(d, n, o, 0); return 64; }
    sc_sha256(d, n, o); return 32;
}
void ne_hmac(const char *alg, const unsigned char *k, size_t kl, const unsigned char *m, size_t ml, unsigned char *out, size_t *outl) {
    size_t bs = (!strcasecmp(alg, "SHA-384") || !strcasecmp(alg, "SHA-512")) ? 128 : 64;
    unsigned char kb[128] = {0}, h1[64];
    if (kl > bs) hash_any(alg, k, kl, kb); else memcpy(kb, k, kl);
    unsigned char *buf = xmalloc(bs + (ml > 64 ? ml : 64));
    for (size_t i = 0; i < bs; i++) buf[i] = kb[i] ^ 0x36;
    memcpy(buf + bs, m, ml);
    size_t hl = hash_any(alg, buf, bs + ml, h1);
    for (size_t i = 0; i < bs; i++) buf[i] = kb[i] ^ 0x5c;
    memcpy(buf + bs, h1, hl);
    *outl = hash_any(alg, buf, bs + hl, out);
    free(buf);
}
FN(n_hmacAny) {
    UNUSED_ARGS;
    char *alg = jstr(ctx, argv[0], NULL);
    size_t kl, ml; char *k = jbytes(ctx, argv[1], &kl), *m = jbytes(ctx, argv[2], &ml);
    unsigned char o[64]; size_t ol;
    ne_hmac(alg, (unsigned char *)k, kl, (unsigned char *)m, ml, o, &ol);
    free(alg); free(k); free(m);
    return JS_NewArrayBufferCopy(ctx, o, ol);
}
/* aes(mode 0 gcm|1 cbc|2 ctr, encrypt, key, iv, data, aad, tagBytes) */
FN(n_aes) {
    UNUSED_ARGS;
    int32_t mode, enc, tl;
    JS_ToInt32(ctx, &mode, argv[0]); enc = JS_ToBool(ctx, argv[1]); JS_ToInt32(ctx, &tl, argv[6]);
    size_t kl, ivl, n, al;
    char *k = jbytes(ctx, argv[2], &kl), *iv = jbytes(ctx, argv[3], &ivl), *d = jbytes(ctx, argv[4], &n);
    char *aad = JS_IsUndefined(argv[5]) || JS_IsNull(argv[5]) ? NULL : jbytes(ctx, argv[5], &al);
    if (!aad) al = 0;
    size_t ol = 0; const char *err = NULL;
    unsigned char *o = ne_aes(mode, enc, (unsigned char *)k, kl, (unsigned char *)iv, ivl, (unsigned char *)d, n, (unsigned char *)aad, al, tl, &ol, &err);
    free(k); free(iv); free(d); free(aad);
    if (!o) return JS_ThrowTypeError(ctx, "%s", err ? err : "OperationError");
    JSValue r = JS_NewArrayBufferCopy(ctx, o, ol);
    free(o);
    return r;
}
FN(n_hmac) {
    UNUSED_ARGS;
    size_t kl, ml; char *k = jbytes(ctx, argv[0], &kl), *m = jbytes(ctx, argv[1], &ml);
    uint8_t o[32]; sc_hmac_sha256((uint8_t *)k, kl, (uint8_t *)m, ml, o);
    free(k); free(m);
    return JS_NewArrayBufferCopy(ctx, o, 32);
}
FN(n_utf8Encode) {
    UNUSED_ARGS;
    size_t n; const char *s = JS_ToCStringLen(ctx, &n, argv[0]);
    if (!s) return JS_EXCEPTION;
    JSValue r = JS_NewArrayBufferCopy(ctx, (const uint8_t *)s, n);
    JS_FreeCString(ctx, s);
    return r;
}
FN(n_utf8Decode) {
    UNUSED_ARGS;
    size_t n; char *d = jbytes(ctx, argv[0], &n);
    /* replace invalid sequences with U+FFFD */
    sbuf b = {0};
    size_t i = 0;
    const unsigned char *u = (const unsigned char *)d;
    if (n >= 3 && u[0] == 0xEF && u[1] == 0xBB && u[2] == 0xBF) i = 3;
    while (i < n) {
        unsigned c = u[i];
        int l = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        int ok = l > 0 && i + (size_t)l <= n;
        for (int k = 1; ok && k < l; k++) if ((u[i + k] & 0xC0) != 0x80) ok = 0;
        if (ok) { sb_add(&b, d + i, (size_t)l); i += (size_t)l; }
        else { sb_puts(&b, "\xEF\xBF\xBD"); i++; }
    }
    JSValue r = JS_NewStringLen(ctx, b.p ? b.p : "", b.n);
    sb_free(&b); free(d);
    return r;
}
FN(n_b64enc) {
    UNUSED_ARGS;
    size_t n; char *d = jbytes(ctx, argv[0], &n);
    char *o = xmalloc(4 * ((n + 2) / 3) + 1);
    size_t k = b64_encode((unsigned char *)d, n, o);
    JSValue r = JS_NewStringLen(ctx, o, k);
    free(o); free(d);
    return r;
}
FN(n_b64dec) {
    UNUSED_ARGS;
    size_t n; char *s = jstr(ctx, argv[0], &n);
    unsigned char *o = xmalloc(n + 1);
    long k = b64_decode(s, n, o);
    free(s);
    if (k < 0) { free(o); return JS_NULL; }
    JSValue r = JS_NewArrayBufferCopy(ctx, o, (size_t)k);
    free(o);
    return r;
}
FN(n_gc) { UNUSED_ARGS; JS_RunGC(rt); return JS_UNDEFINED; }
FN(n_memory) {
    UNUSED_ARGS; (void)argv;
    JSMemoryUsage m; JS_ComputeMemoryUsage(rt, &m);
    JSValue o = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, o, "used", JS_NewFloat64(ctx, (double)m.memory_used_size));
    JS_SetPropertyStr(ctx, o, "total", JS_NewFloat64(ctx, (double)m.malloc_size));
    JS_SetPropertyStr(ctx, o, "objects", JS_NewFloat64(ctx, (double)m.obj_count));
#define MF(f) JS_SetPropertyStr(ctx, o, #f, JS_NewFloat64(ctx, (double)m.f))
    MF(malloc_count); MF(atom_count); MF(atom_size); MF(str_count); MF(str_size); MF(obj_size); MF(prop_count); MF(prop_size);
    MF(shape_count); MF(shape_size); MF(js_func_count); MF(js_func_size); MF(js_func_code_size); MF(js_func_pc2line_size);
    MF(c_func_count); MF(array_count); MF(fast_array_elements); MF(binary_object_count); MF(binary_object_size);
#undef MF
    extern long js_lazy_stats[4];   /* vendored QuickJS-ng lazy-compilation patch */
    JS_SetPropertyStr(ctx, o, "lazy_stubs", JS_NewFloat64(ctx, (double)js_lazy_stats[0]));
    JS_SetPropertyStr(ctx, o, "lazy_compiled", JS_NewFloat64(ctx, (double)js_lazy_stats[1]));
    JS_SetPropertyStr(ctx, o, "lazy_src_size", JS_NewFloat64(ctx, (double)js_lazy_stats[2]));
    JS_SetPropertyStr(ctx, o, "lazy_spill_size", JS_NewFloat64(ctx, (double)js_lazy_stats[3]));
    return o;
}
FN(n_ua) { UNUSED_ARGS; page_t *p = P(ctx); return JS_NewString(ctx, page_ua(p)); }
FN(n_pageInfo) {
    UNUSED_ARGS; (void)argv;
    page_t *p = P(ctx);
    JSValue o = JS_NewObject(ctx);
    if (!p) return o;
    JS_SetPropertyStr(ctx, o, "id", JS_NewString(ctx, p->id));
    JS_SetPropertyStr(ctx, o, "loader", JS_NewString(ctx, p->loader));
    JS_SetPropertyStr(ctx, o, "exec", JS_NewInt32(ctx, p->exec_id));
    JS_SetPropertyStr(ctx, o, "vw", JS_NewInt32(ctx, p->vw));
    JS_SetPropertyStr(ctx, o, "vh", JS_NewInt32(ctx, p->vh));
    JS_SetPropertyStr(ctx, o, "dpr", JS_NewFloat64(ctx, p->dpr));
    JS_SetPropertyStr(ctx, o, "lang", JS_NewString(ctx, p->accept_lang ? p->accept_lang : "en-US"));
    char tzb[256] = "UTC";
    const char *tzenv = getenv("TZ");
    if (tzenv && *tzenv) snprintf(tzb, sizeof tzb, "%s", tzenv[0] == ':' ? tzenv + 1 : tzenv);
    else { char lk[256]; ssize_t l = readlink("/etc/localtime", lk, sizeof lk - 1); if (l > 0) { lk[l] = 0; const char *z = strstr(lk, "zoneinfo/"); if (z) snprintf(tzb, sizeof tzb, "%s", z + 9); } }
    JS_SetPropertyStr(ctx, o, "tz", JS_NewString(ctx, tzb));
    const char *dbg = getenv("SLIM_NATIVE_DEBUG");
    JS_SetPropertyStr(ctx, o, "debug", JS_NewBool(ctx, dbg && *dbg && strcmp(dbg, "0")));
    jsc *j = J(ctx);
    JS_SetPropertyStr(ctx, o, "worker", JS_NewBool(ctx, j->worker));
    if (j->worker) JS_SetPropertyStr(ctx, o, "workerType", JS_NewString(ctx, j->module ? "module" : "classic"));
    return o;
}

/* ---------------- workers ---------------- */
static JSContext *new_context(page_t *p, jsc *worker_of, const char *url, const char *name, int module);
static void jsc_drop_io(jsc *j);
static void lk_drop_ctx(jsc *j);
/* call a global function of another context without reporting: an exception stays pending on the
 * runtime, so returning JS_EXCEPTION hands it to the JS caller unchanged */
static JSValue call_raw(JSContext *c, const char *name, int argc, JSValueConst *argv) {
    JSValue g = JS_GetGlobalObject(c);
    JSValue f = JS_GetPropertyStr(c, g, name);
    JSValue r = JS_IsFunction(c, f) ? JS_Call(c, f, g, argc, argv) : JS_UNDEFINED;
    JS_FreeValue(c, f); JS_FreeValue(c, g);
    return r;
}
static jsc *worker_find(long id) { for (jsc *w = WK; w; w = w->wnext) if (w->wid == id) return w; return NULL; }
static void worker_free_later(void *ud, long id) {
    (void)id;
    jsc *w = ud;
    for (jsc **pp = &WK; *pp; pp = &(*pp)->wnext) if (*pp == w) { *pp = w->wnext; break; }
    ne_wasm_ctx_free(w->ctx);
    JS_FreeContext(w->ctx);
    schedule_trim(500);
    /* the jsc stays allocated (tiny): pending jobs of the context may still reach a native */
}
/* stop a worker: its children first, then its ports/channels, timers, fetches and sockets; the
 * context is freed on the next loop turn (the worker may be the caller: self.close()) */
static void worker_kill(jsc *w) {
    if (w->dead) return;
    if (ne_debug()) fprintf(stderr, "[worker %ld] terminated\n", w->wid);
    for (jsc *c = WK; c; c = c->wnext) if (c->parent == w) worker_kill(c);
    long long dl = js_deadline;
    JS_FreeValue(w->ctx, call_global(w->ctx, "__ne_ctxShutdown", 0, NULL));
    js_deadline = dl;
    w->dead = 1;
    jsc_drop_io(w);
    lk_drop_ctx(w);
    loop_timer(0, worker_free_later, w, 0);
}
static void workers_of_page_kill(page_t *p) {
    for (jsc *w = WK; w; w = w->wnext) if (w->p == p && !w->dead) worker_kill(w);
}
/* workerNew(url, name, type) -> id; the caller (page or worker) is the parent */
FN(n_workerNew) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_ThrowTypeError(ctx, "no page");
    char *u = jstr(ctx, argv[0], NULL), *nm = jstr(ctx, argv[1], NULL), *ty = jstr(ctx, argv[2], NULL);
    long long dl = js_deadline;
    JSContext *wc = new_context(p, J(ctx), u, nm, !strcmp(ty, "module"));
    js_deadline = dl;
    free(u); free(nm); free(ty);
    return JS_NewInt64(ctx, J(wc)->wid);
}
/* workerPost(id, kind, data, ports): parent -> worker; the worker clones into its realm now */
FN(n_workerPost) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    jsc *w = worker_find((long)id);
    if (!w || w->dead || w->parent != J(ctx)) return JS_UNDEFINED;
    JSValue a[3] = {argv[1], argv[2], argc > 3 ? argv[3] : JS_UNDEFINED};
    return call_raw(w->ctx, "__ne_workerInbox", 3, a);
}
/* workerToParent(kind, data, ports): worker -> the context that created it */
FN(n_workerToParent) {
    UNUSED_ARGS;
    jsc *w = J(ctx);
    if (!w->worker || w->dead || !w->parent || w->parent->dead) return JS_UNDEFINED;
    JSValue a[4] = {JS_NewInt64(ctx, w->wid), argv[0], argv[1], argc > 2 ? argv[2] : JS_UNDEFINED};
    JSValue r = call_raw(w->parent->ctx, "__ne_workerEvent", 4, a);
    return r;
}
/* workerClose(id): terminate() from the parent; -1 = self.close() */
FN(n_workerClose) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    jsc *w = id < 0 ? J(ctx) : worker_find((long)id);
    if (!w || !w->worker || w->dead || (id >= 0 && w->parent != J(ctx))) return JS_UNDEFINED;
    if (id < 0 && w->parent && !w->parent->dead) {
        JSValue a[4] = {JS_NewInt64(ctx, w->wid), JS_NewString(ctx, "closed"), JS_UNDEFINED, JS_UNDEFINED};
        JSValue r = call_raw(w->parent->ctx, "__ne_workerEvent", 4, a);
        if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx));
        JS_FreeValue(ctx, r); JS_FreeValue(ctx, a[1]);
    }
    worker_kill(w);
    return JS_UNDEFINED;
}
/* the page's IndexedDB backend, shared with its workers */
FN(n_idbShared) {
    UNUSED_ARGS;
    page_t *p = P(ctx);
    if (!p || !p->js) return JS_ThrowTypeError(ctx, "InvalidStateError: no document");
    return call_raw(p->js, "__ne_idbBackend", 0, NULL);
}
/* BroadcastChannel: deliver to every same-origin context (pages and workers) */
FN(n_bcPost) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_UNDEFINED;
    char *o = url_origin(p->url);
    JSValue a[3] = {argv[0], argv[1], argv[2]};
    JSContext *targets[256]; int n = 0;
    for (page_t *q = ne_pages; q && n < 256; q = q->next) {
        if (!q->js || q->closed) continue;
        char *qo = url_origin(q->url);
        if (!strcmp(o, qo)) {
            targets[n++] = q->js;
            for (jsc *w = WK; w && n < 256; w = w->wnext) if (w->p == q && !w->dead) targets[n++] = w->ctx;
        }
        free(qo);
    }
    free(o);
    for (int i = 0; i < n; i++) {
        JSValue r = call_raw(targets[i], "__ne_bcDeliver", 3, a);
        if (JS_IsException(r)) report_exc(targets[i]);
        JS_FreeValue(targets[i], r);
    }
    return JS_UNDEFINED;
}
/* ---------------- Web Locks (navigator.locks) ----------------
 * One lock manager per origin for all of its contexts (pages and workers), kept here so no realm
 * holds another's objects. A context asks with its own request id; the grant, a steal and the
 * release go back to that context through __ne_lockGrant / __ne_lockStolen. A context that dies
 * (worker terminated, document unloaded) loses its locks and its queued requests. */
typedef struct lk { long id; jsc *j; char *origin, *name; int shared, held; } lk;
static lk *LK; static int nlk, clk;
static void lk_del(int i) { free(LK[i].origin); free(LK[i].name); memmove(LK + i, LK + i + 1, sizeof *LK * (size_t)(nlk - i - 1)); nlk--; }
static void lk_call(jsc *j, const char *fn, long id) {
    if (j->dead) return;
    JSValue a = JS_NewInt64(j->ctx, id);
    long long dl = js_deadline;
    JS_FreeValue(j->ctx, call_global(j->ctx, fn, 1, &a));
    js_deadline = dl;
}
static void lk_grant_pass(const char *origin, const char *name) {
    int hx = 0, hs = 0;
    for (int i = 0; i < nlk; i++) if (LK[i].held && !strcmp(LK[i].origin, origin) && !strcmp(LK[i].name, name)) { if (LK[i].shared) hs++; else hx++; }
    long ids[64]; jsc *js[64]; int n = 0;
    for (int i = 0; i < nlk && n < 64 && !hx; i++) {
        lk *e = &LK[i];
        if (e->held || strcmp(e->origin, origin) || strcmp(e->name, name)) continue;
        if (!e->shared && hs) break;
        e->held = 1;
        if (e->shared) hs++; else hx++;
        ids[n] = e->id; js[n] = e->j; n++;
    }
    for (int i = 0; i < n; i++) lk_call(js[i], "__ne_lockGrant", ids[i]);
}
static void lk_drop_ctx(jsc *j) {
    char *names[128], *origins[128]; int n = 0;
    for (int i = 0; i < nlk;) {
        if (LK[i].j != j) { i++; continue; }
        if (n < 128) { names[n] = LK[i].name; origins[n] = LK[i].origin; n++; LK[i].name = LK[i].origin = NULL; }
        lk_del(i);
    }
    for (int i = 0; i < n; i++) { lk_grant_pass(origins[i], names[i]); free(names[i]); free(origins[i]); }
}
/* lockRequest(id, name, shared, flag 0|1 ifAvailable|2 steal) -> false when ifAvailable and busy */
FN(n_lockRequest) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_FALSE;
    int64_t id; int32_t flag = 0;
    JS_ToInt64(ctx, &id, argv[0]); JS_ToInt32(ctx, &flag, argv[3]);
    char *name = jstr(ctx, argv[1], NULL), *origin = url_origin(p->url);
    int shared = JS_ToBool(ctx, argv[2]);
    if (flag == 2) {
        for (int i = 0; i < nlk;) {
            if (LK[i].held && !strcmp(LK[i].origin, origin) && !strcmp(LK[i].name, name)) { jsc *oj = LK[i].j; long oid = LK[i].id; lk_del(i); lk_call(oj, "__ne_lockStolen", oid); }
            else i++;
        }
    } else if (flag == 1) {
        int busy = 0;
        for (int i = 0; i < nlk && !busy; i++)
            if (!strcmp(LK[i].origin, origin) && !strcmp(LK[i].name, name) && (!LK[i].held || !shared || !LK[i].shared)) busy = 1;
        if (busy) { free(name); free(origin); return JS_FALSE; }
    }
    if (nlk == clk) { clk = clk ? clk * 2 : 16; LK = xrealloc(LK, sizeof *LK * (size_t)clk); }
    if (flag == 2) {   /* a steal is granted at once, ahead of the queue */
        memmove(LK + 1, LK, sizeof *LK * (size_t)nlk); nlk++;
        LK[0] = (lk){(long)id, J(ctx), origin, name, shared, 1};
        lk_call(J(ctx), "__ne_lockGrant", (long)id);
        return JS_TRUE;
    }
    LK[nlk++] = (lk){(long)id, J(ctx), origin, name, shared, 0};
    char *o2 = xstrdup(origin), *n2 = xstrdup(name);
    lk_grant_pass(o2, n2);
    free(o2); free(n2);
    return JS_TRUE;
}
FN(n_lockRelease) {
    UNUSED_ARGS;
    int64_t id; JS_ToInt64(ctx, &id, argv[0]);
    for (int i = 0; i < nlk; i++) if (LK[i].j == J(ctx) && LK[i].id == (long)id) {
        char *o = LK[i].origin, *n = LK[i].name;
        LK[i].origin = LK[i].name = NULL;
        lk_del(i);
        lk_grant_pass(o, n);
        free(o); free(n);
        break;
    }
    return JS_UNDEFINED;
}
FN(n_lockQuery) {
    UNUSED_ARGS;
    page_t *p = P(ctx); if (!p) return JS_NewString(ctx, "{\"held\":[],\"pending\":[]}");
    char *origin = url_origin(p->url);
    sbuf b = {0};
    for (int pass = 1; pass >= 0; pass--) {
        sb_puts(&b, pass ? "{\"held\":[" : "],\"pending\":[");
        int first = 1;
        for (int i = 0; i < nlk; i++) {
            if (LK[i].held != pass || strcmp(LK[i].origin, origin)) continue;
            if (!first) sb_putc(&b, ',');
            first = 0;
            sb_puts(&b, "{\"name\":"); sb_jstrz(&b, LK[i].name);
            sb_printf(&b, ",\"mode\":\"%s\",\"clientId\":\"%s%ld\"}", LK[i].shared ? "shared" : "exclusive", LK[i].j->worker ? "worker-" : "page-", LK[i].j->worker ? LK[i].j->wid : (long)LK[i].j->gen);
        }
    }
    sb_puts(&b, "]}");
    JSValue r = JS_NewStringLen(ctx, b.p, b.n);
    sb_free(&b); free(origin);
    return r;
}

static const JSCFunctionListEntry ne_funcs[] = {
    JS_CFUNC_DEF("log", 1, n_log), JS_CFUNC_DEF("emit", 3, n_emit), JS_CFUNC_DEF("has", 1, n_has), JS_CFUNC_DEF("reply", 3, n_reply),
    JS_CFUNC_DEF("setTimer", 2, n_setTimer), JS_CFUNC_DEF("clearTimer", 1, n_clearTimer),
    JS_CFUNC_DEF("fetch", 6, n_fetch), JS_CFUNC_DEF("abortFetch", 1, n_abortFetch), JS_CFUNC_DEF("fetchSync", 4, n_fetchSync),
    JS_CFUNC_DEF("wsOpen", 2, n_wsOpen), JS_CFUNC_DEF("wsSend", 2, n_wsSend), JS_CFUNC_DEF("wsClose", 3, n_wsClose),
    JS_CFUNC_DEF("parseHTML", 3, n_parseHTML), JS_CFUNC_DEF("cookie", 1, n_cookie), JS_CFUNC_DEF("setCookie", 2, n_setCookie),
    JS_CFUNC_DEF("storageLoad", 1, n_storageLoad), JS_CFUNC_DEF("storageSave", 2, n_storageSave),
    JS_CFUNC_DEF("sessionLoad", 0, n_sessionLoad), JS_CFUNC_DEF("sessionSave", 1, n_sessionSave),
    JS_CFUNC_DEF("navigate", 5, n_navigate), JS_CFUNC_DEF("pushState", 2, n_pushState), JS_CFUNC_DEF("historyGo", 1, n_historyGo),
    JS_CFUNC_DEF("historyLength", 0, n_histInfo),
    JS_CFUNC_DEF("evalScript", 3, n_evalScript), JS_CFUNC_DEF("now", 0, n_now), JS_CFUNC_DEF("random", 1, n_random),
    JS_CFUNC_DEF("title", 1, n_title), JS_CFUNC_DEF("loaded", 1, n_loaded), JS_CFUNC_DEF("digest", 2, n_digest), JS_CFUNC_DEF("hmac256", 2, n_hmac), JS_CFUNC_DEF("hmac", 3, n_hmacAny), JS_CFUNC_DEF("aes", 7, n_aes),
    JS_CFUNC_DEF("utf8Encode", 1, n_utf8Encode), JS_CFUNC_DEF("utf8Decode", 1, n_utf8Decode),
    JS_CFUNC_DEF("b64enc", 1, n_b64enc), JS_CFUNC_DEF("b64dec", 1, n_b64dec),
    JS_CFUNC_DEF("gc", 0, n_gc), JS_CFUNC_DEF("memory", 0, n_memory), JS_CFUNC_DEF("ua", 0, n_ua), JS_CFUNC_DEF("pageInfo", 0, n_pageInfo),
    JS_CFUNC_DEF("workerNew", 3, n_workerNew), JS_CFUNC_DEF("workerPost", 4, n_workerPost), JS_CFUNC_DEF("workerToParent", 3, n_workerToParent),
    JS_CFUNC_DEF("workerClose", 1, n_workerClose), JS_CFUNC_DEF("idbShared", 0, n_idbShared), JS_CFUNC_DEF("bcPost", 3, n_bcPost),
    JS_CFUNC_DEF("lockRequest", 4, n_lockRequest), JS_CFUNC_DEF("lockRelease", 1, n_lockRelease), JS_CFUNC_DEF("lockQuery", 0, n_lockQuery),
};

/* ---------------- modules ---------------- */
static JSModuleDef *mod_loader(JSContext *ctx, const char *name, void *op) {
    (void)op;
    page_t *p = P(ctx);
    ne_fetch_opts o = {0};
    o.method = "GET"; o.credentials = 1; o.rtype = "Script";
    o.jar = p ? page_jar(p) : NULL; o.ua = p ? page_ua(p) : NULL; o.referrer = p ? p->url : NULL;
    ne_resp r;
    if (net_fetch_sync(name, &o, &r, 30000) || r.status >= 400) {
        JS_ThrowReferenceError(ctx, "could not load module '%s'", name);
        resp_free(&r);
        return NULL;
    }
    if (ne_debug()) fprintf(stderr, "[module] %s (%zu bytes)\n", name, r.body_len);
    JSValue fn = JS_Eval(ctx, r.body, r.body_len, name, JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    resp_free(&r);
    if (JS_IsException(fn)) return NULL;
    JSModuleDef *m = JS_VALUE_GET_PTR(fn);
    JSValue meta = JS_GetImportMeta(ctx, m);
    JS_SetPropertyStr(ctx, meta, "url", JS_NewString(ctx, name));
    JS_FreeValue(ctx, meta);
    JS_FreeValue(ctx, fn);
    return m;
}
static char *mod_normalize(JSContext *ctx, const char *base, const char *name, void *op) {
    (void)op;
    page_t *p = P(ctx);
    jsc *j = J(ctx);
    const char *b = base && strstr(base, "://") ? base : j && j->worker && j->wurl ? j->wurl : p ? p->url : "";
    char *r = url_resolve(b, name);
    char *o = js_strdup(ctx, r);
    free(r);
    return o;
}

static void rejection(JSContext *ctx, JSValueConst promise, JSValueConst reason, bool handled, void *op) {
    (void)promise; (void)op;
    if (handled) return;
    JSValue a[1] = {JS_DupValue(ctx, reason)};
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue f = JS_GetPropertyStr(ctx, g, "__ne_unhandled");
    if (JS_IsFunction(ctx, f)) { JSValue r = JS_Call(ctx, f, g, 1, (JSValueConst *)a); if (JS_IsException(r)) JS_FreeValue(ctx, JS_GetException(ctx)); JS_FreeValue(ctx, r); }
    JS_FreeValue(ctx, f); JS_FreeValue(ctx, g); JS_FreeValue(ctx, a[0]);
}

extern int js_fn_source_max;   /* vendored QuickJS-ng patches, see native/vendor/quickjs/VENDOR.md */
extern int js_lazy_min, js_lazy_spill_fd;
/* Lazy compilation keeps the text of scripts with uncompiled functions. It goes to an unlinked
   file on disk (page cache: reclaimable, not process memory), read back with pread on a first
   call. Directory: SLIM_NATIVE_LAZY_SPILL (0 = keep it in memory), else the user-data-dir,
   else $XDG_CACHE_HOME/slimium or ~/.cache/slimium. tmpfs would only move it to RAM: skipped. */
static void lazy_spill_open(void) {
    const char *d = getenv("SLIM_NATIVE_LAZY_SPILL");
    char dir[PATH_MAX], path[PATH_MAX + 32];
    if (d && !strcmp(d, "0")) return;
    if (d && *d) snprintf(dir, sizeof dir, "%s", d);
    else if (ne_udd) snprintf(dir, sizeof dir, "%s", ne_udd);
    else if (getenv("XDG_CACHE_HOME") && *getenv("XDG_CACHE_HOME")) snprintf(dir, sizeof dir, "%s/slimium", getenv("XDG_CACHE_HOME"));
    else if (getenv("HOME")) snprintf(dir, sizeof dir, "%s/.cache/slimium", getenv("HOME"));
    else return;
    mkdir(dir, 0700);
    struct statfs sf;
    if (statfs(dir, &sf) == 0 && sf.f_type == TMPFS_MAGIC) return;
    snprintf(path, sizeof path, "%s/.native-js.XXXXXX", dir);
    int fd = mkostemp(path, O_CLOEXEC);
    if (fd < 0) return;
    unlink(path);
    js_lazy_spill_fd = fd;
}
void js_runtime_init(void) {
    const char *fs = getenv("SLIM_NATIVE_FN_SOURCE");
    js_fn_source_max = fs && *fs ? atoi(fs) : 256;
    const char *lz = getenv("SLIM_NATIVE_LAZY");
    js_lazy_min = lz && *lz ? atoi(lz) : 64;
    if (js_lazy_min >= 0) lazy_spill_open();
    rt = JS_NewRuntime();
    const char *b = getenv("SLIM_NATIVE_JS_BUDGET_MS");
    if (b && atoi(b) > 0) js_budget_ms = atoi(b);
    JS_SetMaxStackSize(rt, 4u << 20);
    JS_SetInterruptHandler(rt, interrupt, NULL);
    JS_SetModuleLoaderFunc(rt, mod_normalize, mod_loader, NULL);
    JS_SetHostPromiseRejectionTracker(rt, rejection, NULL);
}
size_t js_mem_used(void) { JSMemoryUsage m; JS_ComputeMemoryUsage(rt, &m); return (size_t)m.malloc_size; }
/* GC, then hand freed heap pages back to the kernel (glibc keeps them otherwise) */
void js_gc(void) {
    JS_RunGC(rt);
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}
/* idle collector: QuickJS frees most garbage by refcount, but cycles (closures, DOM trees,
 * module records) wait for the cycle collector, and glibc keeps freed pages; every few seconds,
 * when the heap grew by more than SLIM_NATIVE_GC_MB (default 8) since the last pass, collect and
 * trim. Measured on web.whatsapp.com: 97 -> 72 MB PSS. */
static size_t heap_after_gc;
static size_t heap_bytes(void) {
#ifdef __GLIBC__
    struct mallinfo2 mi = mallinfo2();
    return mi.uordblks + mi.hblkhd;
#else
    return js_mem_used();
#endif
}
static void gc_tick(void *ud, long id) {
    (void)ud; (void)id;
    static long gc_mb = -1;
    if (gc_mb < 0) { const char *e = getenv("SLIM_NATIVE_GC_MB"); gc_mb = e && *e ? atol(e) : 8; }
    size_t h = heap_bytes();
    static int dbg = -1;
    if (dbg < 0) { const char *e = getenv("SLIM_NATIVE_DEBUG"); dbg = e && *e && strcmp(e, "0"); }
    if (dbg) fprintf(stderr, "[gc] heap %zu KB, after-last-gc %zu KB\n", h >> 10, heap_after_gc >> 10);
    if (gc_mb > 0 && h > heap_after_gc + (size_t)gc_mb * 1048576) { js_gc(); heap_after_gc = heap_bytes(); }
    loop_timer(2500, gc_tick, NULL, 0);
}
void js_gc_start(void) { heap_after_gc = heap_bytes(); loop_timer(2500, gc_tick, NULL, 0); }
static long trim_timer;
static void trim_later(void *ud, long id) { (void)ud; (void)id; trim_timer = 0; js_gc(); heap_after_gc = heap_bytes(); }
static void schedule_trim(int ms) { if (trim_timer) loop_cancel(trim_timer); trim_timer = loop_timer(ms, trim_later, NULL, 0); }

/* dom.js is embedded as separate parts (build/native/dom_js.c); a document context runs
 * core+html+web+intl+idb+page+tail, a worker context core+web+intl+idb+worker+tail. Each bundle is
 * compiled once, on first use, and its bytecode reused for every later context. */
extern const char *const ne_js_part[];
extern const unsigned int ne_js_part_len[];
enum { JS_CORE, JS_HTML, JS_WEB, JS_INTL, JS_IDB, JS_PAGE, JS_WORKER, JS_TAIL };
static const int page_parts[] = {JS_CORE, JS_HTML, JS_WEB, JS_INTL, JS_IDB, JS_PAGE, JS_TAIL, -1};
static const int worker_parts[] = {JS_CORE, JS_WEB, JS_INTL, JS_IDB, JS_WORKER, JS_TAIL, -1};
static uint8_t *dom_bc[2]; static size_t dom_bc_len[2];

static JSValue load_bundle(JSContext *ctx, int worker) {
    if (dom_bc[worker]) return JS_ReadObject(ctx, dom_bc[worker], dom_bc_len[worker], JS_READ_OBJ_BYTECODE);
    const int *parts = worker ? worker_parts : page_parts;
    sbuf src = {0};
    for (int i = 0; parts[i] >= 0; i++) { sb_add(&src, ne_js_part[parts[i]], ne_js_part_len[parts[i]]); sb_putc(&src, '\n'); }
    int lazy = js_lazy_min; js_lazy_min = -1;   /* serialized below: no lazy stubs */
    JSValue fn = JS_Eval(ctx, src.p, src.n, worker ? "slimium-native:worker.js" : "slimium-native:dom.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
    js_lazy_min = lazy;
    sb_free(&src);
    if (JS_IsException(fn)) { report_exc(ctx); fprintf(stderr, "slimium-native: dom.js failed to compile\n"); exit(70); }
    dom_bc[worker] = JS_WriteObject(ctx, &dom_bc_len[worker], fn, JS_WRITE_OBJ_BYTECODE);
    return fn;
}

/* a document context for p, or (worker_of != NULL) a dedicated worker created by worker_of */
static JSContext *new_context(page_t *p, jsc *worker_of, const char *url, const char *name, int module) {
    JSContext *ctx = JS_NewContext(rt);
    jsc *j = calloc(1, sizeof *j);
    j->p = p; j->ctx = ctx;
    if (worker_of) {
        j->worker = 1; j->module = module; j->parent = worker_of; j->wid = ++wseq;
        j->wurl = xstrdup(url); j->wname = xstrdup(name ? name : "");
        j->gen = p->js_gen;
        j->wnext = WK; WK = j;
    } else j->gen = ++p->js_gen;
    JS_SetContextOpaque(ctx, j);
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue ne = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, ne, ne_funcs, (int)(sizeof ne_funcs / sizeof ne_funcs[0]));
    JS_DefinePropertyValueStr(ctx, g, "__ne", ne, JS_PROP_CONFIGURABLE);
    js_enter();
    JSValue r = JS_EvalFunction(ctx, load_bundle(ctx, worker_of != NULL));
    if (JS_IsException(r)) { report_exc(ctx); fprintf(stderr, "slimium-native: dom.js failed\n"); }
    JS_FreeValue(ctx, r);
    ne_wasm_install(ctx);
    if (worker_of) {
        /* SLIM_NATIVE_WORKER_INIT=1: also run the page's addScriptToEvaluateOnNewDocument scripts
         * in workers (debugging aid: e.g. hook an app's logger inside its workers) */
        const char *wi = getenv("SLIM_NATIVE_WORKER_INIT");
        JSValue a[5] = {JS_NewInt64(ctx, j->wid), JS_NewString(ctx, url), JS_NewString(ctx, j->wname), JS_NewString(ctx, module ? "module" : "classic"), JS_NewArray(ctx)};
        if (wi && *wi && strcmp(wi, "0")) for (int i = 0; i < p->ninit; i++) JS_SetPropertyUint32(ctx, a[4], (uint32_t)i, JS_NewString(ctx, p->init_scripts[i]));
        JS_FreeValue(ctx, call_global(ctx, "__ne_workerBoot", 5, a));
        for (int i = 0; i < 5; i++) JS_FreeValue(ctx, a[i]);
        if (ne_debug()) fprintf(stderr, "[worker %ld] new %s worker '%s' %s\n", j->wid, module ? "module" : "classic", j->wname, url);
    }
    JS_FreeValue(ctx, g);
    js_deadline = 0;
    return ctx;
}

/* forget everything a context started: timers, fetches, sockets */
static void jsc_drop_io(jsc *j) {
    loop_cancel_ud(j);
    net_abort_ud(j);
    ws_drop_ud(j);
    for (fmap **pp = &FM; *pp;) { if ((*pp)->j == j) { fmap *f = *pp; *pp = f->next; free(f); } else pp = &(*pp)->next; }
    for (int i = 0; i < ntm;) if (TMJ[i] == j) { TM[i] = TM[--ntm]; TMJ[i] = TMJ[ntm]; } else i++;
}

static void destroy_context(page_t *p) {
    if (!p->js) return;
    schedule_trim(500);
    JSContext *ctx = p->js;
    jsc *j = J(ctx);
    workers_of_page_kill(p);
    JS_FreeValue(ctx, call_global(ctx, "__ne_unload", 0, NULL));
    js_flush_jobs();
    j->dead = 1;
    jsc_drop_io(j);
    lk_drop_ctx(j);
    tok_fail_page(p, "Execution context was destroyed.");
    char b[160];
    snprintf(b, sizeof b, "{\"executionContextId\":%d,\"executionContextUniqueId\":\"%s.%d\"}", p->exec_id, p->id, p->exec_id);
    cdp_event_page(p, "Runtime", "Runtime.executionContextDestroyed", b);
    cdp_event_page(p, "Runtime", "Runtime.executionContextsCleared", "{}");
    ne_wasm_ctx_free(ctx);
    JS_FreeContext(ctx);
    p->js = NULL;
    /* the jsc stays allocated (tiny) so late callbacks see dead=1; freed at exit */
}

static void context_created(page_t *p) {
    p->exec_id++;
    sbuf b = {0};
    sb_printf(&b, "{\"context\":{\"id\":%d,\"origin\":", p->exec_id);
    char *o = url_origin(p->url); sb_jstrz(&b, o); free(o);
    sb_printf(&b, ",\"name\":\"\",\"uniqueId\":\"%s.%d\",\"auxData\":{\"isDefault\":true,\"type\":\"default\",\"frameId\":\"%s\"}}}", p->id, p->exec_id, p->id);
    cdp_event_page(p, "Runtime", "Runtime.executionContextCreated", b.p);
    sb_free(&b);
}

/* ---------------- pages ---------------- */
void ne_hexid(char out[33]) {
    uint8_t r[16]; sc_random(r, 16);
    for (int i = 0; i < 16; i++) snprintf(out + 2 * i, 3, "%02X", r[i]);
}

page_t *page_find(const char *id) {
    for (page_t *p = ne_pages; p; p = p->next) if (!strcasecmp(p->id, id)) return p;
    return NULL;
}
const char *page_ua(page_t *p) {
    static const char *env_ua;
    if (p && p->ua && *p->ua) return p->ua;
    if (!env_ua) { env_ua = getenv("SLIM_NATIVE_UA"); if (!env_ua || !*env_ua) env_ua = NE_DEFAULT_UA; }
    return env_ua;
}

static void hist_push(page_t *p, const char *url, int replace) {
    if (replace && p->nhist) { free(p->hist[p->hidx]); p->hist[p->hidx] = xstrdup(url); return; }
    for (int i = p->hidx + 1; i < p->nhist; i++) free(p->hist[i]);
    p->nhist = p->nhist ? p->hidx + 1 : 0;
    p->hist = xrealloc(p->hist, sizeof *p->hist * (size_t)(p->nhist + 1));
    p->hist[p->nhist++] = xstrdup(url);
    p->hidx = p->nhist - 1;
}

/* create the document context for url and boot dom.js with the response */
static void commit(page_t *p, const char *url, const char *body, size_t blen, const char *mime, int status, const char *headers) {
    destroy_context(p);
    free(p->url); p->url = xstrdup(url);
    free(p->title); p->title = xstrdup("");
    p->loading = 1;
    p->js = new_context(p, NULL, NULL, NULL, 0);
    context_created(p);
    sbuf b = {0};
    sb_printf(&b, "{\"frame\":{\"id\":\"%s\",\"loaderId\":\"%s\",\"url\":", p->id, p->loader);
    sb_jstrz(&b, url);
    char *o = url_origin(url);
    sb_puts(&b, ",\"domainAndRegistry\":\"\",\"securityOrigin\":"); sb_jstrz(&b, o);
    sb_puts(&b, ",\"mimeType\":"); sb_jstrz(&b, mime && *mime ? mime : "text/html");
    sb_puts(&b, ",\"secureContextType\":\"Secure\",\"crossOriginIsolatedContextType\":\"NotIsolated\",\"gatedAPIFeatures\":[]},\"type\":\"Navigation\"}");
    free(o);
    cdp_event_page(p, "Page", "Page.frameNavigated", b.p);
    sb_free(&b);
    cdp_targets_changed(p);
    /* reply to a pending Page.navigate */
    if (p->nav_conn) {
        char r[160];
        snprintf(r, sizeof r, "{\"frameId\":\"%s\",\"loaderId\":\"%s\"}", p->id, p->loader);
        cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, r);
        p->nav_conn = NULL;
    }
    JSContext *ctx = p->js;
    JSValue info = JS_NewObject(ctx);
    JS_SetPropertyStr(ctx, info, "url", JS_NewString(ctx, url));
    JS_SetPropertyStr(ctx, info, "body", JS_NewStringLen(ctx, body ? body : "", blen));
    JS_SetPropertyStr(ctx, info, "mime", JS_NewString(ctx, mime ? mime : "text/html"));
    JS_SetPropertyStr(ctx, info, "status", JS_NewInt32(ctx, status));
    JS_SetPropertyStr(ctx, info, "headers", JS_NewString(ctx, headers ? headers : ""));
    JSValue scripts = JS_NewArray(ctx);
    for (int i = 0; i < p->ninit; i++) JS_SetPropertyUint32(ctx, scripts, (uint32_t)i, JS_NewString(ctx, p->init_scripts[i]));
    JS_SetPropertyStr(ctx, info, "init", scripts);
    JS_FreeValue(ctx, call_global(ctx, "__ne_boot", 1, &info));
    JS_FreeValue(ctx, info);
    js_flush_jobs();
}

page_t *page_new(const char *ctx_id, const char *url) {
    page_t *p = calloc(1, sizeof *p);
    ne_hexid(p->id);
    snprintf(p->ctx_id, sizeof p->ctx_id, "%s", ctx_id ? ctx_id : "");
    p->vw = 1280; p->vh = 720; p->dpr = 1;
    p->url = xstrdup(url);
    p->title = xstrdup("");
    ne_hexid(p->loader);
    hist_push(p, url, 0);
    page_t **pp = &ne_pages;
    while (*pp) pp = &(*pp)->next;
    *pp = p;
    commit(p, url, "", 0, "text/html", 200, "");
    return p;
}

void page_close(page_t *p) {
    if (p->closed) return;
    p->closed = 1;
    if (p->nav_req) net_abort(p->nav_req);
    net_abort_ud(p);
    loop_cancel_ud(p);
    destroy_context(p);
    cdp_page_gone(p);
    for (page_t **pp = &ne_pages; *pp; pp = &(*pp)->next) if (*pp == p) { *pp = p->next; break; }
    tok_fail_page(p, "Target closed");
    for (int i = 0; i < p->nhist; i++) free(p->hist[i]);
    for (int i = 0; i < p->ninit; i++) free(p->init_scripts[i]);
    free(p->hist); free(p->init_scripts);
    free(p->url); free(p->title); free(p->ua); free(p->accept_lang); free(p->session_store);
    free(p);
}

void page_title_refresh(page_t *p) {
    if (!p->js) return;
    JSValue r = call_global(p->js, "__ne_title", 0, NULL);
    if (JS_IsString(r)) { free(p->title); p->title = jstr(p->js, r, NULL); }
    JS_FreeValue(p->js, r);
}

static void nav_done(void *ud, long h, ne_resp *r) {
    page_t *p = ud;
    if (p->nav_req != h && p->nav_req != -1) return;
    p->nav_req = 0;
    int nav_mode_pending = p->nav_mode;
    if (r->error) {
        if (p->nav_conn) {
            char b[400]; snprintf(b, sizeof b, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"errorText\":\"%s\"}", p->id, p->loader, r->error);
            cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, b);
            p->nav_conn = NULL;
        }
        /* like Chromium: an error document replaces the page */
        char *u = xstrdup(r->url);
        sbuf eb = {0};
        sb_puts(&eb, "<!doctype html><title>");
        sb_puts(&eb, u);
        sb_puts(&eb, "</title><body><h1>This site can't be reached</h1><p id=\"error\">");
        sb_puts(&eb, r->error);
        sb_puts(&eb, "</p>");
        hist_push(p, u, nav_mode_pending != 0);
        commit(p, u, eb.p, eb.n, "text/html", 0, "");
        sb_free(&eb); free(u);
        return;
    }
    if (r->status == 204 || r->status == 205) {
        if (p->nav_conn) {
            char b[200]; snprintf(b, sizeof b, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"errorText\":\"net::ERR_ABORTED\"}", p->id, p->loader);
            cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, b);
            p->nav_conn = NULL;
        }
        p->loading = 0;
        return;
    }
    if (nav_mode_pending != 2) hist_push(p, r->url, nav_mode_pending == 1);
    else if (p->hidx < p->nhist) { free(p->hist[p->hidx]); p->hist[p->hidx] = xstrdup(r->url); }
    commit(p, r->url, r->body, r->body_len, r->mime, r->status, r->headers);
}

void page_navigate(page_t *p, const char *url_in, const char *method, const char *body, size_t blen, const char *ctype, int mode) {
    char *url = url_resolve(p->url, url_in);
    if (!strncasecmp(url, "javascript:", 11)) {
        if (p->js) {
            char *code = xstrdup(url + 11);
            /* percent-decode */
            char *o = code;
            for (char *s = code; *s; s++) {
                if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) { char hx[3] = {s[1], s[2], 0}; *o++ = (char)strtol(hx, NULL, 16); s += 2; }
                else *o++ = *s;
            }
            *o = 0;
            js_enter();
            JSValue r = JS_Eval(p->js, code, strlen(code), "javascript:", JS_EVAL_TYPE_GLOBAL);
            if (JS_IsException(r)) report_exc(p->js);
            JS_FreeValue(p->js, r);
            js_flush_jobs();
            free(code);
        }
        if (p->nav_conn) { char b[120]; snprintf(b, sizeof b, "{\"frameId\":\"%s\"}", p->id); cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, b); p->nav_conn = NULL; }
        free(url);
        return;
    }
    /* same-document fragment navigation */
    const char *h1 = strchr(url, '#');
    size_t cl = strcspn(p->url, "#");
    if (h1 && mode != 2 && (!method || !strcasecmp(method, "GET")) && (size_t)(h1 - url) == cl && !strncmp(url, p->url, cl) && p->js) {
        hist_push(p, url, mode == 1);
        char *old = p->url;
        p->url = url;
        JSValue a[2] = {JS_NewString(p->js, old), JS_NewString(p->js, url)};
        JS_FreeValue(p->js, call_global(p->js, "__ne_hash", 2, a));
        JS_FreeValue(p->js, a[0]); JS_FreeValue(p->js, a[1]);
        free(old);
        js_flush_jobs();
        sbuf b = {0};
        sb_printf(&b, "{\"frameId\":\"%s\",\"url\":", p->id); sb_jstrz(&b, p->url); sb_puts(&b, ",\"navigationType\":\"fragment\"}");
        cdp_event_page(p, "Page", "Page.navigatedWithinDocument", b.p);
        sb_free(&b);
        if (p->nav_conn) { char r[120]; snprintf(r, sizeof r, "{\"frameId\":\"%s\"}", p->id); cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, r); p->nav_conn = NULL; }
        return;
    }
    if (p->nav_req) { net_abort(p->nav_req); p->nav_req = 0; }
    ne_hexid(p->loader);
    p->loading = 1;
    p->nav_mode = mode;
    char fs[120]; snprintf(fs, sizeof fs, "{\"frameId\":\"%s\"}", p->id);
    cdp_event_page(p, "Page", "Page.frameStartedLoading", fs);
    if (!strcmp(url, "about:blank") || !strncmp(url, "about:", 6)) {
        if (mode != 2) hist_push(p, url, mode == 1);
        commit(p, url, "", 0, "text/html", 200, "");
        free(url);
        return;
    }
    ne_fetch_opts o = {0};
    o.method = method && *method ? method : "GET";
    char hdr[300] = "";
    if (ctype && *ctype) snprintf(hdr, sizeof hdr, "Content-Type: %s\r\n", ctype);
    o.headers = hdr; o.body = body; o.body_len = blen;
    o.referrer = strncmp(p->url, "about:", 6) ? p->url : NULL;
    o.credentials = 1; o.jar = page_jar(p); o.ua = page_ua(p); o.net_owner = p; o.rtype = "Document";
    p->nav_req = -1;   /* a synchronous failure answers before the handle is known */
    long h = net_fetch(url, &o, nav_done, p);
    if (p->nav_req == -1) p->nav_req = h;
    free(url);
}

/* ---------------- page-scoped CDP ---------------- */
static void fwd_js(page_t *p, cdp_conn *c, const char *sid, long id, const char *method, const char *params) {
    if (!p->js) { cdp_reply_err(c, sid, id, -32000, "Cannot find default execution context"); return; }
    JSContext *ctx = p->js;
    long t = id >= 0 ? tok_new(p, c, sid, id) : -1;
    JSValue a[3] = {JS_NewString(ctx, method), JS_NewString(ctx, params), JS_NewInt64(ctx, t)};
    JSValue g = JS_GetGlobalObject(ctx);
    JSValue f = JS_GetPropertyStr(ctx, g, "__ne_cdp");
    js_enter();
    JSValue r = JS_IsFunction(ctx, f) ? JS_Call(ctx, f, g, 3, (JSValueConst *)a) : JS_ThrowTypeError(ctx, "no dispatcher");
    js_deadline = 0;
    for (int i = 0; i < 3; i++) JS_FreeValue(ctx, a[i]);
    JS_FreeValue(ctx, f); JS_FreeValue(ctx, g);
    if (JS_IsException(r)) {
        JSValue e = JS_GetException(ctx);
        JSValue msg = JS_GetPropertyStr(ctx, e, "message");
        char *m = jstr(ctx, JS_IsUndefined(msg) ? e : msg, NULL);
        JS_FreeValue(ctx, msg); JS_FreeValue(ctx, e);
        tok *tk = t >= 0 ? tok_take(t) : NULL;
        if (tk) {
            int code = strstr(m, "wasn't found") ? -32601 : -32000;
            cdp_reply_err(c, sid, id, code, m);
            free(tk);
        }
        free(m);
    } else if (JS_IsString(r)) {
        tok *tk = t >= 0 ? tok_take(t) : NULL;
        if (tk) { char *s = jstr(ctx, r, NULL); cdp_reply(c, sid, id, s); free(s); free(tk); }
    }
    /* undefined: JS answers later through __ne.reply(token) */
    JS_FreeValue(ctx, r);
    js_flush_jobs();
}

static int unsupported(cdp_conn *c, const char *sid, long id, const char *m, const char *why) {
    char e[300]; snprintf(e, sizeof e, "slimium-native: %s is not supported (%s)", m, why);
    cdp_reply_err(c, sid, id, -32000, e);
    return 1;
}

void page_cdp(page_t *p, cdp_conn *c, const char *sid, long id, const char *m, const char *params) {
    jv pr;
    if (json_parse(params, strlen(params), &pr)) { pr.p = "{}"; pr.n = 2; pr.t = J_OBJ; }
    sbuf b = {0};
    if (!strcmp(m, "Page.navigate")) {
        char *u = json_get_str(pr, "url");
        if (!u || !*u) { cdp_reply_err(c, sid, id, -32602, "Invalid parameters: url"); free(u); return; }
        char *abs = url_resolve(p->url, u);
        int ok = !strncmp(abs, "http://", 7) || !strncmp(abs, "https://", 8) || !strncmp(abs, "file://", 7) || !strncmp(abs, "data:", 5) ||
                 !strncmp(abs, "about:", 6) || !strncasecmp(abs, "javascript:", 11);
        if (!ok) {
            sb_printf(&b, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"errorText\":\"net::ERR_ABORTED\"}", p->id, p->loader);
            cdp_reply(c, sid, id, b.p);
        } else {
            if (p->nav_conn) {
                char r[200]; snprintf(r, sizeof r, "{\"frameId\":\"%s\",\"loaderId\":\"%s\",\"errorText\":\"net::ERR_ABORTED\"}", p->id, p->loader);
                cdp_reply(p->nav_conn, p->nav_sid, p->nav_msg, r);
            }
            p->nav_conn = c; snprintf(p->nav_sid, sizeof p->nav_sid, "%s", sid ? sid : ""); p->nav_msg = id;
            page_navigate(p, abs, "GET", NULL, 0, NULL, 0);
        }
        free(u); free(abs);
    } else if (!strcmp(m, "Page.reload")) {
        cdp_reply(c, sid, id, "{}");
        char *u = xstrdup(p->url);
        page_navigate(p, u, "GET", NULL, 0, NULL, 2);
        free(u);
    } else if (!strcmp(m, "Page.getNavigationHistory")) {
        sb_printf(&b, "{\"currentIndex\":%d,\"entries\":[", p->hidx);
        for (int i = 0; i < p->nhist; i++) {
            if (i) sb_putc(&b, ',');
            sb_printf(&b, "{\"id\":%d,\"url\":", i + 1); sb_jstrz(&b, p->hist[i]);
            sb_puts(&b, ",\"userTypedURL\":"); sb_jstrz(&b, p->hist[i]);
            sb_puts(&b, ",\"title\":"); sb_jstrz(&b, i == p->hidx && p->title ? p->title : "");
            sb_puts(&b, ",\"transitionType\":\"typed\"}");
        }
        sb_puts(&b, "]}");
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Page.navigateToHistoryEntry")) {
        int e = (int)json_get_num(pr, "entryId", 0) - 1;
        if (e < 0 || e >= p->nhist) cdp_reply_err(c, sid, id, -32602, "No entry with passed id");
        else {
            cdp_reply(c, sid, id, "{}");
            p->hidx = e;
            char *u = xstrdup(p->hist[e]);
            page_navigate(p, u, "GET", NULL, 0, NULL, 2);
            free(u);
        }
    } else if (!strcmp(m, "Page.resetNavigationHistory")) {
        for (int i = 0; i < p->nhist; i++) free(p->hist[i]);
        p->nhist = 0; p->hidx = 0;
        hist_push(p, p->url, 0);
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Page.getFrameTree") || !strcmp(m, "Page.getResourceTree")) {
        char *o = url_origin(p->url);
        sb_printf(&b, "{\"frameTree\":{\"frame\":{\"id\":\"%s\",\"loaderId\":\"%s\",\"url\":", p->id, p->loader);
        sb_jstrz(&b, p->url);
        sb_puts(&b, ",\"domainAndRegistry\":\"\",\"securityOrigin\":"); sb_jstrz(&b, o);
        sb_puts(&b, ",\"mimeType\":\"text/html\",\"secureContextType\":\"Secure\",\"crossOriginIsolatedContextType\":\"NotIsolated\",\"gatedAPIFeatures\":[]},\"childFrames\":[]");
        if (!strcmp(m, "Page.getResourceTree")) sb_puts(&b, ",\"resources\":[]");
        sb_puts(&b, "}}");
        free(o);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Page.addScriptToEvaluateOnNewDocument")) {
        char *s = json_get_str(pr, "source");
        p->init_scripts = xrealloc(p->init_scripts, sizeof *p->init_scripts * (size_t)(p->ninit + 1));
        p->init_scripts[p->ninit++] = s ? s : xstrdup("");
        sb_printf(&b, "{\"identifier\":\"%d\"}", p->ninit);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Page.removeScriptToEvaluateOnNewDocument")) {
        char *s = json_get_str(pr, "identifier");
        int k = s ? atoi(s) - 1 : -1;
        if (k >= 0 && k < p->ninit) { free(p->init_scripts[k]); p->init_scripts[k] = xstrdup(""); }
        free(s);
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Page.captureScreenshot") || !strcmp(m, "Page.printToPDF") || !strcmp(m, "Page.startScreencast") ||
               !strcmp(m, "Page.captureSnapshot") || !strcmp(m, "HeadlessExperimental.beginFrame")) {
        unsupported(c, sid, id, m, "no-render engine: there are no pixels; use text/html/snapshot");
    } else if (!strcmp(m, "Page.stopScreencast") || !strcmp(m, "Page.screencastFrameAck") || !strcmp(m, "Page.bringToFront") ||
               !strcmp(m, "Page.setLifecycleEventsEnabled") || !strcmp(m, "Page.setBypassCSP") || !strcmp(m, "Page.setInterceptFileChooserDialog") ||
               !strcmp(m, "Page.setAdBlockingEnabled") || !strcmp(m, "Page.setFontFamilies") || !strcmp(m, "Page.setFontSizes") ||
               !strcmp(m, "Page.setDownloadBehavior") || !strcmp(m, "Page.setRPHRegistrationMode") || !strcmp(m, "Page.setSPCTransactionMode") ||
               !strcmp(m, "Runtime.runIfWaitingForDebugger") || !strcmp(m, "Runtime.setAsyncCallStackDepth") || !strncmp(m, "Log.", 4) ||
               !strcmp(m, "Network.setCacheDisabled") || !strcmp(m, "Network.clearBrowserCache") || !strcmp(m, "Network.setBypassServiceWorker") ||
               !strcmp(m, "Network.setExtraHTTPHeaders") || !strcmp(m, "Network.setAttachDebugStack") || !strcmp(m, "Performance.enable") ||
               !strcmp(m, "Performance.disable") || !strcmp(m, "Inspector.enable") || !strcmp(m, "Security.enable") || !strcmp(m, "Security.setIgnoreCertificateErrors") ||
               !strcmp(m, "ServiceWorker.enable") || !strcmp(m, "Audits.enable") || !strcmp(m, "Autofill.enable") || !strcmp(m, "Autofill.setAddresses") ||
               !strcmp(m, "Debugger.enable") || !strcmp(m, "Debugger.disable") || !strcmp(m, "Debugger.setSkipAllPauses") ||
               !strcmp(m, "Overlay.enable") || !strcmp(m, "Overlay.disable") || !strncmp(m, "Overlay.", 8) || !strcmp(m, "CSS.enable") || !strcmp(m, "CSS.disable") ||
               !strcmp(m, "DOM.enable") || !strcmp(m, "DOM.disable") || !strcmp(m, "Accessibility.enable") || !strcmp(m, "Accessibility.disable") ||
               !strcmp(m, "Fetch.disable") || !strcmp(m, "DOMStorage.enable") || !strcmp(m, "DOMStorage.disable") || !strcmp(m, "Page.disable") ||
               !strcmp(m, "Page.setWebLifecycleState") || !strcmp(m, "Page.stopLoading") || !strcmp(m, "Page.setPrerenderingAllowed")) {
        if (!strcmp(m, "Page.stopLoading") && p->nav_req) { net_abort(p->nav_req); p->nav_req = 0; }
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Emulation.setUserAgentOverride") || !strcmp(m, "Network.setUserAgentOverride")) {
        char *ua = json_get_str(pr, "userAgent"), *al = json_get_str(pr, "acceptLanguage");
        free(p->ua); p->ua = ua && *ua ? ua : NULL;
        if (!p->ua) free(ua);
        if (al && *al) { free(p->accept_lang); p->accept_lang = al; } else free(al);
        fwd_js(p, c, sid, -1, m, params);
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Emulation.setDeviceMetricsOverride")) {
        int w = (int)json_get_num(pr, "width", 0), h = (int)json_get_num(pr, "height", 0);
        double d = json_get_num(pr, "deviceScaleFactor", 0);
        if (w > 0) p->vw = w;
        if (h > 0) p->vh = h;
        if (d > 0) p->dpr = d;
        fwd_js(p, c, sid, -1, m, params);
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Emulation.clearDeviceMetricsOverride")) {
        p->vw = 1280; p->vh = 720; p->dpr = 1;
        fwd_js(p, c, sid, -1, m, params);
        cdp_reply(c, sid, id, "{}");
    } else if (!strncmp(m, "Emulation.", 10)) {
        fwd_js(p, c, sid, -1, m, params);
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Network.setBlockedURLs")) {
        for (int i = 0; i < ne_nblocked; i++) free(ne_blocked[i]);
        free(ne_blocked); ne_blocked = NULL; ne_nblocked = 0;
        jv arr, u; size_t pos = 0;
        if (json_get(pr, "urls", &arr))
            while (json_next(arr, &pos, NULL, &u)) {
                ne_blocked = xrealloc(ne_blocked, sizeof *ne_blocked * (size_t)(ne_nblocked + 1));
                ne_blocked[ne_nblocked++] = json_str(u);
            }
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Network.emulateNetworkConditions") || !strcmp(m, "Network.emulateNetworkConditionsByRule")) {
        jv o; ne_offline = json_get(pr, "offline", &o) && json_bool(o);
        fwd_js(p, c, sid, -1, "Network.__online", ne_offline ? "{\"offline\":true}" : "{\"offline\":false}");
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Runtime.getHeapUsage")) {
        JSMemoryUsage mu; JS_ComputeMemoryUsage(rt, &mu);
        sb_printf(&b, "{\"usedSize\":%lld,\"totalSize\":%lld,\"embedderHeapUsedSize\":0,\"backingStorageSize\":0}", (long long)mu.memory_used_size, (long long)mu.malloc_size);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Performance.getMetrics")) {
        JSMemoryUsage mu; JS_ComputeMemoryUsage(rt, &mu);
        sb_printf(&b, "{\"metrics\":[{\"name\":\"Timestamp\",\"value\":%.3f},{\"name\":\"JSHeapUsedSize\",\"value\":%lld},{\"name\":\"JSHeapTotalSize\",\"value\":%lld}]}",
                  ne_now_hr() / 1000.0, (long long)mu.memory_used_size, (long long)mu.malloc_size);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Network.getResponseBody")) {
        unsupported(c, sid, id, m, "response bodies are not retained (lowest RAM); fetch the URL instead");
    } else if (!strncmp(m, "Fetch.", 6) || !strncmp(m, "Tracing.", 8) || !strncmp(m, "Profiler.", 9) || !strcmp(m, "DOM.setFileInputFiles") ||
               !strncmp(m, "Debugger.", 9) || !strncmp(m, "Animation.", 10) || !strncmp(m, "WebAuthn.", 9) || !strncmp(m, "Cast.", 5) ||
               !strncmp(m, "LayerTree.", 10) || !strncmp(m, "Media.", 6) || !strncmp(m, "BackgroundService.", 18)) {
        unsupported(c, sid, id, m, "not implemented in the native engine");
    } else {
        fwd_js(p, c, sid, id, m, params);
    }
    sb_free(&b);
}

void net_event(void *owner, const char *method, const char *params) {
    page_t *p = owner;
    for (page_t *x = ne_pages; x; x = x->next)
        if (x == p) { if (cdp_page_has(p, "Network")) cdp_event_page(p, "Network", method, params); return; }
}
