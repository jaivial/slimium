/* Context, option parsing, output and connection helpers shared by commands. */
#include "cmd.h"
#include "gov.h"
#include "hold.h"
#include "interact.h"
#include "qa.h"
#include <ctype.h>
#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

int usage_err(ctx_t *c, const char *fmt, ...) {
    char tmp[400];
    va_list ap; va_start(ap, fmt);
    vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    c->usage = 1;
    return slim_seterr("%s", tmp);
}

static void rm_args(int *argc, char **argv, int i, int k) {
    for (int j = i; j + k <= *argc; j++) argv[j] = argv[j + k];
    *argc -= k;
}

const char *opt_val(ctx_t *c, int *argc, char **argv, const char *name) {
    size_t nl = strlen(name);
    const char *v = NULL;
    for (int i = 0; i < *argc; i++) {
        if (!strcmp(argv[i], "--")) break;
        if (!strncmp(argv[i], name, nl) && argv[i][nl] == '=') { v = argv[i] + nl + 1; rm_args(argc, argv, i, 1); i--; continue; }
        if (!strcmp(argv[i], name)) {
            if (i + 1 >= *argc) { usage_err(c, "option %s needs a value", name); return NULL; }
            v = argv[i + 1]; rm_args(argc, argv, i, 2); i--;
        }
    }
    return v;
}
int opt_flag(int *argc, char **argv, const char *name) {
    int f = 0;
    for (int i = 0; i < *argc; i++) {
        if (!strcmp(argv[i], "--")) break;
        if (!strcmp(argv[i], name)) { f = 1; rm_args(argc, argv, i, 1); i--; }
    }
    return f;
}
int opt_done(ctx_t *c, int *argc, char **argv) {
    if (c->usage) return -1;
    for (int i = 0; i < *argc; i++) {
        if (!strcmp(argv[i], "--")) { rm_args(argc, argv, i, 1); break; }
        if (argv[i][0] == '-' && argv[i][1] == '-' && argv[i][2]) return usage_err(c, "unknown option %s", argv[i]);
    }
    return 0;
}
int opt_ms(ctx_t *c, int *argc, char **argv, const char *name, int def) {
    const char *v = opt_val(c, argc, argv, name);
    long n;
    if (!v) return def;
    if (parse_int(v, &n) || n < 0 || n > 86400000) { usage_err(c, "bad value for %s: %s", name, v); return def; }
    return (int)n;
}

/* ---- output ---- */
static void key(ctx_t *c, const char *k) { sb_putc(&c->oj, ','); sb_jstrz(&c->oj, k); sb_putc(&c->oj, ':'); }
void out_s(ctx_t *c, const char *k, const char *v) { key(c, k); sb_jstrz(&c->oj, v); }
void out_sn(ctx_t *c, const char *k, const char *v, size_t n) { key(c, k); sb_jstr(&c->oj, v, n); }
void out_i(ctx_t *c, const char *k, long long v) { key(c, k); sb_printf(&c->oj, "%lld", v); }
void out_d(ctx_t *c, const char *k, double v) { key(c, k); sb_printf(&c->oj, "%.10g", v); }
void out_b(ctx_t *c, const char *k, int v) { key(c, k); sb_puts(&c->oj, v ? "true" : "false"); }
void out_raw(ctx_t *c, const char *k, const char *j, size_t n) { key(c, k); if (n) sb_add(&c->oj, j, n); else sb_puts(&c->oj, "null"); }
void out_t(ctx_t *c, const char *fmt, ...) {
    char tmp[1024];
    va_list ap; va_start(ap, fmt);
    int k = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (k < 0) return;
    if ((size_t)k < sizeof tmp) { sb_add(&c->ot, tmp, (size_t)k); return; }
    sb_reserve(&c->ot, (size_t)k);
    va_start(ap, fmt);
    vsnprintf(c->ot.p + c->ot.n, (size_t)k + 1, fmt, ap);
    va_end(ap);
    c->ot.n += (size_t)k;
}

/* ---- connection ---- */

/* Per-agent current tab (SLIM_AGENT=NAME, or `auto` = the nearest ancestor that is not a
 * shell, like cu's sessions). Each agent keeps its own current tab in
 * <state>/<session>.agent-<id> ("<targetId> <pid> <starttime>"), and its first command opens a
 * tab of its own, so parallel agents on one browser never drive each other's page. */
