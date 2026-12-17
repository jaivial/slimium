/* slimium-native: a no-render automation engine (C11 core + vendored QuickJS-ng).
 * One process, one thread, one poll(2) loop: DevTools server, HTTP(S)/WebSocket client,
 * HTML parser, timers. The DOM and Web APIs are a JS layer (dom.js, compiled into the binary)
 * running on QuickJS; this header is the C side's shared contract. */
#ifndef NE_H
#define NE_H
#include <stddef.h>
#include <stdint.h>
#include "quickjs.h"
#include "../src/util.h"

#define NE_VERSION "0.1.0"
#define NE_PRODUCT "SlimiumNative/" NE_VERSION
#define NE_DEFAULT_UA "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/143.0.0.0 Safari/537.36"

/* ---- loop (ne_loop.c) ---- */
typedef void (*ne_io_cb)(void *ud, int fd, short revents);
typedef void (*ne_timer_cb)(void *ud, long id);
void loop_watch(int fd, short events, ne_io_cb cb, void *ud); /* replaces any watch on fd */
void loop_unwatch(int fd);
long loop_timer(int ms, ne_timer_cb cb, void *ud, long id); /* returns handle */
void loop_cancel(long handle);
void loop_cancel_ud(void *ud);   /* cancel every timer of ud */
int  loop_run_once(int max_ms);  /* one poll pass: 0 ok */
long long ne_now_ms(void);
double ne_now_hr(void);          /* ms with fraction, monotonic */
extern int ne_quit;

/* ---- TLS (ne_tls.c): libssl loaded with dlopen at first https use ---- */
typedef struct ne_tls ne_tls;
int  tls_available(void);
ne_tls *tls_new(int fd, const char *host);
int  tls_handshake(ne_tls *t);              /* 1 done, 0 want io (see tls_want), -1 err */
long tls_read(ne_tls *t, void *b, size_t n);   /* >0, 0 eof, -2 want io, -1 err */
long tls_write(ne_tls *t, const void *b, size_t n);
short tls_want(ne_tls *t);                  /* POLLIN/POLLOUT wanted after -2/0 */
int  tls_pending(ne_tls *t);
void tls_free(ne_tls *t);
const char *tls_error(void);
unsigned char *ne_aes(int mode, int enc, const unsigned char *key, size_t kl, const unsigned char *iv, size_t ivl,
                      const unsigned char *in, size_t n, const unsigned char *aad, size_t al, int taglen, size_t *outl, const char **err);
void ne_hmac(const char *alg, const unsigned char *k, size_t kl, const unsigned char *m, size_t ml, unsigned char *out, size_t *outl);

/* ---- URL ---- */
typedef struct {
    char scheme[16];
    char *host;      /* lowercase, no brackets */
    int port;        /* effective */
    char *path;      /* path + query, starts with '/' */
    int secure;
} ne_url;
int  url_parse(const char *u, ne_url *o);   /* http(s)/ws(s) only; 0 ok */
void url_free(ne_url *u);
char *url_resolve(const char *base, const char *rel); /* malloc */
char *url_origin(const char *u);                       /* malloc "scheme://host[:port]" */

/* ---- cookies (ne_net.c) ---- */
typedef struct ne_jar ne_jar;
ne_jar *jar_new(const char *file);   /* file may be NULL (in memory) */
void jar_free(ne_jar *j);
void jar_set(ne_jar *j, const char *url, const char *setcookie, int from_http);
char *jar_header(ne_jar *j, const char *url, int for_http); /* "a=b; c=d" (malloc, maybe "") */
void jar_json(ne_jar *j, const char *url_or_null, sbuf *out); /* CDP Cookie[] */
int  jar_set_cdp(ne_jar *j, const char *name, const char *value, const char *domain, const char *path,
                 double expires, int secure, int httponly, const char *samesite, const char *url);
void jar_delete(ne_jar *j, const char *name, const char *domain, const char *path, const char *url);
void jar_clear(ne_jar *j);
void jar_save(ne_jar *j);

/* ---- HTTP client ---- */
typedef struct ne_resp {
    int status;
    char *status_text;
    char *url;          /* final url after redirects */
    char *headers;      /* "Name: value\n" lines, as received */
    char *body; size_t body_len;
    char *error;        /* net::ERR_* when failed */
    char *mime;
    char remote_ip[64]; int remote_port;
    int redirects;
} ne_resp;
typedef void (*ne_fetch_cb)(void *ud, long handle, ne_resp *r);   /* r owned by callee only during cb */
typedef struct ne_fetch_opts {
    const char *method;
    const char *headers;    /* extra "Name: value\r\n" lines */
    const char *body; size_t body_len;
    const char *referrer;
    int no_redirect;        /* redirect: 'manual' */
    int credentials;        /* send/accept cookies */
    ne_jar *jar;
    const char *ua;
    void *net_owner;        /* page for Network.* events, or NULL */
    const char *rtype;      /* Document, Script, Fetch, XHR, ... */
} ne_fetch_opts;
long net_fetch(const char *url, const ne_fetch_opts *o, ne_fetch_cb cb, void *ud); /* handle */
void net_abort(long handle);
void net_abort_ud(void *ud);   /* silently drop every request of ud (no callback) */
int  net_fetch_sync(const char *url, const ne_fetch_opts *o, ne_resp *out, int timeout_ms);
void resp_free(ne_resp *r);
const char *hdr_get(const char *headers, const char *name, size_t *len); /* in "k: v\n" lines */
extern int ne_offline;
extern char **ne_blocked; extern int ne_nblocked;

