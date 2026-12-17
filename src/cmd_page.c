/* Tabs, navigation, content extraction, screenshots, waits, lifecycle, contexts. */
#include "cmd.h"
#include "gov.h"
#include "hold.h"
#include "b64.h"
#include "mem.h"
#include "qa.h"
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

static int no_args(ctx_t *c, int argc, char **argv, const char *name) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "%s takes no arguments", name);
    return 0;
}

/* "example.com" -> https://example.com, "./x.html" -> file:///abs/x.html */
static char *norm_url(const char *u) {
    if (strstr(u, "://") || !strncmp(u, "about:", 6) || !strncmp(u, "data:", 5) || !strncmp(u, "javascript:", 11) ||
        !strncmp(u, "chrome:", 7) || !strncmp(u, "blob:", 5))
        return xstrdup(u);
    if (u[0] == '/' || u[0] == '.' || access(u, F_OK) == 0) {
        char rp[PATH_MAX];
        sbuf b = {0};
        sb_puts(&b, "file://");
        sb_puts(&b, realpath(u, rp) ? rp : u);
        return b.p;
    }
    sbuf b = {0};
    sb_puts(&b, !strncmp(u, "localhost", 9) || !strncmp(u, "127.", 4) ? "http://" : "https://");
    sb_puts(&b, u);
    return b.p;
}

static int wait_mode(ctx_t *c, const char *w) {
    if (!w || !strcmp(w, "load")) return 0;
    if (!strcmp(w, "dom")) return 1;
    if (!strcmp(w, "none")) return 2;
    return usage_err(c, "bad --wait '%s' (load|dom|none)", w);
}
static const char *mode_events(int m) { return m == 1 ? "Page.domContentEventFired" : "Page.loadEventFired"; }

static int poll_ready(ctx_t *c, int mode, long long dl) {
    const char *expr = mode == 1 ? "document.readyState!=='loading'" : "document.readyState==='complete'";
    for (;;) {
        char *r; jv o, v;
        if (ctx_eval(c, expr, &r, &o) == 0) {
            int ok = json_get(o, "value", &v) && json_bool(v);
            free(r);
            if (ok) return 0;
        } else if (!strstr(slim_errmsg(), "execution context")) return -1;
        if (now_ms() > dl) return slim_seterr("timeout waiting for page load");
        sleep_ms(50);
    }
}

static int navigate(ctx_t *c, const char *url, int mode) {
    if (ctx_enable(c, "Page")) return -1;
    c->bu_accept = !c->hold_pid;   /* no keeper: accept beforeunload ourselves */
    cdp_flush(&c->cdp, c->sid, "Page.loadEventFired|Page.domContentEventFired");
    sbuf p = {0};
    sb_puts(&p, "{\"url\":"); sb_jstrz(&p, url); sb_putc(&p, '}');
    char *resp; jv res;
    long long t0 = now_ms();
    int r = cdp_call(&c->cdp, c->sid, "Page.navigate", p.p, c->timeout, &resp, &res);
    sb_free(&p);
    if (r) return -1;
    char *et = json_get_str(res, "errorText");
    int same_doc = !json_get(res, "loaderId", NULL);
    free(resp);
    if (et && *et) { slim_seterr("navigation to %s failed: %s", url, et); free(et); return -1; }
    free(et);
    if (same_doc || mode == 2) return 0;
    int left = c->timeout - (int)(now_ms() - t0);
    return ctx_wait_load(c, mode_events(mode), left > 0 ? left : 1);
}

static void out_page(ctx_t *c) {
    char *r; jv o;
    if (ctx_eval(c, "[location.href,document.title]", &r, &o)) return;
    char *u = json_get_str(o, "value.0"), *t = json_get_str(o, "value.1");
    free(r);
    out_s(c, "url", u); out_s(c, "title", t);
    out_t(c, "%s", u ? u : "");
    if (t && *t) out_t(c, "\t%s", t);
    free(u); free(t);
}

/* Look up a hibernated tab's saved url/title from <udd>/.slimium-hibernated. 1 if found. */
static int hib_lookup(ctx_t *c, const char *tid, char *url, size_t ucap, char *title, size_t tcap) {
    if (!c->have_st || !c->st.udd || !tid) return 0;
    char p[PATH_MAX], *h = NULL; size_t n = 0;
    snprintf(p, sizeof p, "%s/.slimium-hibernated", c->st.udd);
    if (read_file(p, &h, &n, 1u << 20)) return 0;
    size_t tl = strlen(tid);
    int hit = 0;
    for (char *l = h; l && *l;) {
        char *nl = strchr(l, '\n');
        size_t ll = nl ? (size_t)(nl - l) : strlen(l);
        if (ll > tl && !strncmp(l, tid, tl) && l[tl] == ' ') {
            long long eid = 0; long sx = 0, sy = 0;
            char rest[1400] = "";
            if (sscanf(l + tl + 1, "%lld %ld %ld %1399[^\n]", &eid, &sx, &sy, rest) >= 4) {
                char *tb = strchr(rest, '\t');
                if (tb) { *tb = 0; snprintf(title, tcap, "%s", tb + 1); } else title[0] = 0;
                snprintf(url, ucap, "%.*s", (int)(ucap - 1), rest);
            } else { url[0] = 0; title[0] = 0; }
            hit = 1; break;
        }
        l = nl ? nl + 1 : NULL;
    }
    free(h);
    return hit;
}

