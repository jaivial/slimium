/* `ask`: hand a step to a person through a one-off link, then let the agent block until it is done.
 *
 *   ask login DOMAIN [--reason R]   form for a username + password -> stored in the vault
 *   ask otp DOMAIN [--reason R]     form for a one-time code -> handed to `ask wait` once
 *   ask live [--reason R]           live view of the current tab with click/scroll/type control
 *                                   (a captcha, "confirm it's you"); the person presses Done
 *   ask wait ID [--timeout-s S] [--fill SEL] [--submit]
 *   ask list | ask cancel ID
 *
 * Each request is served by its own small background process (`ask serve ID`, single-threaded,
 * one connection at a time) on 127.0.0.1 (SLIM_ASK_BIND / --bind to reach it from a phone on the
 * LAN or a tailnet; SLIM_ASK_PUBLIC_URL to print a proxied URL). The URL carries a random 128-bit
 * token; 20 bad tokens end the server. It exits when answered, cancelled or after --ttl.
 * Answers live in the state dir (tmpfs, 0600); an OTP answer is deleted when collected. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cmd.h"
#include "crypto.h"
#include "b64.h"
#include <arpa/inet.h>
#include <ctype.h>
#include <dirent.h>
#include <sys/wait.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int slim_vault_put_creds(const char *items, size_t n, char *idout, size_t idn);
int slim_vault_unlocked(void);

/* ---- request records: <state>/ask/<id>.json ---- */
static int ask_dir(char *p, size_t n) {
    char d[3072];
    if (state_dir(d, sizeof d)) return -1;
    snprintf(p, n, "%s/ask", d);
    if (mkdir_p(p, 0700)) return -1;
    chmod(p, 0700);
    return 0;
}
static int ask_file(const char *id, const char *ext, char *p, size_t n) {
    char d[3200];
    if (ask_dir(d, sizeof d)) return -1;
    snprintf(p, n, "%s/%s.%s", d, id, ext);
    return 0;
}
static int valid_id(const char *s) {
    if (!s || strlen(s) < 4 || strlen(s) > 40) return 0;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && *s != '-') return 0;
    return 1;
}
typedef struct {
    char id[48], kind[8], domain[256], reason[512], status[16], url[600], token[40];
    long long expires; int pid;
} ask_req;

static int req_load(const char *id, ask_req *r) {
    char p[3400], *d; size_t n;
    memset(r, 0, sizeof *r);
    if (!valid_id(id) || ask_file(id, "json", p, sizeof p) || read_file(p, &d, &n, 1 << 16)) return slim_seterr("no ask request %s", id ? id : "");
    jv o;
    if (json_parse(d, n, &o)) { free(d); return slim_seterr("ask request %s is corrupt", id); }
    char *f;
#define GETS(k, dst) if ((f = json_get_str(o, k))) { snprintf(dst, sizeof dst, "%s", f); free(f); }
    GETS("id", r->id) GETS("kind", r->kind) GETS("domain", r->domain) GETS("reason", r->reason)
    GETS("status", r->status) GETS("url", r->url) GETS("token", r->token)
#undef GETS
    r->expires = (long long)json_get_num(o, "expires", 0);
    r->pid = (int)json_get_num(o, "pid", 0);
    free(d);
    return 0;
}
static int req_save(const ask_req *r) {
    char p[3400];
    if (ask_file(r->id, "json", p, sizeof p)) return -1;
    sbuf b = {0};
    sb_puts(&b, "{\"id\":"); sb_jstrz(&b, r->id);
    sb_puts(&b, ",\"kind\":"); sb_jstrz(&b, r->kind);
    sb_puts(&b, ",\"domain\":"); sb_jstrz(&b, r->domain);
    sb_puts(&b, ",\"reason\":"); sb_jstrz(&b, r->reason);
    sb_puts(&b, ",\"status\":"); sb_jstrz(&b, r->status);
    sb_puts(&b, ",\"url\":"); sb_jstrz(&b, r->url);
    sb_puts(&b, ",\"token\":"); sb_jstrz(&b, r->token);
    sb_printf(&b, ",\"expires\":%lld,\"pid\":%d}\n", r->expires, r->pid);
    mode_t old = umask(077);
    int rc = write_file(p, b.p, b.n, 1);
    umask(old);
    sb_free(&b);
    return rc;
}
static int alive(int pid) { return pid > 0 && (kill(pid, 0) == 0 || errno == EPERM); }

/* ---- tiny HTTP ---- */
typedef struct { char method[8], path[512]; char *body; size_t body_n; } http_req;