/* ---- WebSocket client ---- */
typedef void (*ne_ws_cb)(void *ud, long id, int kind, const char *data, size_t n, int binary, int code);
enum { WS_OPEN = 1, WS_MSG, WS_CLOSE, WS_ERROR };
long ws_open(const char *url, const char *protocols, ne_jar *jar, const char *origin, const char *ua, ne_ws_cb cb, void *ud);
int  ws_send(long id, const void *data, size_t n, int binary);
void ws_close(long id, int code, const char *reason);
void ws_drop_ud(void *ud);

/* ---- HTML (ne_html.c) ---- */
typedef struct {
    void *ud;
    void (*open)(void *ud, const char *tag, size_t tl, const char **attrs, size_t *alens, int nattr, int ns);
    void (*close)(void *ud);
    void (*text)(void *ud, const char *s, size_t n);
    void (*comment)(void *ud, const char *s, size_t n);
    void (*doctype)(void *ud, const char *s, size_t n);
} html_sink;
/* fragment: context tag (lowercase) or NULL for a full document. */
void html_parse(const char *s, size_t n, const char *fragment_ctx, html_sink *k);

/* ---- pages & CDP (ne_cdp.c / ne_page.c) ---- */
typedef struct page page_t;
typedef struct cdp_conn cdp_conn;
struct page {
    char id[33];
    char ctx_id[33];        /* browserContextId ("" default) */
    char *url, *title;
    JSContext *js;
    int js_gen, exec_id;
    int loading;            /* 1 until load event */
    char loader[33];
    long nav_req;           /* in-flight navigation request */
    /* pending Page.navigate reply */
    cdp_conn *nav_conn; char nav_sid[40]; long nav_msg;
    char **hist; int nhist, hidx;
    char **init_scripts; int ninit;
    char *ua;               /* Emulation.setUserAgentOverride */
    char *accept_lang;
    int vw, vh; double dpr;
    char *session_store;    /* sessionStorage JSON per origin (page lifetime) */
    page_t *next;
    int closed;
    int lifecycle_frozen;
    int net_seq;
    int nav_mode;
};
extern page_t *ne_pages;
extern char *ne_udd;
extern int ne_port;

page_t *page_new(const char *ctx_id, const char *url);
void page_close(page_t *p);
page_t *page_find(const char *id);
void page_navigate(page_t *p, const char *url, const char *method, const char *body, size_t blen,
                   const char *ctype, int hist_mode /*0 push,1 replace,2 keep(index)*/);
/* dispatch a page-scoped CDP method; returns 1 if a reply was sent (or will be, via token) */
void page_cdp(page_t *p, cdp_conn *c, const char *sid, long msg_id, const char *method, const char *params_json);
void page_title_refresh(page_t *p);
ne_jar *page_jar(page_t *p);
const char *page_ua(page_t *p);
void js_runtime_init(void);
void js_runtime_free(void);
size_t js_mem_used(void);
void js_gc(void);
void js_gc_start(void);

/* CDP output (ne_cdp.c) */
void cdp_reply(cdp_conn *c, const char *sid, long id, const char *result_json);
void cdp_reply_err(cdp_conn *c, const char *sid, long id, int code, const char *msg);
void cdp_event_page(page_t *p, const char *domain_flag, const char *method, const char *params_json);
void cdp_event_browser(const char *method, const char *params_json);
int  cdp_page_has(page_t *p, const char *domain); /* any session with domain enabled */
int  cdp_conn_alive(cdp_conn *c);
void cdp_target_info(page_t *p, sbuf *b);
void cdp_targets_changed(page_t *p);
int  cdp_listen(int port);
void cdp_page_gone(page_t *p);

/* network event helpers for Network.* (ne_page.c) */
void net_event(void *owner, const char *method, const char *params_json);

/* misc */
void ne_hexid(char out[33]);
void sha1(const void *d, size_t n, unsigned char out[20]);
char *ne_storage_load(const char *origin);            /* localStorage JSON (malloc) */
void ne_storage_save(const char *origin, const char *json, size_t n);
/* WebAssembly (ne_wasm.c over wasm.c); hooks in ne_page.c */
void ne_wasm_install(JSContext *ctx);   /* lazy global accessor, per context */
void ne_wasm_ctx_free(JSContext *ctx);  /* before JS_FreeContext */
void **ne_js_slot(JSContext *ctx);      /* per-context pointer owned by ne_wasm.c (NULL if none) */
int  ne_js_interrupted(void);           /* the current JS task ran past SLIM_NATIVE_JS_BUDGET_MS */
extern const char ne_dom_js[];
extern const unsigned int ne_dom_js_len;

#endif