int cmd_tabs(ctx_t *c, int argc, char **argv) {
    if (argc >= 1 && !strcmp(argv[0], "close")) return cmd_close(c, argc - 1, argv + 1);
    int stats = opt_flag(&argc, argv, "--stats");
    int gc = opt_flag(&argc, argv, "--gc");
    int do_susp = opt_flag(&argc, argv, "--suspend");
    const char *keeps = opt_val(c, &argc, argv, "--keep");
    const char *idles = opt_val(c, &argc, argv, "--idle");
    (void)idles;
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "tabs [close ID | --stats | --gc [--keep N] [--suspend]]");
    if (ctx_state(c)) return -1;
    if (gc) {
        int agents_closed = ctx_agent_gc(c);
        if (agents_closed) out_i(c, "agent_tabs_closed", agents_closed);
        long keep = 2;
        if (keeps && (parse_int(keeps, &keep) || keep < 1 || keep > 100)) return usage_err(c, "bad --keep");
        if (do_susp) {
            char kb[16]; snprintf(kb, sizeof kb, "%ld", keep);
            char *sav[4] = {"suspend", "--all-idle", "--keep", kb};
            if (cli_invoke(c, 4, sav)) return -1;
        }
        int pid = c->have_st && c->st.pid > 0 && !c->st.attached ? c->st.pid : find_browser_pid(c->port ? c->port : c->st.port);
        if (pid > 0) {
            slim_gov_cfg cfg; slim_gov_defaults(&cfg);
            cfg.root = pid;
            cfg.port = c->port ? c->port : c->st.port;
            cfg.udd = c->have_st ? c->st.udd : NULL;
            cfg.hibernate = (int)keep;
            cfg.measure = 1;
            slim_gov_pass r;
            if (slim_gov_once(&cfg, &r) == 0) {
                out_i(c, "hibernated", r.hibernated);
                out_i(c, "tabs_gc", r.tabs_gc);
                out_i(c, "iso_before_kb", r.iso_before_kb);
                out_i(c, "iso_after_kb", r.iso_after_kb);
                out_i(c, "reclaimed_kb", r.reclaimed_kb);
                out_t(c, "tabs gc: hibernated=%d gc=%d iso=%.1f->%.1fMB",
                      r.hibernated, r.tabs_gc, r.iso_before_kb / 1024.0, r.iso_after_kb / 1024.0);
                return 0;
            }
        }
        return cmd_purge(c, 0, NULL);
    }
    char *resp; jv arr, t; size_t pos = 0;
    if (ctx_targets(c, &resp, &arr)) return -1;
    const char *cur = c->tid ? c->tid : c->have_st ? c->st.target : NULL;
    sbuf jlist = {0}, tlist = {0};
    sb_putc(&jlist, '[');
    int n = 0, nhib = 0, nlive = 0;
    while (json_next(arr, &pos, NULL, &t)) {
        if (!json_streq_path(t, "type", "page")) continue;
        char *id = json_get_str(t, "targetId"), *u = json_get_str(t, "url"), *ti = json_get_str(t, "title");
        char *bc = json_get_str(t, "browserContextId");
        int is = cur && id && !strcmp(cur, id);
        char hu[1024] = "", ht[256] = "";
        int hib = hib_lookup(c, id, hu, sizeof hu, ht, sizeof ht);
        if (hib) nhib++; else nlive++;
        const char *du = (hib && hu[0]) ? hu : (u ? u : "");
        const char *dt = (hib && ht[0]) ? ht : (ti ? ti : "");
        if (n++) sb_putc(&jlist, ',');
        sb_puts(&jlist, "{\"id\":"); sb_jstrz(&jlist, id);
        sb_puts(&jlist, ",\"url\":"); sb_jstrz(&jlist, du);
        sb_puts(&jlist, ",\"title\":"); sb_jstrz(&jlist, dt);
        sb_puts(&jlist, ",\"context\":"); sb_jstrz(&jlist, bc);
        sb_printf(&jlist, ",\"current\":%s", is ? "true" : "false");
        if (ctx_agent_active(c)) sb_printf(&jlist, ",\"yours\":%s", is ? "true" : "false");
        if (hib) sb_puts(&jlist, ",\"hibernated\":true");
        sb_putc(&jlist, '}');
        sb_printf(&tlist, "%s%c %s%s\t%s\t%s", tlist.n ? "\n" : "", is ? '*' : ' ', id ? id : "",
                  hib ? " [hib]" : "", du, dt);
        free(id); free(u); free(ti); free(bc);
    }
    free(resp);
    int nsusp = 0;
    qa_suspended_list(c, &jlist, &tlist, &nsusp);
    sb_putc(&jlist, ']');
    if (stats) {
        int pid = c->have_st && c->st.pid > 0 && !c->st.attached ? c->st.pid : find_browser_pid(c->port ? c->port : c->st.port);
        slim_mem m; memset(&m, 0, sizeof m);
        int hm = pid > 0 && slim_mem_tree(pid, &m) == 0;
        out_i(c, "open", n); out_i(c, "active", nlive); out_i(c, "hibernated", nhib); out_i(c, "suspended", nsusp);
        if (hm) { out_i(c, "iso_kb", m.iso_kb); out_i(c, "pss_kb", m.pss_kb); }
        out_t(c, "tabs: open=%d active=%d hibernated=%d suspended=%d", n, nlive, nhib, nsusp);
        if (hm) out_t(c, " iso=%.1fMB pss=%.1fMB", m.iso_kb / 1024.0, m.pss_kb / 1024.0);
    } else {
        out_raw(c, "tabs", jlist.p, jlist.n);
        if (tlist.n) sb_add(&c->ot, tlist.p, tlist.n);
    }
    sb_free(&jlist); sb_free(&tlist);
    return 0;
}