static int http_read(int fd, http_req *q) {
    char buf[16384]; size_t n = 0; char *end = NULL;
    memset(q, 0, sizeof *q);
    struct pollfd pf = {fd, POLLIN, 0};
    long long dl = now_ms() + 5000;
    while (!end) {
        if (n >= sizeof buf - 1 || poll(&pf, 1, (int)(dl - now_ms())) <= 0) return -1;
        ssize_t r = read(fd, buf + n, sizeof buf - 1 - n);
        if (r <= 0) return -1;
        n += (size_t)r; buf[n] = 0;
        end = strstr(buf, "\r\n\r\n");
    }
    if (sscanf(buf, "%7s %511s", q->method, q->path) != 2) return -1;
    size_t hl = (size_t)(end - buf) + 4, cl = 0;
    for (char *h = strstr(buf, "\r\n"); h && h < end; h = strstr(h + 2, "\r\n"))
        if (!strncasecmp(h + 2, "Content-Length:", 15)) cl = (size_t)strtoul(h + 17, NULL, 10);
    if (cl > 65536) return -1;
    q->body = xmalloc(cl + 1); q->body_n = cl;
    size_t have = n - hl < cl ? n - hl : cl;
    memcpy(q->body, buf + hl, have);
    while (have < cl) {
        if (poll(&pf, 1, (int)(dl - now_ms())) <= 0) { free(q->body); q->body = NULL; return -1; }
        ssize_t r = read(fd, q->body + have, cl - have);
        if (r <= 0) { free(q->body); q->body = NULL; return -1; }
        have += (size_t)r;
    }
    q->body[cl] = 0;
    sc_wipe(buf, sizeof buf);
    return 0;
}
static void http_send(int fd, int code, const char *type, const void *body, size_t n) {
    char h[640];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nX-Frame-Options: DENY\r\n"
        "X-Content-Type-Options: nosniff\r\n"
        "Content-Security-Policy: default-src 'self'; img-src 'self' data: blob:; style-src 'unsafe-inline'; script-src 'unsafe-inline'; frame-ancestors 'none'\r\n\r\n",
        code, code == 200 ? "OK" : code == 404 ? "Not Found" : code == 410 ? "Gone" : "Bad Request", type, n);
    const char *p = h; size_t left = (size_t)hl;
    while (left) { ssize_t w = write(fd, p, left); if (w <= 0) return; p += w; left -= (size_t)w; }
    p = body; left = n;
    while (left) { ssize_t w = write(fd, p, left); if (w <= 0) return; p += w; left -= (size_t)w; }
}
/* form-urlencoded value of `key` (malloc'd) */
static char *form_get(const char *body, const char *key) {
    size_t kl = strlen(key);
    for (const char *p = body; p && *p; ) {
        const char *amp = strchr(p, '&'), *e = amp ? amp : p + strlen(p);
        if ((size_t)(e - p) > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            const char *v = p + kl + 1; char *o = xmalloc((size_t)(e - v) + 1); size_t n = 0;
            for (; v < e; v++) {
                if (*v == '+') o[n++] = ' ';
                else if (*v == '%' && v + 2 < e && isxdigit((unsigned char)v[1]) && isxdigit((unsigned char)v[2])) {
                    unsigned x; sscanf(v + 1, "%2x", &x); o[n++] = (char)x; v += 2;
                } else o[n++] = *v;
            }
            o[n] = 0;
            return o;
        }
        p = amp ? amp + 1 : NULL;
    }
    return NULL;
}
static void html_esc(sbuf *b, const char *s) {
    for (; s && *s; s++) {
        if (*s == '<') sb_puts(b, "&lt;"); else if (*s == '>') sb_puts(b, "&gt;"); else if (*s == '&') sb_puts(b, "&amp;");
        else if (*s == '"') sb_puts(b, "&quot;"); else if (*s == '\'') sb_puts(b, "&#39;"); else sb_putc(b, *s);
    }
}

static const char CSS[] =
"<meta name=viewport content='width=device-width,initial-scale=1'><style>"
"body{font:16px/1.4 system-ui,sans-serif;margin:0;background:#0f1115;color:#e8e8ea;display:flex;justify-content:center}"
"main{max-width:420px;width:100%;padding:28px 20px}h1{font-size:20px;margin:0 0 6px}p{color:#a3a6ad;margin:0 0 18px}"
"label{display:block;font-size:13px;color:#a3a6ad;margin:12px 0 4px}input{width:100%;box-sizing:border-box;padding:12px;border-radius:10px;"
"border:1px solid #2b2f38;background:#171a21;color:#fff;font-size:16px}button{margin-top:18px;width:100%;padding:13px;border:0;border-radius:10px;"
"background:#4f7cff;color:#fff;font-size:16px;font-weight:600}.d{font-weight:600;color:#fff}.ok{color:#5bd19a}</style>";

