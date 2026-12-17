/* DevTools server: HTTP discovery (/json/...), WebSocket transport, flatten sessions, Target and
 * Browser domains, cookie storage domains. Page-scoped methods go to page_cdp(). */
#include "ne.h"
#include "../src/b64.h"
#include "../src/json.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct sess {
    char id[33];
    cdp_conn *c;
    page_t *p;
    int page_on, rt_on, net_on, log_on;
    struct sess *next;
} sess;

struct cdp_conn {
    int fd;
    sbuf in, out; size_t off;
    int ws;            /* upgraded */
    page_t *direct;    /* /devtools/page/<id> */
    int discover;
    int dead;
    int dflags[4];     /* domain flags for direct page connections */
    cdp_conn *next;
};

static cdp_conn *conns;
static sess *sessions;
static int lfd = -1;
static char browser_id[33];
static char **ctxs; static int nctx;
page_t *ne_pages;

static void conn_io(void *ud, int fd, short re);

int cdp_conn_alive(cdp_conn *c) {
    for (cdp_conn *x = conns; x; x = x->next) if (x == c) return !c->dead;
    return 0;
}

static void conn_flush(cdp_conn *c) {
    while (c->off < c->out.n) {
        ssize_t w = write(c->fd, c->out.p + c->off, c->out.n - c->off);
        if (w > 0) { c->off += (size_t)w; continue; }
        if (w < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) { loop_watch(c->fd, POLLIN | POLLOUT, conn_io, c); return; }
        c->dead = 1;
        return;
    }
    sb_reset(&c->out); c->off = 0;
    if (!c->dead) loop_watch(c->fd, POLLIN, conn_io, c);
}

static void ws_send_text(cdp_conn *c, const char *s, size_t n) {
    if (c->dead) return;
    unsigned char h[10]; size_t hl = 2;
    h[0] = 0x81;
    if (n < 126) h[1] = (unsigned char)n;
    else if (n < 65536) { h[1] = 126; h[2] = (unsigned char)(n >> 8); h[3] = (unsigned char)n; hl = 4; }
    else { h[1] = 127; for (int i = 0; i < 8; i++) h[2 + i] = (unsigned char)((uint64_t)n >> (56 - 8 * i)); hl = 10; }
    sb_add(&c->out, h, hl);
    sb_add(&c->out, s, n);
    conn_flush(c);
}

static void send_msg(cdp_conn *c, const char *sid, sbuf *body) {
    /* body is the JSON object without the closing brace */
    if (sid && *sid) { sb_puts(body, ",\"sessionId\":\""); sb_puts(body, sid); sb_putc(body, '"'); }
    sb_putc(body, '}');
    ws_send_text(c, body->p, body->n);
}

void cdp_reply(cdp_conn *c, const char *sid, long id, const char *result_json) {
    if (!cdp_conn_alive(c)) return;
    sbuf b = {0};
    sb_printf(&b, "{\"id\":%ld,\"result\":%s", id, result_json && *result_json ? result_json : "{}");
    send_msg(c, sid, &b);
    sb_free(&b);
}
void cdp_reply_err(cdp_conn *c, const char *sid, long id, int code, const char *msg) {
    if (!cdp_conn_alive(c)) return;
    sbuf b = {0};
    sb_printf(&b, "{\"id\":%ld,\"error\":{\"code\":%d,\"message\":", id, code);
    sb_jstrz(&b, msg);
    sb_putc(&b, '}');
    send_msg(c, sid, &b);
    sb_free(&b);
}
static void event_to(cdp_conn *c, const char *sid, const char *method, const char *params) {
    sbuf b = {0};
    sb_puts(&b, "{\"method\":\""); sb_puts(&b, method); sb_puts(&b, "\",\"params\":");
    sb_puts(&b, params && *params ? params : "{}");
    send_msg(c, sid, &b);
    sb_free(&b);
}

static int flag_idx(const char *d) {
    if (!d) return -1;
    if (!strcmp(d, "Page")) return 0;
    if (!strcmp(d, "Runtime")) return 1;
    if (!strcmp(d, "Network")) return 2;
    if (!strcmp(d, "Log")) return 3;
    return -1;
}
static int sess_flag(sess *s, int i) { return i == 0 ? s->page_on : i == 1 ? s->rt_on : i == 2 ? s->net_on : i == 3 ? s->log_on : 1; }