int cmd_open(ctx_t *c, int argc, char **argv) {
    const char *ctxid = opt_val(c, &argc, argv, "--context");
    const char *w = opt_val(c, &argc, argv, "--wait");
    int bg = opt_flag(&argc, argv, "--background");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc > 1) return usage_err(c, "open [URL]");
    int mode = wait_mode(c, w);
    if (mode < 0) return -1;
    if (ctx_browser(c)) return -1;
    sbuf p = {0};
    sb_puts(&p, "{\"url\":\"about:blank\"");
    if (ctxid) { sb_puts(&p, ",\"browserContextId\":"); sb_jstrz(&p, ctxid); }
    if (bg) sb_puts(&p, ",\"background\":true");
    sb_putc(&p, '}');
    char *resp; jv res;
    int r = cdp_call(&c->cdp, NULL, "Target.createTarget", p.p, c->timeout, &resp, &res);
    sb_free(&p);
    if (r) return -1;
    char *tid = json_get_str(res, "targetId");
    free(resp);
    if (!tid) return slim_seterr("Target.createTarget: no targetId");
    r = ctx_attach(c, tid, bg);
    out_s(c, "id", tid);
    if (r) { free(tid); return -1; }
    if (argc == 1) {
        char *u = norm_url(argv[0]);
        r = navigate(c, u, mode);
        free(u);
        if (r) { free(tid); return -1; }
    }
    out_t(c, "%s\t", tid);
    out_page(c);
    free(tid);
    return 0;
}

int cmd_close(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc > 1) return usage_err(c, "close [ID]");
    char *tid = NULL;
    if (ctx_state(c)) return -1;
    c->allow_dialog = 1;
    if (argc == 1) { if (ctx_resolve_target(c, argv[0], &tid)) return -1; }
    else { if (ctx_page(c)) return -1; tid = xstrdup(c->tid); }
    /* without a keeper a beforeunload handler would keep the tab open behind a dialog: watch the
     * closing tab from a session with Page enabled and accept it */
    char *wsid = NULL, *osid = c->sid;
    if (!c->hold_pid && (!c->have_st || hold_ready(c) == 1)) {
        if (c->tid && !strcmp(c->tid, tid)) { if (ctx_enable(c, "Page") == 0) wsid = xstrdup(c->sid); }
        else if (cdp_attach(&c->cdp, tid, c->timeout, &wsid) == 0 &&
                 cdp_call(&c->cdp, wsid, "Page.enable", NULL, 3000, NULL, NULL)) { free(wsid); wsid = NULL; }
    }
    sbuf p = {0};
    sb_puts(&p, "{\"targetId\":"); sb_jstrz(&p, tid); sb_putc(&p, '}');
    int r = ctx_call(c, 0, "Target.closeTarget", p.p, NULL, NULL);
    sb_free(&p);
    if (!r && wsid) {
        char *m;
        c->sid = wsid; c->bu_accept = 1;
        int got = cdp_event(&c->cdp, NULL, "Target.detachedFromTarget", 3000, &m, NULL, NULL);
        if (got == 1) free(m);
        c->sid = osid; c->bu_accept = 0;
        if (got != 1) r = slim_seterr("tab %s did not close (beforeunload?)", tid);
    }
    free(wsid);
    if (r) { free(tid); return -1; }
    /* closeTarget answers before the target leaves the list: wait (bounded) so a `tabs` right
     * after never shows the closed tab */
    for (long long dl = now_ms() + 2000; now_ms() < dl; sleep_ms(25)) {
        char *resp; jv arr, it; size_t pos = 0; int still = 0;
        if (ctx_targets(c, &resp, &arr)) break;
        while (json_next(arr, &pos, NULL, &it)) { char *id = json_get_str(it, "targetId"); if (id && !strcmp(id, tid)) still = 1; free(id); }
        free(resp);
        if (!still) break;
    }
    if (c->tid && !strcmp(c->tid, tid)) {
        free(c->sid); c->sid = NULL; free(c->tid); c->tid = NULL; c->reminimize = 0;
        c->page_on = c->net_on = c->rt_on = 0;
        cdp_flush(&c->cdp, "*", NULL);
    }
    if (c->have_st && c->st.target && !strcmp(c->st.target, tid)) { state_set(&c->st.target, NULL); ctx_save_state(c); }
    out_t(c, "closed %s", tid);
    out_s(c, "id", tid);
    free(tid);
    return 0;
}

int cmd_switch(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc != 1) return usage_err(c, "switch ID");
    char *tid;
    if (ctx_state(c) || ctx_resolve_target(c, argv[0], &tid)) return -1;
    sbuf p = {0};
    sb_puts(&p, "{\"targetId\":"); sb_jstrz(&p, tid); sb_putc(&p, '}');
    int r = ctx_call(c, 0, "Target.activateTarget", p.p, NULL, NULL);
    sb_free(&p);
    if (!r) r = ctx_attach(c, tid, 0);
    if (!r) r = cdp_call(&c->cdp, c->sid, "Page.bringToFront", NULL, c->timeout, NULL, NULL); /* make it visible */
    if (!r) { out_s(c, "id", tid); out_t(c, "%s\t", tid); out_page(c); }
    free(tid);
    return r;
}

int cmd_nav(ctx_t *c, int argc, char **argv) {
    const char *w = opt_val(c, &argc, argv, "--wait");
    int snap = opt_flag(&argc, argv, "--snapshot");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc != 1) return usage_err(c, "nav URL [--wait load|dom|none] [--snapshot]");
    int mode = wait_mode(c, w);
    if (mode < 0) return -1;
    char *u = norm_url(argv[0]);
    int r = ctx_page(c) || navigate(c, u, mode);
    free(u);
    if (r) return -1;
    out_page(c);
    if (snap) {
        sbuf oldj = c->oj, oldt = c->ot;
        memset(&c->oj, 0, sizeof c->oj); memset(&c->ot, 0, sizeof c->ot);
        char *sav[3] = {"snapshot", "--interactive", NULL};
        int sr = cli_invoke(c, 2, sav);
        sbuf sj = c->oj; sb_free(&c->ot);
        c->oj = oldj; c->ot = oldt;
        if (!sr && sj.n > 1) {
            sb_puts(&c->oj, ",\"snapshot\":{"); sb_add(&c->oj, sj.p + 1, sj.n - 1); sb_putc(&c->oj, '}');
        }
        sb_free(&sj);
    }
    return 0;
}