static unsigned long long pid_start(int pid) {
    char p[64], b[1024];
    snprintf(p, sizeof p, "/proc/%d/stat", pid);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    char *r = strrchr(b, ')');
    if (!r) return 0;
    unsigned long long v = 0; int field = 2;
    for (char *s = r + 1; *s && field < 22; s++) if (*s == ' ') { field++; if (field == 22) v = strtoull(s + 1, NULL, 10); }
    return v;
}
static int ppid_of_pid(int pid, char *comm, size_t cn) {
    char p[64], b[1024];
    snprintf(p, sizeof p, "/proc/%d/stat", pid);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    size_t n = fread(b, 1, sizeof b - 1, f); fclose(f); b[n] = 0;
    char *l = strchr(b, '('), *r = strrchr(b, ')');
    if (!l || !r) return 0;
    size_t k = (size_t)(r - l - 1); if (k >= cn) k = cn - 1;
    memcpy(comm, l + 1, k); comm[k] = 0;
    return atoi(r + 4);
}
static int agent_owner(void) {
    static const char *const shells[] = {"sh", "bash", "zsh", "dash", "fish", "timeout", "env", "xargs", "cgrun", "systemd-run", NULL};
    char comm[64];
    int pid = getppid();
    for (int depth = 0; pid > 1 && depth < 16; depth++) {
        int pp = ppid_of_pid(pid, comm, sizeof comm);
        int shell = 0;
        for (int i = 0; shells[i]; i++) if (!strcmp(comm, shells[i])) shell = 1;
        if (!shell) return pid;
        pid = pp;
    }
    return getppid();
}
/* Agent id for this process, or NULL when per-agent tabs are off. Static storage. */
static const char *agent_id(int *owner) {
    static char id[80]; static int done, own;
    if (!done) {
        done = 1;
        const char *e = getenv("SLIM_AGENT");
        if (e && *e && strcmp(e, "0") && strcmp(e, "off")) {
            if (!strcmp(e, "auto")) {
                own = agent_owner();
                snprintf(id, sizeof id, "p%d-%llu", own, pid_start(own));
            } else {
                size_t k = 0;
                for (; *e && k + 1 < sizeof id; e++) id[k++] = (isalnum((unsigned char)*e) || *e == '-' || *e == '_') ? *e : '_';
                id[k] = 0;
                own = 0;
            }
        }
    }
    if (owner) *owner = own;
    return id[0] ? id : NULL;
}
static int agent_path(ctx_t *c, char *p, size_t n) {
    const char *a = agent_id(NULL);
    if (!a || c->port) return -1;
    char ext[100]; snprintf(ext, sizeof ext, ".agent-%s", a);
    return state_path(c->session, ext, p, (unsigned)n);
}
int ctx_agent_active(ctx_t *c) { return !c->port && agent_id(NULL) != NULL; }
/* Replace st.target with this agent's own tab (NULL when it has none yet). */
static void agent_overlay(ctx_t *c) {
    char p[4096], *d; size_t n;
    if (agent_path(c, p, sizeof p)) return;
    state_set(&c->st.target, NULL);
    if (read_file(p, &d, &n, 4096)) return;
    char tid[64] = "";
    if (sscanf(d, "%63s", tid) == 1 && tid[0]) state_set(&c->st.target, tid);
    free(d);
}
static int agent_save(ctx_t *c, const char *tid) {
    char p[4096], b[160];
    if (agent_path(c, p, sizeof p)) return -1;
    int own = 0; agent_id(&own);
    int k = snprintf(b, sizeof b, "%s %d %llu\n", tid, own, own ? pid_start(own) : 0ULL);
    return write_file(p, b, (size_t)k, 1);
}
/* Close the tabs of agents whose process is gone; returns how many. */
int ctx_agent_gc(ctx_t *c) {
    char dir[3072];
    if (c->port || state_dir(dir, sizeof dir)) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    char pre[128]; snprintf(pre, sizeof pre, "%s.agent-", c->session);
    size_t pl = strlen(pre);
    struct dirent *de; int closed = 0;
    while ((de = readdir(d))) {
        if (strncmp(de->d_name, pre, pl)) continue;
        char p[4096], *b; size_t n;
        if (snprintf(p, sizeof p, "%s/%s", dir, de->d_name) >= (int)sizeof p || read_file(p, &b, &n, 4096)) continue;
        char tid[64] = ""; int pid = 0; unsigned long long st = 0;
        int got = sscanf(b, "%63s %d %llu", tid, &pid, &st);
        free(b);
        if (got < 3 || pid <= 0) continue;          /* named agents live until removed */
        if (pid_start(pid) == st && st) continue;    /* still running */
        if (tid[0] && ctx_browser(c) == 0) {
            char q[128]; snprintf(q, sizeof q, "{\"targetId\":\"%s\"}", tid);
            if (cdp_call(&c->cdp, NULL, "Target.closeTarget", q, 5000, NULL, NULL) == 0) closed++;
        }
        unlink(p);
    }
    closedir(d);
    return closed;
}