void cdp_event_page(page_t *p, const char *dom, const char *method, const char *params) {
    int fi = flag_idx(dom);
    for (sess *s = sessions; s; s = s->next)
        if (s->p == p && !s->c->dead && (fi < 0 || sess_flag(s, fi))) event_to(s->c, s->id, method, params);
    for (cdp_conn *c = conns; c; c = c->next)
        if (c->direct == p && !c->dead && (fi < 0 || c->dflags[fi])) event_to(c, NULL, method, params);
}
int cdp_page_has(page_t *p, const char *dom) {
    int fi = flag_idx(dom);
    for (sess *s = sessions; s; s = s->next) if (s->p == p && sess_flag(s, fi)) return 1;
    for (cdp_conn *c = conns; c; c = c->next) if (c->direct == p && fi >= 0 && c->dflags[fi]) return 1;
    return 0;
}
void cdp_event_browser(const char *method, const char *params) {
    for (cdp_conn *c = conns; c; c = c->next) if (c->ws && !c->direct && !c->dead) event_to(c, NULL, method, params);
}

void cdp_target_info(page_t *p, sbuf *b) {
    int attached = 0;
    for (sess *s = sessions; s; s = s->next) if (s->p == p) attached = 1;
    sb_puts(b, "{\"targetId\":\""); sb_puts(b, p->id);
    sb_puts(b, "\",\"type\":\"page\",\"title\":"); sb_jstrz(b, p->title && *p->title ? p->title : p->url);
    sb_puts(b, ",\"url\":"); sb_jstrz(b, p->url);
    sb_printf(b, ",\"attached\":%s,\"canAccessOpener\":false,\"browserContextId\":\"%s\"}", attached ? "true" : "false", *p->ctx_id ? p->ctx_id : browser_id);
}

void cdp_targets_changed(page_t *p) {
    sbuf b = {0};
    sb_puts(&b, "{\"targetInfo\":"); cdp_target_info(p, &b); sb_putc(&b, '}');
    for (cdp_conn *c = conns; c; c = c->next) if (c->discover && !c->dead) event_to(c, NULL, "Target.targetInfoChanged", b.p);
    sb_free(&b);
}

static void announce_created(page_t *p) {
    sbuf b = {0};
    sb_puts(&b, "{\"targetInfo\":"); cdp_target_info(p, &b); sb_putc(&b, '}');
    for (cdp_conn *c = conns; c; c = c->next) if (c->discover && !c->dead) event_to(c, NULL, "Target.targetCreated", b.p);
    sb_free(&b);
}

static void sess_drop(sess *s, int notify) {
    for (sess **pp = &sessions; *pp; pp = &(*pp)->next)
        if (*pp == s) { *pp = s->next; break; }
    if (notify && !s->c->dead) {
        char pr[160];
        snprintf(pr, sizeof pr, "{\"sessionId\":\"%s\",\"targetId\":\"%s\"}", s->id, s->p->id);
        event_to(s->c, NULL, "Target.detachedFromTarget", pr);
    }
    free(s);
}

void cdp_page_gone(page_t *p) {
    for (sess *s = sessions, *nx; s; s = nx) { nx = s->next; if (s->p == p) sess_drop(s, 1); }
    for (cdp_conn *c = conns; c; c = c->next) if (c->direct == p) { c->direct = NULL; c->dead = 1; }
    char pr[80];
    snprintf(pr, sizeof pr, "{\"targetId\":\"%s\"}", p->id);
    for (cdp_conn *c = conns; c; c = c->next) if (c->discover && !c->dead) event_to(c, NULL, "Target.targetDestroyed", pr);
}

static void conn_free(cdp_conn *c) {
    for (sess *s = sessions, *nx; s; s = nx) { nx = s->next; if (s->c == c) sess_drop(s, 0); }
    loop_unwatch(c->fd);
    close(c->fd);
    for (cdp_conn **pp = &conns; *pp; pp = &(*pp)->next) if (*pp == c) { *pp = c->next; break; }
    sb_free(&c->in); sb_free(&c->out);
    free(c);
}

/* ---- HTTP discovery ---- */
static void http_reply(cdp_conn *c, int code, const char *ctype, const char *body) {
    sbuf b = {0};
    sb_printf(&b, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n\r\n%s",
              code, code == 200 ? "OK" : code == 404 ? "Not Found" : "Error", ctype, strlen(body), body);
    sb_add(&c->out, b.p, b.n);
    sb_free(&b);
    conn_flush(c);
    c->dead = 1;
}