static int history(ctx_t *c, int argc, char **argv, int delta) {
    const char *w = opt_val(c, &argc, argv, "--wait");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "%s takes no arguments", delta < 0 ? "back" : "forward");
    int mode = wait_mode(c, w);
    if (mode < 0 || ctx_enable(c, "Page")) return -1;
    c->bu_accept = !c->hold_pid;
    char *resp; jv res, e;
    if (cdp_call(&c->cdp, c->sid, "Page.getNavigationHistory", NULL, c->timeout, &resp, &res)) return -1;
    int cur = (int)json_get_num(res, "currentIndex", -1);
    char key[64]; snprintf(key, sizeof key, "entries.%d", cur + delta);
    if (cur + delta < 0 || !json_get(res, key, &e)) { free(resp); return slim_seterr("no %s history entry", delta < 0 ? "previous" : "next"); }
    long long id = (long long)json_get_num(e, "id", -1);
    free(resp);
    cdp_flush(&c->cdp, c->sid, "Page.frameNavigated|Page.navigatedWithinDocument");
    char p[64]; snprintf(p, sizeof p, "{\"entryId\":%lld}", id);
    long long dl = now_ms() + c->timeout;
    if (cdp_call(&c->cdp, c->sid, "Page.navigateToHistoryEntry", p, c->timeout, NULL, NULL)) return -1;
    if (mode != 2) {
        for (;;) { /* wait for the main frame to commit, then for readiness */
            char *m; jv pr;
            int left = (int)(dl - now_ms());
            int r = cdp_event(&c->cdp, c->sid, "Page.frameNavigated|Page.navigatedWithinDocument", left > 0 ? left : 1, &m, &pr, NULL);
            if (r <= 0) return r ? -1 : slim_seterr("timeout waiting for history navigation");
            int sub = json_get(pr, "frame.parentId", NULL);
            free(m);
            if (!sub) break;
        }
        if (poll_ready(c, mode, dl)) return -1;
    }
    out_page(c);
    return 0;
}
int cmd_back(ctx_t *c, int argc, char **argv) { return history(c, argc, argv, -1); }
int cmd_forward(ctx_t *c, int argc, char **argv) { return history(c, argc, argv, 1); }

int cmd_reload(ctx_t *c, int argc, char **argv) {
    int hard = opt_flag(&argc, argv, "--hard");
    const char *w = opt_val(c, &argc, argv, "--wait");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "reload [--hard] [--wait load|dom|none]");
    int mode = wait_mode(c, w);
    if (mode < 0 || ctx_enable(c, "Page")) return -1;
    c->bu_accept = !c->hold_pid;
    cdp_flush(&c->cdp, c->sid, "Page.loadEventFired|Page.domContentEventFired");
    long long t0 = now_ms();
    if (cdp_call(&c->cdp, c->sid, "Page.reload", hard ? "{\"ignoreCache\":true}" : NULL, c->timeout, NULL, NULL)) return -1;
    if (mode != 2) {
        int left = c->timeout - (int)(now_ms() - t0);
        if (ctx_wait_load(c, mode_events(mode), left > 0 ? left : 1)) return -1;
    }
    out_page(c);
    return 0;
}

/* print a Runtime.RemoteObject (returnByValue) */
static void out_value(ctx_t *c, jv o) {
    jv v, t;
    char *type = json_get(o, "type", &t) ? json_str(t) : xstrdup("undefined");
    if (json_get(o, "value", &v)) {
        out_raw(c, "value", v.p, v.n);
        sb_jv_text(&c->ot, v);
    } else {
        char *u = json_get_str(o, "unserializableValue");
        if (!u) u = json_get_str(o, "description");
        if (u) { out_s(c, "value", u); out_t(c, "%s", u); }
        else out_raw(c, "value", "null", 4);
        free(u);
    }
    out_s(c, "type", type);
    free(type);
}

static int eval_out(ctx_t *c, const char *expr) {
    char *r; jv o;
    if (ctx_eval(c, expr, &r, &o)) return -1;
    out_value(c, o);
    free(r);
    return 0;
}

int cmd_eval(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc < 1) return usage_err(c, "eval JS|-");
    sbuf js = {0};
    if (argc == 1 && !strcmp(argv[0], "-")) {
        if (c->in_batch) return usage_err(c, "eval - is not available in batch");
        char *d; size_t n;
        if (read_fd_all(0, &d, &n, 64u << 20)) return -1;
        sb_add(&js, d, n); free(d);
    } else for (int i = 0; i < argc; i++) { if (i) sb_putc(&js, ' '); sb_puts(&js, argv[i]); }
    int r = eval_out(c, sb_cstr(&js));
    sb_free(&js);
    return r;
}

int cmd_url(ctx_t *c, int argc, char **argv) { return no_args(c, argc, argv, "url") ? -1 : eval_out(c, "location.href"); }
int cmd_title(ctx_t *c, int argc, char **argv) { return no_args(c, argc, argv, "title") ? -1 : eval_out(c, "document.title"); }

int cmd_text(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc > 1) return usage_err(c, "text [SELECTOR]");
    if (!argc) return eval_out(c, "(document.body||document.documentElement).innerText");
    sbuf b = {0};
    js_el(&b, argv[0], "return e.innerText!==undefined?e.innerText:e.textContent");
    int r = eval_out(c, b.p);
    sb_free(&b);
    return r;
}