int ctx_state(ctx_t *c) {
    if (c->port || c->have_st) return 0;
    if (state_load(c->session, &c->st)) return -1;
    c->have_st = 1;
    if (ctx_agent_active(c)) agent_overlay(c);
    return 0;
}

int ctx_state_reload(ctx_t *c) {
    if (c->port) return 0;
    if (!c->have_st) return ctx_state(c);
    slim_state f;
    if (state_load(c->session, &f)) return -1;
    state_free(&c->st);
    c->st = f;
    if (ctx_agent_active(c)) agent_overlay(c);
    return 0;
}

/* runs every ~100 ms while a command waits for DevTools: accept beforeunload (and other dialogs
 * by policy) without a keeper, and fail fast when a manual dialog blocks the page */
static int ctx_hook(void *ud) {
    ctx_t *c = ud;
    if (c->bu_accept && c->sid) {
        char *m; jv pr;
        while (cdp_event(&c->cdp, c->sid, "Page.javascriptDialogOpening", 0, &m, &pr, NULL) == 1) {
            char *type = json_get_str(pr, "type"), *msg = json_get_str(pr, "message");
            const char *act = dlg_action(c->have_st ? c->st.dlg : NULL, type ? type : "alert");
            int rc = 0;
            if (!strcmp(act, "manual")) rc = slim_seterr("a JavaScript %s dialog \"%.120s\" is open (dialog policy: manual)", type ? type : "?", msg ? msg : "");
            else cdp_send(&c->cdp, c->sid, "Page.handleJavaScriptDialog", !strcmp(act, "accept") ? "{\"accept\":true}" : "{\"accept\":false}", NULL);
            free(type); free(msg); free(m);
            if (rc) return -1;
        }
    }
    if (c->hold_pid && c->tid && !c->allow_dialog) {
        char d[320];
        if (hold_pending(c->session, c->tid, d, sizeof d)) return slim_seterr("%s", d);
    }
    return 0;
}


/* Save the session state. With a per-agent tab overlaid on st.target, the file keeps the
 * session's own current tab: an agent never moves the default tab of the session. */
int ctx_save_state(ctx_t *c) {
    if (!ctx_agent_active(c)) return state_save(&c->st);
    slim_state disk;
    char *mine = c->st.target ? xstrdup(c->st.target) : NULL;
    if (state_load(c->session, &disk) == 0) { state_set(&c->st.target, disk.target); state_free(&disk); }
    else state_set(&c->st.target, NULL);
    int r = state_save(&c->st);
    state_set(&c->st.target, mine);
    free(mine);
    return r;
}

static void st_save_ws(ctx_t *c, const char *url) {
    slim_state f;
    if (state_load(c->session, &f) == 0) { state_free(&c->st); c->st = f; if (ctx_agent_active(c)) agent_overlay(c); }
    state_set(&c->st.ws, url);
    ctx_save_state(c);
}

int ctx_browser(ctx_t *c) {
    if (c->connected && c->cdp.open) return 0;
    if (c->connected) ctx_disconnect(c);
    if (ctx_state(c)) return -1;
    int port = c->port ? c->port : c->st.port;
    char *url = NULL;
    int ctimeout = c->timeout < 5000 ? c->timeout : 5000;
    if (c->have_st && c->st.ws && cdp_connect(&c->cdp, c->st.ws, ctimeout) == 0) {
        c->connected = 1;
    } else {
        if (cdp_browser_url(port, ctimeout, &url, NULL)) {
            if (c->have_st) return slim_seterr("browser of session '%s' is not running (port %d)", c->session, port);
            return -1;
        }
        if (cdp_connect(&c->cdp, url, ctimeout)) { free(url); return -1; }
        c->connected = 1;
        if (c->have_st) st_save_ws(c, url);
        free(url);
    }
    c->cdp.hook = ctx_hook; c->cdp.hook_ud = c;
    if (c->have_st && c->st.dldir) {
        sbuf p = {0};
        sb_puts(&p, "{\"behavior\":\"allow\",\"downloadPath\":"); sb_jstrz(&p, c->st.dldir); sb_putc(&p, '}');
        cdp_call(&c->cdp, NULL, "Browser.setDownloadBehavior", p.p, c->timeout, NULL, NULL);
        sb_free(&p);
    }
    return 0;
}