static void page_json(page_t *p, sbuf *b) {
    sb_puts(b, "{\"description\":\"\",\"devtoolsFrontendUrl\":\"\",\"id\":\""); sb_puts(b, p->id);
    sb_puts(b, "\",\"title\":"); sb_jstrz(b, p->title && *p->title ? p->title : p->url);
    sb_puts(b, ",\"type\":\"page\",\"url\":"); sb_jstrz(b, p->url);
    sb_printf(b, ",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%d/devtools/page/%s\"}", ne_port, p->id);
}

static void version_json(sbuf *b) {
    sb_printf(b, "{\"Browser\":\"%s\",\"Protocol-Version\":\"1.3\",\"User-Agent\":\"%s\",\"V8-Version\":\"\",\"WebKit-Version\":\"\","
                 "\"JS-Engine\":\"QuickJS-ng 0.18.0\",\"webSocketDebuggerUrl\":\"ws://127.0.0.1:%d/devtools/browser/%s\"}",
              NE_PRODUCT, NE_DEFAULT_UA, ne_port, browser_id);
}

extern const char *ne_protocol_json(void);

static void url_decode(char *s) {
    char *o = s;
    for (; *s; s++) {
        if (*s == '%' && isxdigit((unsigned char)s[1]) && isxdigit((unsigned char)s[2])) { char h[3] = {s[1], s[2], 0}; *o++ = (char)strtol(h, NULL, 16); s += 2; }
        else *o++ = *s;
    }
    *o = 0;
}

static int handle_http(cdp_conn *c) {
    char *e = c->in.p ? strstr(c->in.p, "\r\n\r\n") : NULL;
    if (!e) return 0;
    char method[16] = "", path[2048] = "";
    sscanf(c->in.p, "%15s %2047s", method, path);
    char *hdrs = strstr(c->in.p, "\r\n");
    char *key = hdrs ? strcasestr(hdrs, "\r\nsec-websocket-key:") : NULL;
    if (key && key < e) {
        key += 20; while (*key == ' ') key++;
        size_t kl = strcspn(key, "\r\n");
        page_t *direct = NULL;
        if (!strncmp(path, "/devtools/page/", 15)) {
            direct = page_find(path + 15);
            if (!direct) { http_reply(c, 404, "text/plain", "No such target id"); return 1; }
        } else if (strncmp(path, "/devtools/browser", 17)) { http_reply(c, 404, "text/plain", "Unknown endpoint"); return 1; }
        char cat[128]; snprintf(cat, sizeof cat, "%.*s258EAFA5-E914-47DA-95CA-C5AB0DC85B11", (int)(kl < 60 ? kl : 60), key);
        unsigned char dg[20]; sha1(cat, strlen(cat), dg);
        char acc[40]; b64_encode(dg, 20, acc);
        sb_printf(&c->out, "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", acc);
        size_t hl = (size_t)(e - c->in.p) + 4;
        memmove(c->in.p, c->in.p + hl, c->in.n - hl);
        c->in.n -= hl;
        c->ws = 1;
        c->direct = direct;
        conn_flush(c);
        return 1;
    }
    sbuf b = {0};
    char *q = strchr(path, '?');
    if (q) *q++ = 0;
    if (!strcmp(path, "/json/version")) { version_json(&b); http_reply(c, 200, "application/json", b.p); }
    else if (!strcmp(path, "/json") || !strcmp(path, "/json/list")) {
        sb_putc(&b, '[');
        for (page_t *p = ne_pages; p; p = p->next) { if (b.n > 1) sb_putc(&b, ','); page_json(p, &b); }
        sb_putc(&b, ']');
        http_reply(c, 200, "application/json", b.p);
    } else if (!strcmp(path, "/json/new")) {
        char *u = q ? xstrdup(q) : xstrdup("about:blank");
        url_decode(u);
        page_t *p = page_new("", "about:blank");
        announce_created(p);
        if (strcmp(u, "about:blank")) page_navigate(p, u, "GET", NULL, 0, NULL, 1);
        free(u);
        page_json(p, &b);
        http_reply(c, 200, "application/json", b.p);
    } else if (!strncmp(path, "/json/close/", 12)) {
        page_t *p = page_find(path + 12);
        if (p) { page_close(p); http_reply(c, 200, "text/plain", "Target is closing"); }
        else http_reply(c, 404, "text/plain", "No such target id");
    } else if (!strncmp(path, "/json/activate/", 15)) {
        http_reply(c, page_find(path + 15) ? 200 : 404, "text/plain", page_find(path + 15) ? "Target activated" : "No such target id");
    } else if (!strcmp(path, "/json/protocol")) http_reply(c, 200, "application/json", ne_protocol_json());
    else http_reply(c, 404, "text/plain", "Unknown endpoint");
    sb_free(&b);
    return 1;
}