int cmd_html(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc > 1) return usage_err(c, "html [SELECTOR]");
    if (!argc) return eval_out(c, "(document.doctype?new XMLSerializer().serializeToString(document.doctype)+'\\n':'')+document.documentElement.outerHTML");
    sbuf b = {0};
    js_el(&b, argv[0], "return e.outerHTML");
    int r = eval_out(c, b.p);
    sb_free(&b);
    return r;
}

/* decode result.data (base64) in place and write it to file */
static int save_b64(ctx_t *c, char *resp, jv res, const char *file) {
    jv d;
    if (!json_get(res, "data", &d) || d.t != J_STR) return slim_seterr("no data in response");
    char *s = (char *)d.p + 1;
    size_t n = d.n - 2;
    if (memchr(s, '\\', n)) { long l = json_unescape(s, n, s); if (l < 0) return slim_seterr("bad data"); n = (size_t)l; }
    long len = b64_decode(s, n, (unsigned char *)s);
    if (len < 0) return slim_seterr("bad base64 data");
    if (!strcmp(file, "-")) {
        if (fwrite(s, 1, (size_t)len, stdout) != (size_t)len) return slim_seterr("write stdout failed");
    } else if (write_file(file, s, (size_t)len, 0)) return -1;
    (void)resp;
    out_s(c, "file", file); out_i(c, "bytes", len);
    if (strcmp(file, "-")) out_t(c, "%s\t%ld bytes", file, len);
    return 0;
}