/* Headless shell gives each target its own visible window. Unlike desktop
 * Chrome, switching targets does not hide the old one. Let Chromium evict
 * its compositor tiles, without discarding the document or freezing JS.
 * Never minimize a shared window, a pinned page or a user-owned browser. */
static long long shell_window(ctx_t *c, const char *tid, long long foreground, int *restored) {
    int hide = foreground >= 0;
    sbuf p = {0};
    sb_puts(&p, "{\"targetId\":"); sb_jstrz(&p, tid); sb_putc(&p, '}');
    char *raw; jv res, id;
    long long window = -1;
    int ms = c->timeout < 1000 ? c->timeout : 1000;
    if (hide) {
        if (cdp_call(&c->cdp, NULL, "Target.getTargetInfo", p.p, ms, &raw, &res)) goto done;
        char *url = json_get_str(res, "targetInfo.url");
        int skip = !url || slim_pinned_url(url);
        free(url); free(raw);
        if (skip) goto done;
    }
    if (!cdp_call(&c->cdp, NULL, "Browser.getWindowForTarget", p.p, ms, &raw, &res)) {
        if (json_get(res, "windowId", &id)) window = json_int(id, -1);
        int change = json_streq_path(res, "bounds.windowState", hide ? "normal" : "minimized");
        free(raw);
        if (change && window >= 0 && window != foreground) {
            sb_reset(&p);
            sb_printf(&p, "{\"windowId\":%lld,\"bounds\":{\"windowState\":\"%s\"}}",
                      window, hide ? "minimized" : "normal");
            if (cdp_call(&c->cdp, NULL, "Browser.setWindowBounds", p.p, ms, NULL, NULL))
                window = -1;
            else if (restored) *restored = 1;
        }
    }
done:
    sb_free(&p);
    return window;
}

static void shell_focus(ctx_t *c, const char *tid, int change_current) {
    if (!c->have_st || c->port || c->st.attached || c->st.user || !c->st.headless ||
        !c->st.engine || !c->st.profile || !strcmp(c->st.profile, "off") ||
        !strcmp(c->st.profile, "0")) return;
    const char *keep = getenv("SLIM_KEEP_BG_FLAGS");
    if (keep && !strcmp(keep, "1")) return;
    const char *exe = path_base(c->st.engine);
    if (!strstr(exe, "headless-shell") && !strstr(exe, "headless_shell")) return;
    const char *old = c->st.target;
    /* A --tab override can address a minimized target without switching.
     * Only change the previous window when the caller moves the cursor. */
    int temporary = c->tab && old && strcmp(old, tid);
    long long window = shell_window(c, tid, -1, temporary ? &c->reminimize : NULL);
    if (window < 0 || !change_current || (old && !strcmp(old, tid))) return;
    if (old) {
        shell_window(c, old, window, NULL);
    } else if (!ctx_agent_active(c)) {
        /* MCP may have navigated the initial tab by ID, without setting a
         * current target. Only infer the previous tab when unambiguous. */
        char *raw, *other = NULL;
        jv arr, item;
        size_t pos = 0;
        if (ctx_targets(c, &raw, &arr)) return;
        while (json_next(arr, &pos, NULL, &item)) {
            if (!json_streq_path(item, "type", "page") || json_streq_path(item, "targetId", tid)) continue;
            if (other) { free(other); other = NULL; break; }
            other = json_get_str(item, "targetId");
        }
        free(raw);
        if (other) shell_window(c, other, window, NULL);
        free(other);
    }
}

/* A scoped --tab command should not leave every inspected tab visible.
 * Do not undo a concurrent switch to this tab in the same session. */
static void shell_release(ctx_t *c) {
    if (!c->reminimize) return;
    c->reminimize = 0;
    if (!c->tid || !c->connected || !c->cdp.open) return;
    slim_state disk;
    if (state_load(c->session, &disk)) return;
    int selected = disk.target && !strcmp(disk.target, c->tid);
    state_free(&disk);
    if (!selected) shell_window(c, c->tid, 0, NULL);
}

void ctx_reset_page(ctx_t *c) {
    shell_release(c);
    if (c->sid && c->connected) cdp_detach(&c->cdp, c->sid, 2000);
    free(c->sid); c->sid = NULL;
    free(c->tid); c->tid = NULL;
    c->page_on = c->net_on = c->rt_on = 0;
}

void ctx_disconnect(ctx_t *c) {
    shell_release(c);
    free(c->sid); c->sid = NULL;
    free(c->tid); c->tid = NULL;
    c->page_on = c->net_on = c->rt_on = 0;
    if (c->connected) cdp_close(&c->cdp);
    c->connected = 0;
}