static void page_form(sbuf *b, const ask_req *r) {
    sb_puts(b, "<!doctype html><html><head><title>slimium</title>"); sb_puts(b, CSS); sb_puts(b, "</head><body><main>");
    if (!strcmp(r->kind, "login")) {
        sb_puts(b, "<h1>Sign-in details for <span class=d>"); html_esc(b, r->domain); sb_puts(b, "</span></h1><p>");
        html_esc(b, r->reason[0] ? r->reason : "An agent needs to sign in to this site. They are stored encrypted in your slimium vault; the agent never sees the password.");
        sb_puts(b, "</p><form method=post autocomplete=off><label>Username or email</label><input name=username autocomplete=username required autofocus>"
                   "<label>Password</label><input name=password type=password autocomplete=current-password required><button>Save</button></form>");
    } else {
        sb_puts(b, "<h1>Verification code for <span class=d>"); html_esc(b, r->domain); sb_puts(b, "</span></h1><p>");
        html_esc(b, r->reason[0] ? r->reason : "Type the code you just received. It is used once and then deleted.");
        sb_puts(b, "</p><form method=post autocomplete=off><label>Code</label><input name=code inputmode=numeric autocomplete=one-time-code required autofocus maxlength=64><button>Send</button></form>");
    }
    sb_puts(b, "</main></body></html>");
}
static void page_msg(sbuf *b, const char *title, const char *msg) {
    sb_puts(b, "<!doctype html><html><head><title>slimium</title>"); sb_puts(b, CSS);
    sb_puts(b, "</head><body><main><h1 class=ok>"); html_esc(b, title); sb_puts(b, "</h1><p>"); html_esc(b, msg); sb_puts(b, "</p></main></body></html>");
}

static const char LIVE_HTML[] =
"<!doctype html><html><head><title>slimium live</title><meta name=viewport content='width=device-width,initial-scale=1'><style>"
"body{margin:0;background:#0f1115;color:#e8e8ea;font:14px system-ui,sans-serif}header{display:flex;gap:8px;align-items:center;padding:8px;flex-wrap:wrap}"
"#r{flex:1;min-width:160px;color:#a3a6ad}img{display:block;max-width:100%;margin:0 auto;cursor:crosshair;touch-action:none;user-select:none}"
"input{padding:8px;border-radius:8px;border:1px solid #2b2f38;background:#171a21;color:#fff;font-size:16px;width:180px}"
"button{padding:8px 12px;border:0;border-radius:8px;background:#2b2f38;color:#fff}#done{background:#2e9e6b;font-weight:600}</style></head><body>"
"<header><span id=r></span><input id=t placeholder='type here, Enter sends'><button data-k=Tab>Tab</button><button data-k=Backspace>⌫</button>"
"<button data-k=Enter>Enter</button><button data-k=Escape>Esc</button><button id=done>Done, give it back</button></header><img id=f alt=''>"
"<script>var B=location.pathname,f=document.getElementById('f'),busy=0,dead=0;document.getElementById('r').textContent=REASON;"
"function post(o){return fetch(B+'/input',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(o)})}"
"function tick(){if(dead)return;if(busy){setTimeout(tick,100);return}busy=1;fetch(B+'/frame?'+Date.now()).then(function(r){if(r.status===410){dead=1;document.body.innerHTML='<h2 style=padding:20px>Session ended.</h2>';return}return r.blob()})"
".then(function(b){if(b){var u=URL.createObjectURL(b);f.onload=function(){URL.revokeObjectURL(u)};f.src=u}}).catch(function(){}).finally(function(){busy=0;setTimeout(tick,350)})}tick();"
"var sx=0,sy=0,st=0;f.addEventListener('pointerdown',function(e){sx=e.offsetX;sy=e.offsetY;st=Date.now();e.preventDefault()});"
"f.addEventListener('pointerup',function(e){var dx=e.offsetX-sx,dy=e.offsetY-sy,w=f.clientWidth,h=f.clientHeight;"
"if(Math.abs(dx)+Math.abs(dy)<8)post({t:'click',x:e.offsetX/w,y:e.offsetY/h});else post({t:'scroll',x:sx/w,y:sy/h,dy:-dy/h,dx:-dx/w})});"
"f.addEventListener('wheel',function(e){e.preventDefault();post({t:'scroll',x:e.offsetX/f.clientWidth,y:e.offsetY/f.clientHeight,dy:e.deltaY/f.clientHeight,dx:e.deltaX/f.clientWidth})},{passive:false});"
"var t=document.getElementById('t');t.addEventListener('keydown',function(e){if(e.key==='Enter'){if(t.value)post({t:'text',s:t.value});else post({t:'key',k:'Enter'});t.value='';e.preventDefault()}});"
"document.querySelectorAll('[data-k]').forEach(function(b){b.onclick=function(){if(t.value){post({t:'text',s:t.value});t.value=''}post({t:'key',k:b.dataset.k})}});"
"document.getElementById('done').onclick=function(){post({t:'done'}).then(function(){dead=1;document.body.innerHTML='<h2 style=padding:20px>Thanks — the agent has the tab back.</h2>'})};"
"</script></body></html>";