int cmd_shot(ctx_t *c, int argc, char **argv) {
    int full = opt_flag(&argc, argv, "--full");
    int force_png = opt_flag(&argc, argv, "--png");
    int marks = opt_flag(&argc, argv, "--marks");
    const char *sel = opt_val(c, &argc, argv, "--selector");
    const char *ref = opt_val(c, &argc, argv, "--ref");
    const char *ann = opt_val(c, &argc, argv, "--annotate");
    const char *fmt = opt_val(c, &argc, argv, "--format");
    const char *q = opt_val(c, &argc, argv, "--quality");
    const char *pads = opt_val(c, &argc, argv, "--padding");
    const char *ws = opt_val(c, &argc, argv, "--width");
    const char *hs = opt_val(c, &argc, argv, "--height");
    const char *scs = opt_val(c, &argc, argv, "--scale");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc != 1) return usage_err(c, "shot FILE [--full] [--selector S|--ref R] [--padding N] [--width W] [--height H] [--scale S] [--marks] [--annotate all|refs] [--format png|jpeg|webp] [--quality N]");
    if (ctx_blind(c)) return slim_seterr("session is in blind mode (no rendering): screenshots are unavailable; restart without --blind");
    if (ref && !sel) sel = ref;
    const char *file = argv[0];
    if (force_png && !fmt) fmt = "png";
    if (!fmt) {
        const char *dot = strrchr(file, '.');
        fmt = dot && (!strcasecmp(dot, ".jpg") || !strcasecmp(dot, ".jpeg")) ? "jpeg" : dot && !strcasecmp(dot, ".webp") ? "webp" : "png";
    }
    if (!strcmp(fmt, "jpg")) fmt = "jpeg";
    if (strcmp(fmt, "png") && strcmp(fmt, "jpeg") && strcmp(fmt, "webp")) return usage_err(c, "bad --format '%s'", fmt);
    long qv = -1; double pad = 0, sc = 0; long vw = 0, vh = 0;
    if (q && (parse_int(q, &qv) || qv < 0 || qv > 100)) return usage_err(c, "bad --quality '%s' (0-100)", q);
    if (pads && (parse_double(pads, &pad) || pad < 0 || pad > 500)) return usage_err(c, "bad --padding");
    if (ws && (parse_int(ws, &vw) || vw < 1 || vw > 16384)) return usage_err(c, "bad --width");
    if (hs && (parse_int(hs, &vh) || vh < 1 || vh > 16384)) return usage_err(c, "bad --height");
    if (scs && (parse_double(scs, &sc) || sc <= 0 || sc > 8)) return usage_err(c, "bad --scale");
    if (ctx_page(c)) return -1;
    /* Optional temporary viewport/scale shaping (restored after capture) */
    int shaped = vw > 0 || vh > 0 || sc > 0;
    if (shaped) {
        long tw = vw > 0 ? vw : (c->have_st && c->st.vp_w > 0 ? c->st.vp_w : 1280);
        long th = vh > 0 ? vh : (c->have_st && c->st.vp_h > 0 ? c->st.vp_h : 800);
        double tsc = sc > 0 ? sc : (c->have_st && c->st.vp_scale > 0 ? c->st.vp_scale : 1.0);
        char mp[160];
        snprintf(mp, sizeof mp, "{\"width\":%ld,\"height\":%ld,\"deviceScaleFactor\":%g,\"mobile\":false}", tw, th, tsc);
        cdp_call(&c->cdp, c->sid, "Emulation.setDeviceMetricsOverride", mp, c->timeout, NULL, NULL);
    }
    int overlay = 0;
    if (marks) { qa_overlay_marks(c, c->tid); overlay = 1; }
    if (ann) { qa_overlay_annotate(c, ann); overlay = 1; }
    sbuf p = {0};
    sb_printf(&p, "{\"format\":\"%s\"", fmt);
    if (qv >= 0 && strcmp(fmt, "png")) sb_printf(&p, ",\"quality\":%ld", qv);
    if (sel) {
        sbuf b = {0};
        js_el(&b, sel, "if(e.scrollIntoViewIfNeeded)e.scrollIntoViewIfNeeded(true);else e.scrollIntoView({block:'center'});"
                       "var r=e.getBoundingClientRect();if(!(r.width>0&&r.height>0))throw new Error('element not visible: '+s);"
                       "return [r.left+scrollX,r.top+scrollY,r.width,r.height]");
        char *r; jv o, v;
        int rc = ctx_eval(c, b.p, &r, &o);
        sb_free(&b);
        if (rc) { if (overlay) qa_overlay_clear(c); sb_free(&p); return -1; }
        json_get(o, "value", &v);
        double cx = json_get_num(v, "0", 0) - pad, cy = json_get_num(v, "1", 0) - pad;
        double cw = json_get_num(v, "2", 1) + pad * 2, ch = json_get_num(v, "3", 1) + pad * 2;
        if (cx < 0) { cw += cx; cx = 0; }
        if (cy < 0) { ch += cy; cy = 0; }
        sb_printf(&p, ",\"clip\":{\"x\":%.2f,\"y\":%.2f,\"width\":%.2f,\"height\":%.2f,\"scale\":%g},\"captureBeyondViewport\":true",
                  cx, cy, cw > 1 ? cw : 1, ch > 1 ? ch : 1, sc > 0 ? sc : 1.0);
        free(r);
    } else if (full) {
        char *r; jv m;
        if (cdp_call(&c->cdp, c->sid, "Page.getLayoutMetrics", NULL, c->timeout, &r, &m)) { if (overlay) qa_overlay_clear(c); sb_free(&p); return -1; }
        double w = json_get_num(m, "cssContentSize.width", json_get_num(m, "contentSize.width", 800));
        double h = json_get_num(m, "cssContentSize.height", json_get_num(m, "contentSize.height", 600));
        free(r);
        sb_printf(&p, ",\"clip\":{\"x\":0,\"y\":0,\"width\":%.0f,\"height\":%.0f,\"scale\":%g},\"captureBeyondViewport\":true", w, h, sc > 0 ? sc : 1.0);
    }
    sb_putc(&p, '}');
    int rc = 0;
    if (c->hold_pid && !shaped) {
        /* the keeper's session carries the device metrics: only its capture has the emulated DPR */
        char tmp[PATH_MAX], rp[PATH_MAX];
        const char *dst = file;
        if (!strcmp(file, "-")) {
            char e[48]; snprintf(e, sizeof e, ".shot%d", (int)getpid());
            if (state_path(c->session, e, tmp, sizeof tmp)) { if (overlay) qa_overlay_clear(c); sb_free(&p); return -1; }
            dst = tmp;
        } else if (file[0] != '/') {
            if (!getcwd(rp, sizeof rp - 2) || strlen(rp) + strlen(file) + 2 >= sizeof rp) { if (overlay) qa_overlay_clear(c); sb_free(&p); return slim_seterr("path too long"); }
            strcat(rp, "/"); strcat(rp, file); dst = rp;
        }
        sbuf x = {0};
        sb_puts(&x, "\"params\":"); sb_puts(&x, p.p); sb_puts(&x, ",\"path\":"); sb_jstrz(&x, dst);
        rc = hold_request(c, "shot", c->tid, 0, NULL, x.p, c->timeout);
        sb_free(&x); sb_free(&p);
        if (overlay) qa_overlay_clear(c);
        if (rc) return -1;
        /* The keeper already wrote the image. Only stdout needs the bytes. */
        struct stat st;
        if (stat(dst, &st) || st.st_size < 0) {
            if (dst == tmp) unlink(tmp);
            return slim_seterr("cannot stat screenshot %s", dst);
        }
        size_t n = (size_t)st.st_size;
        if (dst == tmp) {
            FILE *fp = fopen(tmp, "rb");
            unlink(tmp);
            if (!fp) return slim_seterr("cannot read screenshot");
            char buf[16384];
            size_t len, sent = 0;
            while ((len = fread(buf, 1, sizeof buf, fp)) > 0) {
                if (fwrite(buf, 1, len, stdout) != len) break;
                sent += len;
            }
            fclose(fp);
            if (sent != n) return slim_seterr("screenshot transfer failed");
        }
        out_s(c, "file", file); out_i(c, "bytes", (long long)n); out_s(c, "format", fmt);
        if (strcmp(file, "-")) out_t(c, "%s\t%ld bytes", file, (long)n);
        return 0;
    }
    char *resp; jv res;
    rc = cdp_call(&c->cdp, c->sid, "Page.captureScreenshot", p.p, c->timeout, &resp, &res);
    sb_free(&p);
    if (overlay) qa_overlay_clear(c);
    if (shaped) {
        cdp_call(&c->cdp, c->sid, "Emulation.clearDeviceMetricsOverride", NULL, 2000, NULL, NULL);
        if (c->hold_pid) hold_request(c, "reassert", NULL, 0, NULL, NULL, 0);
    }
    if (rc) return -1;
    rc = save_b64(c, resp, res, file);
    free(resp);
    if (!rc) out_s(c, "format", fmt);
    return rc;
}

int cmd_pdf(ctx_t *c, int argc, char **argv) {
    int land = opt_flag(&argc, argv, "--landscape");
    int bgf = opt_flag(&argc, argv, "--background");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc != 1) return usage_err(c, "pdf FILE [--landscape] [--background]");
    if (ctx_blind(c)) return slim_seterr("session is in blind mode (no rendering): PDF output is unavailable; restart without --blind");
    char p[96];
    snprintf(p, sizeof p, "{\"landscape\":%s,\"printBackground\":%s}", land ? "true" : "false", bgf ? "true" : "false");
    char *resp; jv res;
    if (ctx_call(c, 1, "Page.printToPDF", p, &resp, &res)) return -1;
    int r = save_b64(c, resp, res, argv[0]);
    free(resp);
    return r;
}