/* ---- browser-level methods ---- */
static page_t *sess_page(const char *sid, sess **out) {
    for (sess *s = sessions; s; s = s->next) if (!strcmp(s->id, sid)) { if (out) *out = s; return s->p; }
    return NULL;
}

static ne_jar *ctx_jar(const char *ctx);

static void browser_method(cdp_conn *c, const char *sid, long id, const char *m, jv params) {
    sbuf b = {0};
    if (!strcmp(m, "Browser.getVersion")) {
        sb_printf(&b, "{\"protocolVersion\":\"1.3\",\"product\":\"%s\",\"revision\":\"0\",\"userAgent\":\"%s\",\"jsVersion\":\"QuickJS-ng 0.18.0\"}", NE_PRODUCT, NE_DEFAULT_UA);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Browser.close")) {
        cdp_reply(c, sid, id, "{}");
        ne_quit = 1;
    } else if (!strcmp(m, "Browser.getWindowForTarget")) {
        cdp_reply(c, sid, id, "{\"windowId\":1,\"bounds\":{\"left\":0,\"top\":0,\"width\":1280,\"height\":720,\"windowState\":\"normal\"}}");
    } else if (!strncmp(m, "Browser.", 8) && (!strcmp(m + 8, "setDownloadBehavior") || !strcmp(m + 8, "grantPermissions") || !strcmp(m + 8, "resetPermissions") ||
               !strcmp(m + 8, "setWindowBounds") || !strcmp(m + 8, "setPermission") || !strcmp(m + 8, "crash"))) {
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Target.getTargets")) {
        sb_puts(&b, "{\"targetInfos\":[");
        for (page_t *p = ne_pages; p; p = p->next) { if (p != ne_pages) sb_putc(&b, ','); page_title_refresh(p); cdp_target_info(p, &b); }
        sb_puts(&b, "]}");
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Target.createTarget")) {
        char *u = json_get_str(params, "url"), *bc = json_get_str(params, "browserContextId");
        if (bc && !strcmp(bc, browser_id)) { free(bc); bc = NULL; }
        page_t *p = page_new(bc ? bc : "", "about:blank");
        announce_created(p);
        if (u && *u && strcmp(u, "about:blank")) page_navigate(p, u, "GET", NULL, 0, NULL, 1);   /* replaces the initial about:blank entry */
        sb_printf(&b, "{\"targetId\":\"%s\"}", p->id);
        cdp_reply(c, sid, id, b.p);
        free(u); free(bc);
    } else if (!strcmp(m, "Target.closeTarget")) {
        char *t = json_get_str(params, "targetId");
        page_t *p = t ? page_find(t) : NULL;
        free(t);
        if (!p) cdp_reply_err(c, sid, id, -32602, "No target with given id found");
        else { cdp_reply(c, sid, id, "{\"success\":true}"); page_close(p); }
    } else if (!strcmp(m, "Target.attachToTarget")) {
        char *t = json_get_str(params, "targetId");
        page_t *p = t ? page_find(t) : NULL;
        free(t);
        if (!p) { cdp_reply_err(c, sid, id, -32602, "No target with given id found"); sb_free(&b); return; }
        sess *s = calloc(1, sizeof *s);
        ne_hexid(s->id);
        s->c = c; s->p = p;
        s->next = sessions; sessions = s;
        sb_printf(&b, "{\"sessionId\":\"%s\"}", s->id);
        cdp_reply(c, sid, id, b.p);
        sb_reset(&b);
        sb_printf(&b, "{\"sessionId\":\"%s\",\"targetInfo\":", s->id); cdp_target_info(p, &b); sb_puts(&b, ",\"waitingForDebugger\":false}");
        event_to(c, NULL, "Target.attachedToTarget", b.p);
    } else if (!strcmp(m, "Target.detachFromTarget")) {
        char *s_ = json_get_str(params, "sessionId");
        sess *s = NULL;
        if (s_ ? sess_page(s_, &s) != NULL : (sid && sess_page(sid, &s) != NULL)) { cdp_reply(c, sid, id, "{}"); sess_drop(s, 1); }
        else cdp_reply_err(c, sid, id, -32602, "No session with given id");
        free(s_);
    } else if (!strcmp(m, "Target.setDiscoverTargets")) {
        jv d; c->discover = json_get(params, "discover", &d) && json_bool(d);
        cdp_reply(c, sid, id, "{}");
        if (c->discover) for (page_t *p = ne_pages; p; p = p->next) {
            sbuf e = {0}; sb_puts(&e, "{\"targetInfo\":"); cdp_target_info(p, &e); sb_putc(&e, '}');
            event_to(c, NULL, "Target.targetCreated", e.p); sb_free(&e);
        }
    } else if (!strcmp(m, "Target.setAutoAttach") || !strcmp(m, "Target.activateTarget") || !strcmp(m, "Target.setRemoteLocations")) {
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "Target.getTargetInfo")) {
        char *t = json_get_str(params, "targetId");
        page_t *p = t ? page_find(t) : (sid ? sess_page(sid, NULL) : (c->direct ? c->direct : NULL));
        if (p) { sb_puts(&b, "{\"targetInfo\":"); page_title_refresh(p); cdp_target_info(p, &b); sb_putc(&b, '}'); }
        else if (!t) sb_printf(&b, "{\"targetInfo\":{\"targetId\":\"%s\",\"type\":\"browser\",\"title\":\"\",\"url\":\"\",\"attached\":true,\"canAccessOpener\":false}}", browser_id);
        if (b.p) cdp_reply(c, sid, id, b.p); else cdp_reply_err(c, sid, id, -32602, "No target with given id found");
        free(t);
    } else if (!strcmp(m, "Target.createBrowserContext")) {
        char nid[33]; ne_hexid(nid);
        ctxs = xrealloc(ctxs, sizeof *ctxs * (size_t)(nctx + 1));
        ctxs[nctx++] = xstrdup(nid);
        sb_printf(&b, "{\"browserContextId\":\"%s\"}", nid);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Target.disposeBrowserContext")) {
        char *bc = json_get_str(params, "browserContextId");
        int found = 0;
        for (int i = 0; bc && i < nctx; i++) if (!strcmp(ctxs[i], bc)) { found = 1; free(ctxs[i]); ctxs[i] = ctxs[--nctx]; break; }
        if (found) {
            for (page_t *p = ne_pages, *nx; p; p = nx) { nx = p->next; if (!strcmp(p->ctx_id, bc)) page_close(p); }
            cdp_reply(c, sid, id, "{}");
        } else cdp_reply_err(c, sid, id, -32602, "Failed to find context with id");
        free(bc);
    } else if (!strcmp(m, "Target.getBrowserContexts")) {
        sb_puts(&b, "{\"browserContextIds\":[");
        for (int i = 0; i < nctx; i++) { if (i) sb_putc(&b, ','); sb_printf(&b, "\"%s\"", ctxs[i]); }
        sb_printf(&b, "],\"defaultBrowserContextId\":\"%s\"}", browser_id);
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Storage.getCookies") || !strcmp(m, "Network.getAllCookies")) {
        char *bc = json_get_str(params, "browserContextId");
        sb_puts(&b, "{\"cookies\":"); jar_json(ctx_jar(bc && strcmp(bc, browser_id) ? bc : ""), NULL, &b); sb_putc(&b, '}');
        cdp_reply(c, sid, id, b.p);
        free(bc);
    } else if (!strcmp(m, "Storage.setCookies") || !strcmp(m, "Network.setCookies") || !strcmp(m, "Network.setCookie")) {
        char *bc = json_get_str(params, "browserContextId");
        page_t *sp = sid ? sess_page(sid, NULL) : c->direct;
        ne_jar *j = ctx_jar(bc && strcmp(bc, browser_id) ? bc : sp ? sp->ctx_id : "");
        jv arr, ck; size_t pos = 0; int bad = 0;
        int single = !strcmp(m, "Network.setCookie");
        if (single) { arr = params; }
        else if (!json_get(params, "cookies", &arr)) { cdp_reply_err(c, sid, id, -32602, "Invalid parameters: cookies"); free(bc); sb_free(&b); return; }
        while (single ? (pos++ == 0 && (ck = arr, 1)) : json_next(arr, &pos, NULL, &ck)) {
            char *n = json_get_str(ck, "name"), *v = json_get_str(ck, "value"), *d = json_get_str(ck, "domain"), *pth = json_get_str(ck, "path"),
                 *ss = json_get_str(ck, "sameSite"), *u = json_get_str(ck, "url");
            jv x;
            int sec = json_get(ck, "secure", &x) && json_bool(x), ho = json_get(ck, "httpOnly", &x) && json_bool(x);
            double exp = json_get_num(ck, "expires", -1);
            if (!n || jar_set_cdp(j, n, v, d, pth, exp, sec, ho, ss, u ? u : sp ? sp->url : NULL)) bad = 1;
            free(n); free(v); free(d); free(pth); free(ss); free(u);
        }
        if (bad && !single) cdp_reply_err(c, sid, id, -32602, "Invalid cookie fields (need domain or url)");
        else cdp_reply(c, sid, id, single ? (bad ? "{\"success\":false}" : "{\"success\":true}") : "{}");
        free(bc);
    } else if (!strcmp(m, "Storage.clearCookies") || !strcmp(m, "Network.clearBrowserCookies")) {
        char *bc = json_get_str(params, "browserContextId");
        jar_clear(ctx_jar(bc && strcmp(bc, browser_id) ? bc : ""));
        cdp_reply(c, sid, id, "{}");
        free(bc);
    } else if (!strcmp(m, "Network.deleteCookies")) {
        char *n = json_get_str(params, "name"), *d = json_get_str(params, "domain"), *pth = json_get_str(params, "path"), *u = json_get_str(params, "url");
        page_t *sp = sid ? sess_page(sid, NULL) : c->direct;
        if (n) jar_delete(ctx_jar(sp ? sp->ctx_id : ""), n, d, pth, u);
        cdp_reply(c, sid, id, "{}");
        free(n); free(d); free(pth); free(u);
    } else if (!strcmp(m, "Network.getCookies")) {
        page_t *sp = sid ? sess_page(sid, NULL) : c->direct;
        jv urls, u; size_t pos = 0;
        sb_puts(&b, "{\"cookies\":");
        ne_jar *j = ctx_jar(sp ? sp->ctx_id : "");
        if (json_get(params, "urls", &urls) && json_next(urls, &pos, NULL, &u)) { char *us = json_str(u); jar_json(j, us, &b); free(us); }
        else jar_json(j, sp ? sp->url : NULL, &b);
        sb_putc(&b, '}');
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Storage.clearDataForOrigin")) {
        char *o = json_get_str(params, "origin"), *types = json_get_str(params, "storageTypes");
        if (o && (!types || strstr(types, "local_storage") || strstr(types, "all"))) ne_storage_save(o, "{}", 2);
        if (o && types && (strstr(types, "cookies") || strstr(types, "all"))) {
            ne_url u;
            if (url_parse(o, &u) == 0) {
                ne_jar *j = ctx_jar("");
                sbuf all = {0}; jar_json(j, o, &all);
                jv arr, ck; size_t pos = 0;
                if (json_parse(all.p, all.n, &arr) == 0)
                    while (json_next(arr, &pos, NULL, &ck)) { char *n = json_get_str(ck, "name"); if (n) jar_delete(j, n, NULL, NULL, o); free(n); }
                sb_free(&all); url_free(&u);
            }
        }
        cdp_reply(c, sid, id, "{}");
        free(o); free(types);
    } else if (!strcmp(m, "HeapProfiler.collectGarbage") || !strcmp(m, "Memory.simulatePressureNotification") || !strcmp(m, "Memory.forciblyPurgeJavaScriptMemory")) {
        js_gc();
        cdp_reply(c, sid, id, "{}");
    } else if (!strcmp(m, "SystemInfo.getProcessInfo")) {
        sb_printf(&b, "{\"processInfo\":[{\"type\":\"browser\",\"id\":%d,\"cpuTime\":0}]}", (int)getpid());
        cdp_reply(c, sid, id, b.p);
    } else if (!strcmp(m, "Schema.getDomains")) {
        cdp_reply(c, sid, id, "{\"domains\":[{\"name\":\"Browser\",\"version\":\"1.3\"},{\"name\":\"Target\",\"version\":\"1.3\"},{\"name\":\"Page\",\"version\":\"1.3\"},{\"name\":\"Runtime\",\"version\":\"1.3\"},{\"name\":\"Network\",\"version\":\"1.3\"},{\"name\":\"Input\",\"version\":\"1.3\"},{\"name\":\"DOM\",\"version\":\"1.3\"},{\"name\":\"Storage\",\"version\":\"1.3\"},{\"name\":\"Emulation\",\"version\":\"1.3\"}]}");
    } else {
        char e[200]; snprintf(e, sizeof e, "'%s' wasn't found (slimium-native: not supported at browser level)", m);
        cdp_reply_err(c, sid, id, -32601, e);
    }
    sb_free(&b);
}