int ctx_set_target(ctx_t *c, const char *tid) {
    if (ctx_agent_active(c) && c->have_st) {
        state_set(&c->st.target, tid);
        return agent_save(c, tid);
    }
    if (c->have_st && (!c->st.target || strcmp(c->st.target, tid))) {
        slim_state f;   /* merge: another process may have changed emulation meanwhile */
        if (state_load(c->session, &f) == 0) { state_free(&c->st); c->st = f; }
        state_set(&c->st.target, tid);
        return ctx_save_state(c);
    }
    return 0;
}

int ctx_targets(ctx_t *c, char **resp, jv *arr) {
    jv res;
    if (ctx_browser(c)) return -1;
    if (cdp_call(&c->cdp, NULL, "Target.getTargets", NULL, c->timeout, resp, &res)) return -1;
    if (!json_get(res, "targetInfos", arr)) { free(*resp); return slim_seterr("Target.getTargets: bad response"); }
    return 0;
}

static int is_page(jv t) {
    if (!json_streq_path(t, "type", "page")) return 0;
    jv u;
    if (json_get(t, "url", &u) && u.n > 12 && !memcmp(u.p, "\"devtools://", 12)) return 0;
    return 1;
}

int ctx_resolve_target(ctx_t *c, const char *prefix, char **tid) {
    char *resp; jv arr, t; size_t pos = 0;
    if (ctx_targets(c, &resp, &arr)) return -1;
    size_t pl = strlen(prefix);
    char *found = NULL; int n = 0;
    while (json_next(arr, &pos, NULL, &t)) {
        char *id = json_get_str(t, "targetId");
        if (!id) continue;
        if (!strcasecmp(id, prefix)) { free(found); found = id; n = 1; break; }
        if (pl >= 1 && !strncasecmp(id, prefix, pl)) { n++; free(found); found = id; }
        else free(id);
    }
    free(resp);
    if (n == 0) {
        free(found);
        int w = qa_wake_if_suspended(c, prefix, &found);
        if (w < 0) return -1;
        if (w > 0) { *tid = found; return 0; }
        return slim_seterr("no tab with id '%s'", prefix);
    }
    if (n > 1) { free(found); return slim_seterr("tab id prefix '%s' is ambiguous", prefix); }
    *tid = found;
    return 0;
}

/* Apply the session emulation in this command's own DevTools session (no keeper, or stateless
 * --port). Short bounded timeouts: never block a command for long. */
int emu_apply_sync(ctx_t *c, int full) {
    slim_state *s = &c->st;
    int headless_fix = c->have_st && s->headless;
    if (!full && s->vp_w <= 0 && !s->ua && !s->ua_preset && !s->offline && !s->block && !headless_fix) return 0;
    int to = c->timeout < 3000 ? c->timeout : 3000;
    char *base = NULL, *ver = NULL;
    if (!s->ua && (s->ua_preset || headless_fix)) {
        char *resp; jv res;
        if (cdp_call(&c->cdp, NULL, "Browser.getVersion", NULL, to, &resp, &res) == 0) {
            base = json_get_str(res, "userAgent");
            char *pr = json_get_str(res, "product"), *sl = pr ? strchr(pr, '/') : NULL;
            if (sl) ver = xstrdup(sl + 1);
            free(pr); free(resp);
        }
    }
    emu_step st[EMU_MAX];
    int n = emu_plan(s, base, ver, full, 0, c->net_on, st);
    free(base); free(ver);
    long ids[EMU_MAX]; int k = 0, rc = 0;
    for (int i = 0; i < n && !rc; i++) {
        if (!strcmp(st[i].m, "Network.enable")) c->net_on = 1;
        if (!strcmp(st[i].m, "Network.disable")) c->net_on = 0;
        if (cdp_send(&c->cdp, c->sid, st[i].m, st[i].p, &ids[k++])) rc = -1;
    }
    emu_plan_free(st, n);
    for (int i = 0; i < k && !rc; i++)
        if (cdp_wait(&c->cdp, ids[i], c->sid, to, NULL, NULL)) rc = -1;
    return rc ? slim_seterr("applying emulation: %s", slim_errmsg()) : 0;
}