static void frame_walk(ctx_t *c, jv node, const char *parent, int depth, int *n) {
    jv f, kids, k;
    if (!json_get(node, "frame", &f)) return;
    char *id = json_get_str(f, "id"), *u = json_get_str(f, "url"), *nm = json_get_str(f, "name");
    if ((*n)++) sb_putc(&c->oj, ',');
    sb_puts(&c->oj, "{\"id\":"); sb_jstrz(&c->oj, id);
    sb_puts(&c->oj, ",\"parent\":"); sb_jstrz(&c->oj, parent);
    sb_puts(&c->oj, ",\"url\":"); sb_jstrz(&c->oj, u);
    sb_puts(&c->oj, ",\"name\":"); sb_jstrz(&c->oj, nm);
    sb_printf(&c->oj, ",\"depth\":%d}", depth);
    out_t(c, "%s%*s%s\t%s%s%s", *n > 1 ? "\n" : "", depth * 2, "", id ? id : "", u ? u : "", nm && *nm ? "\tname=" : "", nm && *nm ? nm : "");
    if (json_get(node, "childFrames", &kids)) {
        size_t pos = 0;
        while (json_next(kids, &pos, NULL, &k)) frame_walk(c, k, id, depth + 1, n);
    }
    free(id); free(u); free(nm);
}

int cmd_frames(ctx_t *c, int argc, char **argv) {
    if (no_args(c, argc, argv, "frames")) return -1;
    char *resp; jv res, t;
    if (ctx_call(c, 1, "Page.getFrameTree", NULL, &resp, &res)) return -1;
    int n = 0;
    sb_puts(&c->oj, ",\"frames\":[");
    if (json_get(res, "frameTree", &t)) frame_walk(c, t, NULL, 0, &n);
    sb_putc(&c->oj, ']');
    free(resp);
    return 0;
}

int cmd_wait(ctx_t *c, int argc, char **argv) {
    int vis = opt_flag(&argc, argv, "--visible");
    int gone = opt_flag(&argc, argv, "--gone");
    const char *txt = opt_val(c, &argc, argv, "--text");
    const char *url = opt_val(c, &argc, argv, "--url");
    const char *by_sel = opt_val(c, &argc, argv, "--selector");
    const char *tos = opt_val(c, &argc, argv, "--timeout-s");
    if (opt_done(c, &argc, argv)) return -1;
    const char *sel = by_sel ? by_sel : (argc == 1 && !txt && !url ? argv[0] : NULL);
    int kinds = (txt != NULL) + (url != NULL) + (sel != NULL);
    if (kinds != 1 || ((by_sel || txt || url) && argc > 0))
        return usage_err(c, "wait (SELECTOR | --selector S | --text T | --url U) [--visible] [--gone] [--timeout MS | --timeout-s S]");
    int to_ms = c->timeout;
    if (tos) {
        double secs = 0;
        if (parse_double(tos, &secs) || secs <= 0 || secs > 3600) return usage_err(c, "bad --timeout-s");
        to_ms = (int)(secs * 1000.0);
    }
    sbuf b = {0};
    const char *label = sel ? sel : txt ? txt : url;
    if (txt) {
        sb_puts(&b, "(function(t){var ok=((document.body&&document.body.innerText)||'').indexOf(t)>=0;return ");
        sb_puts(&b, gone ? "!ok" : "ok");
        sb_puts(&b, "})("); sb_jstrz(&b, txt); sb_putc(&b, ')');
    } else if (url) {
        sb_puts(&b, "(function(u){var ok=location.href.indexOf(u)>=0;return ");
        sb_puts(&b, gone ? "!ok" : "ok");
        sb_puts(&b, "})("); sb_jstrz(&b, url); sb_putc(&b, ')');
    } else {
        sbuf body = {0};
        sb_puts(&body, vis ? "var ok=!!e&&(function(){var r=e.getBoundingClientRect(),st=getComputedStyle(e);"
                             "return r.width>0&&r.height>0&&st.visibility!=='hidden'&&st.display!=='none'})();"
                           : "var ok=!!e;");
        sb_puts(&body, gone ? "return !ok" : "return ok");
        js_find(&b, sel, body.p);
        sb_free(&body);
    }
    long long t0 = now_ms(), dl = t0 + to_ms;
    int r = -1;
    for (;;) {
        char *resp; jv o, v;
        if (ctx_eval(c, b.p, &resp, &o)) break;
        int ok = json_get(o, "value", &v) && json_bool(v);
        free(resp);
        if (ok) { r = 0; break; }
        if (now_ms() >= dl) { slim_seterr("timeout after %d ms waiting for %s%s", to_ms, label, gone ? " to disappear" : ""); break; }
        sleep_ms(50);
    }
    sb_free(&b);
    if (!r) { out_i(c, "ms", now_ms() - t0); out_t(c, "found %s after %lld ms", label, now_ms() - t0); }
    return r;
}

int cmd_wait_load(ctx_t *c, int argc, char **argv) {
    if (no_args(c, argc, argv, "wait-load")) return -1;
    long long t0 = now_ms();
    if (poll_ready(c, 0, t0 + c->timeout)) return -1;
    out_i(c, "ms", now_ms() - t0);
    out_t(c, "loaded after %lld ms", now_ms() - t0);
    return 0;
}