/* cookie jars per browser context ("" = default, persisted in the user data dir) */
typedef struct { char id[33]; ne_jar *j; } jar_ent;
static jar_ent *jars; static int njars;
static ne_jar *ctx_jar(const char *ctx) {
    if (!ctx) ctx = "";
    for (int i = 0; i < njars; i++) if (!strcmp(jars[i].id, ctx)) return jars[i].j;
    jars = xrealloc(jars, sizeof *jars * (size_t)(njars + 1));
    snprintf(jars[njars].id, sizeof jars[njars].id, "%s", ctx);
    char path[4200];
    if (!*ctx && ne_udd) snprintf(path, sizeof path, "%s/cookies.tsv", ne_udd);
    jars[njars].j = jar_new(!*ctx && ne_udd ? path : NULL);
    return jars[njars++].j;
}
ne_jar *page_jar(page_t *p) { return ctx_jar(p ? p->ctx_id : ""); }

static void dispatch(cdp_conn *c, const char *msg, size_t n) {
    jv root, v, params;
    if (json_parse(msg, n, &root)) { cdp_reply_err(c, NULL, 0, -32700, "Message must be a valid JSON"); return; }
    long id = json_get(root, "id", &v) ? (long)json_int(v, 0) : 0;
    char *method = json_get_str(root, "method"), *sid = json_get_str(root, "sessionId");
    if (!json_get(root, "params", &params)) { params.p = "{}"; params.n = 2; params.t = J_OBJ; }
    if (!method) { cdp_reply_err(c, sid, id, -32600, "Message must have string 'method' property"); free(sid); return; }
    page_t *p = NULL; sess *s = NULL;
    if (sid && *sid) {
        p = sess_page(sid, &s);
        if (!p) { char e[120]; snprintf(e, sizeof e, "Session with given id not found."); cdp_reply_err(c, sid, id, -32001, e); free(method); free(sid); return; }
    } else p = c->direct;
    int is_browser = !strncmp(method, "Target.", 7) || !strncmp(method, "Browser.", 8) || !strncmp(method, "Storage.", 8) || !strncmp(method, "SystemInfo.", 11) ||
                     !strncmp(method, "HeapProfiler.collectGarbage", 27) || !strncmp(method, "Memory.", 7) || !strcmp(method, "Schema.getDomains") ||
                     !strcmp(method, "Network.getAllCookies") || !strcmp(method, "Network.setCookies") || !strcmp(method, "Network.setCookie") ||
                     !strcmp(method, "Network.clearBrowserCookies") || !strcmp(method, "Network.deleteCookies") || !strcmp(method, "Network.getCookies");
    if (is_browser || !p) {
        if (!is_browser) { char e[200]; snprintf(e, sizeof e, "'%s' wasn't found", method); cdp_reply_err(c, sid, id, -32601, e); }
        else browser_method(c, sid, id, method, params);
        free(method); free(sid);
        return;
    }
    /* domain enable flags */
    int *flags[4] = {NULL, NULL, NULL, NULL};
    if (s) { flags[0] = &s->page_on; flags[1] = &s->rt_on; flags[2] = &s->net_on; flags[3] = &s->log_on; }
    else for (int i = 0; i < 4; i++) flags[i] = &c->dflags[i];
    const char *dot = strchr(method, '.');
    if (dot && (!strcmp(dot, ".enable") || !strcmp(dot, ".disable"))) {
        char dom[32]; snprintf(dom, sizeof dom, "%.*s", (int)(dot - method), method);
        int fi = flag_idx(dom);
        if (fi >= 0) {
            int on = !strcmp(dot, ".enable");
            int was = *flags[fi];
            *flags[fi] = on;
            if (fi == 1 && on && !was) {
                cdp_reply(c, sid, id, "{}");
                /* report the current context to this session only */
                sbuf b = {0};
                sb_printf(&b, "{\"context\":{\"id\":%d,\"origin\":", p->exec_id);
                char *o = url_origin(p->url); sb_jstrz(&b, o); free(o);
                sb_printf(&b, ",\"name\":\"\",\"uniqueId\":\"%s.%d\",\"auxData\":{\"isDefault\":true,\"type\":\"default\",\"frameId\":\"%s\"}}}", p->id, p->exec_id, p->id);
                event_to(c, sid, "Runtime.executionContextCreated", b.p);
                sb_free(&b);
                page_cdp(p, c, sid, -1, "Runtime.__replayConsole", "{}");
                free(method); free(sid);
                return;
            }
            cdp_reply(c, sid, id, "{}");
            free(method); free(sid);
            return;
        }
    }
    char *pj = xstrndup(params.p, params.n);
    page_cdp(p, c, sid, id, method, pj);
    free(pj); free(method); free(sid);
}