/* live: JPEG of the tab, and input relayed through CDP like a person's */
static int live_frame(ctx_t *c, sbuf *jpg) {
    char *resp; jv res, data;
    if (ctx_call(c, 1, "Page.captureScreenshot", "{\"format\":\"jpeg\",\"quality\":60,\"fromSurface\":true}", &resp, &res) || !json_get(res, "data", &data) || data.t != J_STR) return -1;
    char *b = xstrndup(data.p + 1, data.n - 2);   /* the view includes the quotes */
    long n = b64_decode(b, strlen(b), (unsigned char *)b);
    if (n > 0) sb_add(jpg, b, (size_t)n);
    free(b); free(resp);
    return n > 0 ? 0 : -1;
}
static void live_input(ctx_t *c, const char *body, size_t n, int *done) {
    jv o; if (json_parse(body, n, &o)) return;
    char *t = json_get_str(o, "t");
    if (!t) return;
    double vw = 0, vh = 0;
    { char *r; jv res, vv;
      if (ctx_call(c, 1, "Page.getLayoutMetrics", NULL, &r, &res) == 0) {
          if (json_get(res, "cssVisualViewport", &vv)) { vw = json_get_num(vv, "clientWidth", 0); vh = json_get_num(vv, "clientHeight", 0); }
          free(r);
      } }
    double x = json_get_num(o, "x", 0) * vw, y = json_get_num(o, "y", 0) * vh;
    char p[256];
    if (!strcmp(t, "click") && vw > 0) {
        snprintf(p, sizeof p, "{\"type\":\"mouseMoved\",\"x\":%.1f,\"y\":%.1f}", x, y); ctx_call(c, 1, "Input.dispatchMouseEvent", p, NULL, NULL);
        sleep_ms(40 + (int)(now_ms() % 60));
        snprintf(p, sizeof p, "{\"type\":\"mousePressed\",\"x\":%.1f,\"y\":%.1f,\"button\":\"left\",\"clickCount\":1}", x, y); ctx_call(c, 1, "Input.dispatchMouseEvent", p, NULL, NULL);
        sleep_ms(50 + (int)(now_ms() % 50));
        snprintf(p, sizeof p, "{\"type\":\"mouseReleased\",\"x\":%.1f,\"y\":%.1f,\"button\":\"left\",\"clickCount\":1}", x, y); ctx_call(c, 1, "Input.dispatchMouseEvent", p, NULL, NULL);
    } else if (!strcmp(t, "scroll") && vw > 0) {
        snprintf(p, sizeof p, "{\"type\":\"mouseWheel\",\"x\":%.1f,\"y\":%.1f,\"deltaX\":%.1f,\"deltaY\":%.1f}", x, y,
                 json_get_num(o, "dx", 0) * vw, json_get_num(o, "dy", 0) * vh);
        ctx_call(c, 1, "Input.dispatchMouseEvent", p, NULL, NULL);
    } else if (!strcmp(t, "text")) {
        char *s = json_get_str(o, "s");
        if (s && strlen(s) < 4096) { sbuf q = {0}; sb_puts(&q, "{\"text\":"); sb_jstrz(&q, s); sb_putc(&q, '}'); ctx_call(c, 1, "Input.insertText", q.p, NULL, NULL); sc_wipe(q.p, q.n); sb_free(&q); }
        if (s) { sc_wipe(s, strlen(s)); free(s); }
    } else if (!strcmp(t, "key")) {
        char *k = json_get_str(o, "k");
        static const char *const ok[] = {"Enter", "Tab", "Backspace", "Escape", NULL};
        for (int i = 0; k && ok[i]; i++)
            if (!strcmp(k, ok[i])) { char *av[2] = {"press", k}; cli_invoke(c, 2, av); sb_reset(&c->oj); sb_reset(&c->ot); }
        free(k);
    } else if (!strcmp(t, "done")) *done = 1;
    free(t);
}