int ctx_tap(ctx_t *c, double x, double y, int taps) {
    if (!c->have_st || !emu_touch(&c->st)) return 1;
    char p[160];
    /* a hidden tab (e.g. behind a popup) never acknowledges touch input: show it first */
    if (cdp_call(&c->cdp, c->sid, "Page.bringToFront", NULL, c->timeout < 3000 ? c->timeout : 3000, NULL, NULL)) return -1;
    for (int i = 0; i < taps; i++) {
        long a, b;
        snprintf(p, sizeof p, "{\"type\":\"touchStart\",\"touchPoints\":[{\"x\":%.2f,\"y\":%.2f}]}", x, y);
        if (cdp_send(&c->cdp, c->sid, "Input.dispatchTouchEvent", p, &a) ||
            cdp_send(&c->cdp, c->sid, "Input.dispatchTouchEvent", "{\"type\":\"touchEnd\",\"touchPoints\":[]}", &b) ||
            cdp_wait(&c->cdp, a, c->sid, c->timeout, NULL, NULL) || cdp_wait(&c->cdp, b, c->sid, c->timeout, NULL, NULL))
            return slim_seterr("touch tap: %s", slim_errmsg());
    }
    return 0;
}

static int apply_emulation(ctx_t *c) {
    if (!c->have_st) return 0;
    int r = hold_ready(c);
    if (r <= 0) return r;
    return emu_apply_sync(c, 0);
}

int emu_commit(ctx_t *c) {
    if (c->have_st) {
        c->st.gen++;
        if (ctx_save_state(c)) return -1;
        int r = hold_ready(c);
        if (r <= 0) return r;
    }
    if (ctx_page(c)) return -1;
    return emu_apply_sync(c, 1);
}

int ctx_page(ctx_t *c) {
    if (c->sid) return 0;
    if (ctx_browser(c)) return -1;
    char *want = NULL;
    if (c->new_tab || c->context) {
        char *bctx = NULL;
        if (c->context && qa_context_resolve(c, c->context, 1, &bctx)) return -1;
        if (!c->new_tab && bctx) {
            /* Reuse existing tab in named context if one exists */
            char *resp; jv arr, t; size_t pos = 0;
            if (ctx_targets(c, &resp, &arr) == 0) {
                while (json_next(arr, &pos, NULL, &t)) {
                    if (!is_page(t)) continue;
                    char *bc = json_get_str(t, "browserContextId");
                    if (bc && !strcmp(bc, bctx)) { want = json_get_str(t, "targetId"); free(bc); break; }
                    free(bc);
                }
                free(resp);
            }
        }
        if (!want) {
            sbuf p = {0};
            sb_puts(&p, "{\"url\":\"about:blank\"");
            if (bctx) { sb_puts(&p, ",\"browserContextId\":"); sb_jstrz(&p, bctx); }
            sb_putc(&p, '}');
            char *resp; jv res;
            int r = cdp_call(&c->cdp, NULL, "Target.createTarget", p.p, c->timeout, &resp, &res);
            sb_free(&p); free(bctx);
            if (r) return -1;
            want = json_get_str(res, "targetId");
            free(resp);
            if (!want) return slim_seterr("could not create a tab");
        } else free(bctx);
        c->new_tab = 0;
        if (cdp_attach(&c->cdp, want, c->timeout, &c->sid)) { free(want); return -1; }
    } else {
        /* A new agent, or one whose tab is gone, gets a fresh tab of its own instead of
         * whatever page the browser lists first (another agent's). */
        int agent = ctx_agent_active(c) && !c->tab;
        if (c->tab) { if (ctx_resolve_target(c, c->tab, &want)) return -1; }
        else if (c->have_st && c->st.target) want = xstrdup(c->st.target);
        if (want && cdp_attach(&c->cdp, want, c->timeout, &c->sid)) {
            if (c->tab) { free(want); return -1; }
            free(want); want = NULL; /* stale current tab: fall back */
        }
        if (!want) {
            char *resp; jv arr, t; size_t pos = 0;
            if (!agent) {
                if (ctx_targets(c, &resp, &arr)) return -1;
                while (json_next(arr, &pos, NULL, &t)) if (is_page(t)) { want = json_get_str(t, "targetId"); break; }
                free(resp);
            }
            if (!want) {
                jv res;
                if (cdp_call(&c->cdp, NULL, "Target.createTarget", "{\"url\":\"about:blank\"}", c->timeout, &resp, &res)) return -1;
                want = json_get_str(res, "targetId");
                free(resp);
                if (!want) return slim_seterr("could not create a tab");
            }
            if (cdp_attach(&c->cdp, want, c->timeout, &c->sid)) { free(want); return -1; }
        }
    }
    c->tid = want;
    if (!c->st.target || strcmp(c->st.target, want))
        shell_focus(c, want, !c->tab && !c->context);
    if (!c->tab && !c->context) ctx_set_target(c, want);
    if (apply_emulation(c)) return -1;
    /* A tab hibernated by the governor: bring it back synchronously, before the command reads
     * the page (zero race, no "first command sees about:blank"). */
    if (c->have_st && c->st.udd) {
        char p[4096], *h; size_t n;
        snprintf(p, sizeof p, "%s/.slimium-hibernated", c->st.udd);
        if (read_file(p, &h, &n, 1 << 20) == 0) {
            size_t tl = strlen(c->tid);
            sbuf keep = {0};
            int restored = 0;
            for (char *l = h; l && *l;) {
                char *nl = strchr(l, '\n');
                size_t ll = nl ? (size_t)(nl - l) : strlen(l);
                if (!restored && ll > tl && !strncmp(l, c->tid, tl) && l[tl] == ' ') {
                    long long eid = -1; long sx = 0, sy = 0;
                    sscanf(l + tl + 1, "%lld %ld %ld", &eid, &sx, &sy);
                    if (eid >= 0 && ctx_enable(c, "Page") == 0) {
                        char q[64]; snprintf(q, sizeof q, "{\"entryId\":%lld}", eid);
                        cdp_flush(&c->cdp, c->sid, "Page.loadEventFired");
                        if (cdp_call(&c->cdp, c->sid, "Page.navigateToHistoryEntry", q, 5000, NULL, NULL) == 0) {
                            ctx_wait_load(c, "Page.loadEventFired", c->timeout < 10000 ? c->timeout : 10000);
                            if (sx || sy) {
                                char js[96]; jv tmp;
                                snprintf(js, sizeof js, "window.scrollTo(%ld,%ld)", sx, sy);
                                ctx_eval_in(c, c->sid, js, NULL, &tmp);
                            }
                        }
                    }
                    restored = 1;
                } else if (ll > 0) {
                    sb_add(&keep, l, ll);
                    sb_putc(&keep, '\n');
                }
                l = nl ? nl + 1 : NULL;
            }
            if (restored) {
                if (keep.n) write_file(p, keep.p, keep.n, 1); else unlink(p);
            }
            sb_free(&keep);
            free(h);
        }
    }
    char d[320];
    if (c->hold_pid && !c->allow_dialog && hold_pending(c->session, c->tid, d, sizeof d)) return slim_seterr("%s", d);
    return 0;
}