static void ws_input(cdp_conn *c) {
    for (;;) {
        unsigned char *b = (unsigned char *)c->in.p;
        size_t n = c->in.n;
        if (n < 2) return;
        int op = b[0] & 15, masked = b[1] & 0x80;
        uint64_t len = b[1] & 127; size_t hl = 2;
        if (len == 126) { if (n < 4) return; len = (uint64_t)b[2] << 8 | b[3]; hl = 4; }
        else if (len == 127) { if (n < 10) return; len = 0; for (int i = 0; i < 8; i++) len = len << 8 | b[2 + i]; hl = 10; }
        if (masked) hl += 4;
        if (n < hl + len) return;
        unsigned char *p = b + hl;
        if (masked) for (uint64_t i = 0; i < len; i++) p[i] ^= b[hl - 4 + (i & 3)];
        if (op == 8) { c->dead = 1; return; }
        if (op == 9) {
            unsigned char h[2] = {0x8A, (unsigned char)(len < 126 ? len : 0)};
            sb_add(&c->out, h, 2); if (len < 126) sb_add(&c->out, p, (size_t)len); conn_flush(c);
        } else if (op == 1 || op == 2 || op == 0) {
            /* CDP clients send unfragmented text frames */
            char save = (char)p[len];
            p[len] = 0;
            char *m = xstrndup((char *)p, (size_t)len);
            p[len] = (unsigned char)save;
            size_t consumed = hl + (size_t)len;
            memmove(c->in.p, c->in.p + consumed, c->in.n - consumed);
            c->in.n -= consumed;
            dispatch(c, m, strlen(m));
            free(m);
            if (c->dead || !cdp_conn_alive(c)) return;
            continue;
        }
        size_t consumed = hl + (size_t)len;
        memmove(c->in.p, c->in.p + consumed, c->in.n - consumed);
        c->in.n -= consumed;
    }
}