/* `ask serve ID`: the background server. Writes its URL into the record, then serves. */
static int ask_serve(ctx_t *c, int argc, char **argv) {
    if (argc != 1) return usage_err(c, "ask serve ID (internal)");
    signal(SIGPIPE, SIG_IGN);   /* a viewer that drops a frame request must not kill the server */
    ask_req r;
    if (req_load(argv[0], &r)) return -1;
    const char *bind_s = getenv("SLIM_ASK_BIND"); if (!bind_s || !*bind_s) bind_s = "127.0.0.1";
    const char *ps = getenv("SLIM_ASK_PORT");
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0), one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a = {0}; a.sin_family = AF_INET; a.sin_port = htons((uint16_t)(ps ? atoi(ps) : 0));
    if (inet_pton(AF_INET, bind_s, &a.sin_addr) != 1 || bind(fd, (struct sockaddr *)&a, sizeof a) || listen(fd, 8)) {
        snprintf(r.status, sizeof r.status, "failed"); req_save(&r); return slim_seterr("ask: cannot listen on %s", bind_s);
    }
    socklen_t al = sizeof a; getsockname(fd, (struct sockaddr *)&a, &al);
    const char *pub = getenv("SLIM_ASK_PUBLIC_URL");
    char host[64]; snprintf(host, sizeof host, "%s", !strcmp(bind_s, "0.0.0.0") ? "127.0.0.1" : bind_s);
    if (pub && *pub) snprintf(r.url, sizeof r.url, "%s/a/%s", pub, r.token);
    else snprintf(r.url, sizeof r.url, "http://%s:%d/a/%s", host, ntohs(a.sin_port), r.token);
    r.pid = getpid(); snprintf(r.status, sizeof r.status, "pending");
    if (req_save(&r)) return -1;
    if (!strcmp(r.kind, "live") && ctx_page(c)) { snprintf(r.status, sizeof r.status, "failed"); req_save(&r); return -1; }
    char base[64]; snprintf(base, sizeof base, "/a/%s", r.token);
    size_t bl = strlen(base);
    int bad = 0, finished = 0;
    while (!finished) {
        long long left = r.expires * 1000 - (long long)time(NULL) * 1000;
        if (left <= 0) { snprintf(r.status, sizeof r.status, "expired"); break; }
        ask_req cur;   /* cancelled from outside? */
        if (req_load(r.id, &cur) == 0 && !strcmp(cur.status, "cancelled")) { r = cur; break; }
        struct pollfd pf = {fd, POLLIN, 0};
        if (poll(&pf, 1, left > 1000 ? 1000 : (int)left) <= 0) continue;
        int cfd = accept4(fd, NULL, NULL, SOCK_CLOEXEC);
        if (cfd < 0) continue;
        http_req q; sbuf out = {0};
        if (http_read(cfd, &q)) { close(cfd); continue; }
        /* the token must match exactly (constant time) and be followed by end, '/' or '?' */
        unsigned diff = strlen(q.path) < bl;
        for (size_t i = 0; i < bl && !diff; i++) diff |= (unsigned char)(q.path[i] ^ base[i]);
        const char *rest = diff ? "" : q.path + bl;
        if (diff || (*rest && *rest != '/' && *rest != '?')) {
            http_send(cfd, 404, "text/plain", "not found", 9);
            if (++bad >= 20) { snprintf(r.status, sizeof r.status, "failed"); finished = 1; }
        } else if (!strcmp(r.kind, "live")) {
            if (!*rest || *rest == '?') {
                sbuf js = {0}; sb_jstrz(&js, r.reason[0] ? r.reason : "An agent needs a person for this step. Finish it, then press Done.");
                for (size_t i = 0; i < js.n; i++) if (js.p[i] == '<') js.p[i] = ' ';
                const char *mark = strstr(LIVE_HTML, "REASON");
                sb_add(&out, LIVE_HTML, (size_t)(mark - LIVE_HTML)); sb_add(&out, js.p, js.n); sb_puts(&out, mark + 6);
                sb_free(&js);
                http_send(cfd, 200, "text/html; charset=utf-8", out.p, out.n);
            } else if (!strncmp(rest, "/frame", 6)) {
                if (live_frame(c, &out) == 0) http_send(cfd, 200, "image/jpeg", out.p, out.n);
                else http_send(cfd, 410, "text/plain", "gone", 4);
            } else if (!strcmp(rest, "/input") && !strcmp(q.method, "POST")) {
                int done = 0;
                live_input(c, q.body, q.body_n, &done);
                http_send(cfd, 200, "application/json", "{}", 2);
                if (done) { snprintf(r.status, sizeof r.status, "done"); finished = 1; }
            } else http_send(cfd, 404, "text/plain", "not found", 9);
        } else if (!strcmp(q.method, "POST")) {
            if (!strcmp(r.kind, "login")) {
                char *u = form_get(q.body, "username"), *p = form_get(q.body, "password");
                if (u && p && *u && *p) {
                    sbuf it = {0}; char id[24] = "";
                    sb_puts(&it, "[{\"domain\":"); sb_jstrz(&it, r.domain); sb_puts(&it, ",\"username\":"); sb_jstrz(&it, u);
                    sb_puts(&it, ",\"password\":"); sb_jstrz(&it, p); sb_puts(&it, "}]");
                    int ok = slim_vault_put_creds(it.p, it.n, id, sizeof id) > 0;
                    sc_wipe(it.p, it.n); sb_free(&it);
                    if (ok) {
                        page_msg(&out, "Saved", "Encrypted in the vault. You can close this page.");
                        snprintf(r.status, sizeof r.status, "answered"); finished = 1;
                        char ap[3400]; if (ask_file(r.id, "ans", ap, sizeof ap) == 0) { mode_t m = umask(077); write_file(ap, id, strlen(id), 1); umask(m); }
                    } else page_msg(&out, "Not saved", "The vault is locked. Ask the agent's owner to run: slimium vault unlock");
                } else page_msg(&out, "Missing", "Both fields are needed.");
                if (u) { sc_wipe(u, strlen(u)); free(u); }
                if (p) { sc_wipe(p, strlen(p)); free(p); }
            } else {
                char *code = form_get(q.body, "code");
                if (code && *code) {
                    char ap[3400];
                    mode_t m = umask(077);
                    int ok = ask_file(r.id, "ans", ap, sizeof ap) == 0 && write_file(ap, code, strlen(code), 1) == 0;
                    umask(m);
                    page_msg(&out, ok ? "Sent" : "Error", ok ? "The agent will type it now. You can close this page." : "Could not hand the code over.");
                    if (ok) { snprintf(r.status, sizeof r.status, "answered"); finished = 1; }
                } else page_msg(&out, "Missing", "Type the code.");
                if (code) { sc_wipe(code, strlen(code)); free(code); }
            }
            http_send(cfd, 200, "text/html; charset=utf-8", out.p, out.n);
        } else {
            page_form(&out, &r);
            http_send(cfd, 200, "text/html; charset=utf-8", out.p, out.n);
        }
        if (q.body) { sc_wipe(q.body, q.body_n); free(q.body); }
        sb_free(&out);
        close(cfd);
    }
    close(fd);
    if (strcmp(r.status, "cancelled")) req_save(&r);
    return 0;
}