int ctx_blind(ctx_t *c) {
    if (c->port) return 0;
    if (!c->have_st && ctx_state(c)) return 0;
    return c->have_st && c->st.blind;
}

static int render_blocked(const char *method) {
    return !strcmp(method, "Page.captureScreenshot") || !strcmp(method, "Page.printToPDF") ||
           !strcmp(method, "Page.startScreencast") || !strcmp(method, "Page.captureSnapshot");
}

int ctx_call(ctx_t *c, int page, const char *method, const char *params, char **resp, jv *res) {
    if (page ? ctx_page(c) : ctx_browser(c)) return -1;
    if (render_blocked(method) && c->have_st && c->st.blind)
        return slim_seterr("session is in blind mode (no rendering): %s is unavailable; restart without --blind", method);
    return cdp_call(&c->cdp, page ? c->sid : NULL, method, params, c->timeout, resp, res);
}

int ctx_enable(ctx_t *c, const char *domain) {
    int *flag = !strcmp(domain, "Page") ? &c->page_on : !strcmp(domain, "Network") ? &c->net_on : &c->rt_on;
    if (*flag) return 0;
    if (ctx_page(c)) return -1;
    char m[64]; snprintf(m, sizeof m, "%s.enable", domain);
    if (cdp_call(&c->cdp, c->sid, m, NULL, c->timeout, NULL, NULL)) return -1;
    *flag = 1;
    return 0;
}

static int exception_err(jv res) {
    jv ex;
    if (!json_get(res, "exceptionDetails", &ex)) return 0;
    char *d = json_get_str(ex, "exception.description");
    if (!d) d = json_get_str(ex, "exception.value");
    if (!d) d = json_get_str(ex, "text");
    char *nl = d ? strchr(d, '\n') : NULL;
    if (nl) *nl = 0;
    const char *m = d ? d : "JavaScript exception";
    if (!strncmp(m, "Error: ", 7)) m += 7;
    const char *q = strstr(m, "' is not a valid selector");
    if (q && strstr(m, "SyntaxError")) {
        const char *st = q;
        while (st > m && !(st[-1] == '\'' && st - 1 > m && st[-2] == ' ')) st--;
        slim_seterr("bad selector '%.*s'", (int)(q - st), st);
    } else slim_seterr("%s", m);
    free(d);
    return -1;
}