static void conn_io(void *ud, int fd, short re) {
    (void)fd;
    cdp_conn *c = ud;
    if (re & POLLOUT) conn_flush(c);
    if (re & (POLLIN | POLLHUP | POLLERR)) {
        for (;;) {
            sb_reserve(&c->in, 65536);
            ssize_t k = read(c->fd, c->in.p + c->in.n, c->in.cap - c->in.n - 1);
            if (k > 0) { c->in.n += (size_t)k; c->in.p[c->in.n] = 0; if ((size_t)k < 65536) break; continue; }
            if (k == 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) c->dead = 1;
            break;
        }
        if (!c->dead) { if (!c->ws) handle_http(c); if (c->ws && !c->dead) ws_input(c); }
    }
    if (c->dead && c->off >= c->out.n) conn_free(c);
    else if (c->dead) loop_watch(c->fd, POLLOUT, conn_io, c);
}

static void accept_io(void *ud, int fd, short re) {
    (void)ud; (void)re;
    for (;;) {
        int cfd = accept4(fd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
        if (cfd < 0) return;
        cdp_conn *c = calloc(1, sizeof *c);
        c->fd = cfd;
        c->next = conns; conns = c;
        loop_watch(cfd, POLLIN, conn_io, c);
    }
}

int cdp_listen(int port) {
    ne_hexid(browser_id);
    lfd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (lfd < 0) return -1;
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(lfd, (struct sockaddr *)&a, sizeof a) || listen(lfd, 64)) { close(lfd); lfd = -1; return -1; }
    if (!port) { socklen_t al = sizeof a; getsockname(lfd, (struct sockaddr *)&a, &al); }
    ne_port = ntohs(a.sin_port);
    loop_watch(lfd, POLLIN, accept_io, NULL);
    return 0;
}