static int ask_new(ctx_t *c, const char *kind, int argc, char **argv) {
    const char *reason = opt_val(c, &argc, argv, "--reason");
    const char *ttls = opt_val(c, &argc, argv, "--ttl");
    const char *bind_s = opt_val(c, &argc, argv, "--bind");
    int is_live = !strcmp(kind, "live");
    if (opt_done(c, &argc, argv) || argc != (is_live ? 0 : 1))
        return usage_err(c, is_live ? "ask live [--reason R] [--ttl S] [--bind ADDR]" : "ask %s DOMAIN [--reason R] [--ttl S] [--bind ADDR]", kind);
    long ttl = is_live ? 1800 : !strcmp(kind, "otp") ? 600 : 900;
    if (ttls && (parse_int(ttls, &ttl) || ttl < 30 || ttl > 3600)) return usage_err(c, "--ttl must be 30..3600 seconds");
    if (!strcmp(kind, "login") && !slim_vault_unlocked())
        return slim_seterr("the vault is locked: the person's answer goes straight into it (run: slimium vault unlock)");
    ask_req r; memset(&r, 0, sizeof r);
    unsigned char rnd[24];
    if (sc_random(rnd, sizeof rnd)) return slim_seterr("no randomness");
    for (int i = 0; i < 4; i++) snprintf(r.id + 2 * i, 3, "%02x", rnd[i]);
    for (int i = 0; i < 16; i++) snprintf(r.token + 2 * i, 3, "%02x", rnd[8 + i]);
    snprintf(r.kind, sizeof r.kind, "%s", kind);
    char *host = NULL;
    if (is_live) {
        if (ctx_page(c)) return -1;
        char *resp; jv o;
        if (ctx_eval(c, "location.hostname", &resp, &o) == 0) { host = json_get_str(o, "value"); free(resp); }
    }
    snprintf(r.domain, sizeof r.domain, "%s", is_live ? (host ? host : "") : argv[0]);
    free(host);
    if (reason) snprintf(r.reason, sizeof r.reason, "%s", reason);
    snprintf(r.status, sizeof r.status, "starting");
    r.expires = (long long)time(NULL) + ttl;
    if (req_save(&r)) return -1;
    /* the server is a fresh process of this binary, on the same session and tab */
    char self[4096]; ssize_t sl = readlink("/proc/self/exe", self, sizeof self - 1);
    if (sl <= 0) return slim_seterr("cannot find my own binary");
    self[sl] = 0;
    char portb[16], *av[16]; int n = 0;
    av[n++] = self;
    if (c->port) { snprintf(portb, sizeof portb, "%d", c->port); av[n++] = "--port"; av[n++] = portb; }
    else if (c->session) { av[n++] = "--session"; av[n++] = (char *)c->session; }
    if (is_live && c->tid) { av[n++] = "--tab"; av[n++] = c->tid; }
    av[n++] = "ask"; av[n++] = "serve"; av[n++] = r.id; av[n] = NULL;
    pid_t pid = fork();
    if (pid < 0) return slim_seterr("fork failed");
    if (pid == 0) {
        setsid();
        if (fork() > 0) _exit(0);   /* double fork: no zombie, not our child */
        int dn = open("/dev/null", O_RDWR);
        if (dn >= 0) { dup2(dn, 0); dup2(dn, 1); dup2(dn, 2); if (dn > 2) close(dn); }
        unsetenv("SLIM_AGENT");
        if (bind_s) setenv("SLIM_ASK_BIND", bind_s, 1);
        execv(self, av);
        _exit(127);
    }
    int st; waitpid(pid, &st, 0);
    for (int i = 0; i < 100; i++) {   /* wait until it is listening */
        ask_req cur;
        if (req_load(r.id, &cur) == 0 && strcmp(cur.status, "starting")) { r = cur; break; }
        sleep_ms(50);
    }
    if (strcmp(r.status, "pending")) return slim_seterr("the ask server did not start (status %s)", r.status);
    out_s(c, "id", r.id); out_s(c, "url", r.url); out_s(c, "kind", r.kind); out_s(c, "domain", r.domain); out_i(c, "expires_in", ttl);
    out_t(c, "send this link to the person: %s\nthen run: slimium ask wait %s", r.url, r.id);
    const char *eb = bind_s ? bind_s : getenv("SLIM_ASK_BIND");
    if (eb && *eb && strcmp(eb, "127.0.0.1") && strncmp(r.url, "https://", 8)) {
        out_s(c, "warning", "plain HTTP off this machine: use it only on a trusted network (LAN/tailnet) or behind TLS via SLIM_ASK_PUBLIC_URL");
        out_t(c, "\nwarning: plain HTTP off this machine; use a trusted network (LAN/tailnet) or TLS via SLIM_ASK_PUBLIC_URL");
    }
    return 0;
}