int ctx_eval_in(ctx_t *c, const char *sid, const char *expr, char **resp, jv *robj) {
    sbuf p = {0};
    sb_puts(&p, "{\"expression\":"); sb_jstrz(&p, expr);
    sb_puts(&p, ",\"returnByValue\":true,\"awaitPromise\":true,\"userGesture\":true}");
    jv res; char *r;
    long long dl = now_ms() + (c->timeout < 3000 ? c->timeout : 3000);
    int rc, tries = 0;
    /* during navigation, or for a page woken from a frozen/background state, the default
     * context can be briefly unknown: enable Runtime once (reports contexts) and retry */
    while ((rc = cdp_call(&c->cdp, sid, "Runtime.evaluate", p.p, c->timeout, &r, &res)) &&
           strstr(slim_errmsg(), "execution context") && now_ms() < dl) {
        if (tries++ == 0 && sid == c->sid && !c->rt_on) {
            if (cdp_call(&c->cdp, sid, "Runtime.enable", NULL, c->timeout, NULL, NULL) == 0) c->rt_on = 1;
            cdp_flush(&c->cdp, sid, "Runtime.consoleAPICalled|Runtime.executionContextCreated");
        } else sleep_ms(50);
    }
    sb_free(&p);
    if (rc) return -1;
    if (exception_err(res)) { free(r); return -1; }
    if (!json_get(res, "result", robj)) { robj->p = "{}"; robj->n = 2; robj->t = J_OBJ; }
    if (resp) *resp = r; else free(r);
    return 0;
}

int ctx_eval(ctx_t *c, const char *expr, char **resp, jv *robj) {
    int ref = interact_eval_ref(c, expr, resp, robj);
    if (ref) return ref < 0 ? -1 : 0;
    if (ctx_page(c)) return -1;
    return ctx_eval_in(c, c->sid, expr, resp, robj);
}

int ctx_wait_load(ctx_t *c, const char *events, int ms) {
    char *m;
    int r = cdp_event(&c->cdp, c->sid, events, ms, &m, NULL, NULL);
    if (r < 0) return -1;
    if (r == 0) return slim_seterr("timeout after %d ms waiting for page load", ms);
    free(m);
    return 0;
}

void js_str(sbuf *b, const char *s) { sb_jstrz(b, s); }

static void js_sel(sbuf *b, const char *sel, const char *body, int must) {
    interact_js_sel(b, sel, body, must);
}
void js_el(sbuf *b, const char *sel, const char *body) { js_sel(b, sel, body, 1); }
void js_find(sbuf *b, const char *sel, const char *body) { js_sel(b, sel, body, 0); }

int ctx_attach(ctx_t *c, const char *tid, int background) {
    if (ctx_browser(c)) return -1;
    char *sid;
    if (cdp_attach(&c->cdp, tid, c->timeout, &sid)) return -1;
    ctx_reset_page(c);
    c->sid = sid;
    c->tid = xstrdup(tid);
    c->tab = NULL;
    if (!background) shell_focus(c, tid, 1);
    ctx_set_target(c, tid);
    return apply_emulation(c);
}

/* Does /proc/pid/cmdline contain the switch arg? Chromium rewrites its cmdline into one
 * space-joined string (setproctitle), so NULs and spaces are both treated as separators. */
int proc_has_arg(int pid, const char *arg, int *is_child) {
    char p[64], *cl; size_t n;
    snprintf(p, sizeof p, "/proc/%d/cmdline", pid);
    if (is_child) *is_child = 0;
    if (read_file(p, &cl, &n, 1 << 20)) return 0;
    for (size_t i = 0; i < n; i++) if (!cl[i]) cl[i] = ' ';
    size_t al = strlen(arg);
    int m = 0;
    for (char *s = cl; (s = strstr(s, arg)); s += al)
        if ((s == cl || s[-1] == ' ') && (s[al] == ' ' || s[al] == 0)) { m = 1; break; }
    if (is_child && strstr(cl, " --type=")) *is_child = 1;
    free(cl);
    return m;
}

/* Find the browser process listening on a DevTools port by scanning /proc cmdlines. */
int find_browser_pid(int port) {
    char want[48];
    snprintf(want, sizeof want, "--remote-debugging-port=%d", port);
    DIR *d = opendir("/proc");
    if (!d) return 0;
    struct dirent *e;
    int best = 0;
    while ((e = readdir(d))) {
        long pid; int child;
        if (parse_int(e->d_name, &pid) || pid <= 0) continue;
        if (proc_has_arg((int)pid, want, &child) && !child && (!best || pid < best)) best = (int)pid;
    }
    closedir(d);
    return best;
}