int cmd_wait_idle(ctx_t *c, int argc, char **argv) {
    int idle = opt_ms(c, &argc, argv, "--idle", 500);
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "wait-idle [--idle MS] [--timeout MS]");
    long long t0 = now_ms(), dl = t0 + c->timeout;
    if (ctx_enable(c, "Network")) return -1;
    if (poll_ready(c, 0, dl)) return -1;
    char **ids = NULL; size_t nid = 0, cap = 0;
    long long last = now_ms();
    int r = 0;
    for (;;) {
        long long now = now_ms();
        if (nid == 0 && now - last >= idle) break;
        if (now >= dl) { r = slim_seterr("timeout after %d ms waiting for network idle (%zu requests pending)", c->timeout, nid); break; }
        long long wait = nid ? dl - now : idle - (now - last);
        if (wait > dl - now) wait = dl - now;
        char *m; jv pr, mm;
        int e = cdp_event(&c->cdp, c->sid, "Network.requestWillBeSent|Network.loadingFinished|Network.loadingFailed", (int)(wait > 0 ? wait : 1), &m, &pr, &mm);
        if (e < 0) { r = -1; break; }
        if (e == 0) continue;
        char *rid = json_get_str(pr, "requestId");
        if (rid) {
            size_t i;
            for (i = 0; i < nid && strcmp(ids[i], rid); i++) {}
            if (json_str_eq(mm, "Network.requestWillBeSent")) {
                if (i == nid) {
                    if (nid == cap) { cap = cap ? cap * 2 : 16; ids = xrealloc(ids, cap * sizeof *ids); }
                    ids[nid++] = rid; rid = NULL;
                }
            } else if (i < nid) { free(ids[i]); ids[i] = ids[--nid]; }
            last = now_ms();
        }
        free(rid); free(m);
    }
    for (size_t i = 0; i < nid; i++) free(ids[i]);
    free(ids);
    if (!r) { out_i(c, "ms", now_ms() - t0); out_t(c, "idle after %lld ms", now_ms() - t0); }
    return r;
}

static int lifecycle(ctx_t *c, int argc, char **argv, const char *state) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc > 1) return usage_err(c, "%s [ID]", !strcmp(state, "frozen") ? "freeze" : "thaw");
    char p[48]; snprintf(p, sizeof p, "{\"state\":\"%s\"}", state);
    if (ctx_state(c)) return -1;
    if (argc == 0) {
        if (ctx_call(c, 1, "Page.setWebLifecycleState", p, NULL, NULL)) return -1;
        out_s(c, "id", c->tid); out_s(c, "state", state); out_t(c, "%s %s", c->tid, state);
        return 0;
    }
    char *tid, *sid;
    if (ctx_resolve_target(c, argv[0], &tid)) return -1;
    if (cdp_attach(&c->cdp, tid, c->timeout, &sid)) { free(tid); return -1; }
    int r = cdp_call(&c->cdp, sid, "Page.setWebLifecycleState", p, c->timeout, NULL, NULL);
    cdp_detach(&c->cdp, sid, 2000);
    free(sid);
    if (!r) { out_s(c, "id", tid); out_s(c, "state", state); out_t(c, "%s %s", tid, state); }
    free(tid);
    return r;
}
int cmd_freeze(ctx_t *c, int argc, char **argv) { return lifecycle(c, argc, argv, "frozen"); }
int cmd_thaw(ctx_t *c, int argc, char **argv) { return lifecycle(c, argc, argv, "active"); }

int cmd_context_new(ctx_t *c, int argc, char **argv) {
    const char *url = opt_val(c, &argc, argv, "--url");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "context-new [--url URL]");
    char *resp; jv res;
    if (ctx_call(c, 0, "Target.createBrowserContext", "{\"disposeOnDetach\":false}", &resp, &res)) return -1;
    char *id = json_get_str(res, "browserContextId");
    free(resp);
    if (!id) return slim_seterr("no browserContextId");
    out_s(c, "context", id);
    out_t(c, "%s", id);
    if (url) {
        char *argv2[4] = {(char *)url, "--context", id, NULL};
        sbuf saved_t = c->ot; memset(&c->ot, 0, sizeof c->ot);
        int r = cmd_open(c, 3, argv2);
        sb_free(&c->ot); c->ot = saved_t;
        if (r) { free(id); return -1; }
        out_t(c, "\t%s", c->tid);
    }
    free(id);
    return 0;
}

int cmd_context_close(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv)) return -1;
    if (argc != 1) return usage_err(c, "context-close ID|NAME");
    char *resolved = NULL;
    const char *id = argv[0];
    if (qa_context_resolve(c, argv[0], 0, &resolved) == 0 && resolved) id = resolved;
    sbuf p = {0};
    sb_puts(&p, "{\"browserContextId\":"); sb_jstrz(&p, id); sb_putc(&p, '}');
    int r = ctx_call(c, 0, "Target.disposeBrowserContext", p.p, NULL, NULL);
    sb_free(&p);
    if (!r) qa_context_forget(c, argv[0]);
    free(resolved);
    if (r) return -1;
    if (c->sid) { free(c->sid); c->sid = NULL; free(c->tid); c->tid = NULL; c->reminimize = 0; c->page_on = c->net_on = c->rt_on = 0; }
    out_s(c, "context", argv[0]); out_t(c, "closed context %s", argv[0]);
    return 0;
}

int cmd_contexts(ctx_t *c, int argc, char **argv) {
    if (no_args(c, argc, argv, "contexts")) return -1;
    char *resp; jv res, a, v;
    if (ctx_call(c, 0, "Target.getBrowserContexts", NULL, &resp, &res)) return -1;
    if (json_get(res, "browserContextIds", &a)) {
        out_raw(c, "contexts", a.p, a.n);
        size_t pos = 0; int n = 0;
        while (json_next(a, &pos, NULL, &v)) { out_t(c, "%s", n++ ? "\n" : ""); sb_jv_text(&c->ot, v); }
    }
    free(resp);
    return 0;
}