static int ask_wait(ctx_t *c, int argc, char **argv) {
    const char *tos = opt_val(c, &argc, argv, "--timeout-s");
    const char *fill = opt_val(c, &argc, argv, "--fill");
    int submit = opt_flag(&argc, argv, "--submit");
    if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "ask wait ID [--timeout-s S] [--fill SELECTOR] [--submit]");
    double tw = 300;
    if (tos && (parse_double(tos, &tw) || tw <= 0 || tw > 3600)) return usage_err(c, "--timeout-s must be 0..3600");
    long long dl = now_ms() + (long long)(tw * 1000);
    ask_req r;
    for (;;) {
        if (req_load(argv[0], &r)) return -1;
        if (!strcmp(r.status, "pending") && !alive(r.pid)) snprintf(r.status, sizeof r.status, "failed");
        if (strcmp(r.status, "pending") && strcmp(r.status, "starting")) break;
        if (now_ms() >= dl) {
            out_s(c, "id", r.id); out_s(c, "status", "pending"); out_s(c, "url", r.url);
            return slim_seterr("nobody answered yet; the link still works until it expires (%s)", r.url);
        }
        sleep_ms(400);
    }
    out_s(c, "id", r.id); out_s(c, "kind", r.kind); out_s(c, "status", r.status);
    if (strcmp(r.status, "answered") && strcmp(r.status, "done")) return slim_seterr("ask %s ended: %s", r.id, r.status);
    if (!strcmp(r.kind, "live")) { out_t(c, "the person is done; the tab is yours again"); return 0; }
    char ap[3400], *ans = NULL; size_t an = 0;
    if (ask_file(r.id, "ans", ap, sizeof ap) || read_file(ap, &ans, &an, 4096)) return slim_seterr("the answer was already collected");
    int rc = 0;
    if (!strcmp(r.kind, "login")) {
        out_s(c, "credential", ans); out_s(c, "domain", r.domain);
        if (fill) {
            char *av[5] = {"vault", "fill", r.domain, submit ? "--submit" : NULL, NULL};
            sbuf oj = c->oj; memset(&c->oj, 0, sizeof c->oj);
            rc = cli_invoke(c, submit ? 4 : 3, av);
            sb_free(&c->oj); c->oj = oj; sb_reset(&c->ot);
        }
        if (!rc) out_t(c, "stored the credential for %s in the vault (%s)%s", r.domain, ans, fill ? "; filled the login form" : "");
    } else {
        if (fill) {
            char *av[3] = {"fill", (char *)fill, ans};
            sbuf oj = c->oj; memset(&c->oj, 0, sizeof c->oj);
            rc = cli_invoke(c, 3, av);
            sb_free(&c->oj); c->oj = oj; sb_reset(&c->ot);
            if (!rc && submit) { char *pv[2] = {"press", "Enter"}; oj = c->oj; memset(&c->oj, 0, sizeof c->oj); rc = cli_invoke(c, 2, pv); sb_free(&c->oj); c->oj = oj; sb_reset(&c->ot); }
            if (!rc) { out_b(c, "filled", 1); out_t(c, "typed the code into %s%s", fill, submit ? " and submitted" : ""); }
        } else { out_s(c, "code", ans); out_t(c, "%s", ans); }
    }
    sc_wipe(ans, an); free(ans);
    { int fd = open(ap, O_WRONLY); if (fd >= 0) { char z[64] = {0}; for (size_t k = 0; k < an; k += sizeof z) { ssize_t w = write(fd, z, sizeof z); (void)w; } close(fd); } }
    unlink(ap);
    return rc;
}

static int ask_list(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "ask list");
    char d[3200]; if (ask_dir(d, sizeof d)) return -1;
    int n = 0; sb_puts(&c->oj, ",\"requests\":[");
    {
        DIR *dir = opendir(d); struct dirent *e;
        while (dir && (e = readdir(dir))) {
            size_t l = strlen(e->d_name);
            if (l < 6 || strcmp(e->d_name + l - 5, ".json")) continue;
            char id[64]; snprintf(id, sizeof id, "%.*s", (int)(l - 5), e->d_name);
            ask_req r; if (req_load(id, &r)) continue;
            if (!strcmp(r.status, "pending") && !alive(r.pid)) snprintf(r.status, sizeof r.status, "failed");
            if (n++) sb_putc(&c->oj, ',');
            sb_puts(&c->oj, "{\"id\":"); sb_jstrz(&c->oj, r.id); sb_puts(&c->oj, ",\"kind\":"); sb_jstrz(&c->oj, r.kind);
            sb_puts(&c->oj, ",\"domain\":"); sb_jstrz(&c->oj, r.domain); sb_puts(&c->oj, ",\"status\":"); sb_jstrz(&c->oj, r.status);
            sb_printf(&c->oj, ",\"expires\":%lld}", r.expires);
            out_t(c, "%s%s\t%s\t%s\t%s", n > 1 ? "\n" : "", r.id, r.kind, r.status, r.domain);
        }
        if (dir) closedir(dir);
    }
    sb_putc(&c->oj, ']');
    if (!n) out_t(c, "no ask requests");
    return 0;
}

static int ask_cancel(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "ask cancel ID");
    ask_req r;
    if (req_load(argv[0], &r)) return -1;
    snprintf(r.status, sizeof r.status, "cancelled");
    if (req_save(&r)) return -1;
    if (alive(r.pid)) {
        char comm[64] = "", p[64]; snprintf(p, sizeof p, "/proc/%d/comm", r.pid);
        FILE *f = fopen(p, "r"); if (f) { if (!fgets(comm, sizeof comm, f)) comm[0] = 0; fclose(f); }
        if (!strncmp(comm, "slimium", 7)) kill(r.pid, SIGTERM);
    }
    char ap[3400]; if (ask_file(r.id, "ans", ap, sizeof ap) == 0) unlink(ap);
    out_s(c, "id", r.id); out_s(c, "status", "cancelled"); out_t(c, "cancelled %s", r.id);
    return 0;
}

static int cmd_ask(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "ask login DOMAIN | otp DOMAIN | live | wait ID | list | cancel ID");
    const char *sub = argv[0];
    if (!strcmp(sub, "login") || !strcmp(sub, "otp") || !strcmp(sub, "live")) return ask_new(c, sub, argc - 1, argv + 1);
    if (!strcmp(sub, "wait")) return ask_wait(c, argc - 1, argv + 1);
    if (!strcmp(sub, "list")) return ask_list(c, argc - 1, argv + 1);
    if (!strcmp(sub, "cancel")) return ask_cancel(c, argc - 1, argv + 1);
    if (!strcmp(sub, "serve")) return ask_serve(c, argc - 1, argv + 1);
    return usage_err(c, "unknown ask subcommand '%s'", sub);
}

static const cmd_def ASK_COMMANDS[] = {
    {"ask", cmd_ask, CF_NOBATCH, "login DOMAIN|otp DOMAIN|live [--reason R] [--ttl S] [--bind ADDR] | wait ID [--timeout-s S] [--fill SEL] [--submit] | list | cancel ID  hand a step to a person by link"},
};
const cmd_def *slim_ask_commands(size_t *count) {
    *count = sizeof ASK_COMMANDS / sizeof ASK_COMMANDS[0];
    return ASK_COMMANDS;
}
