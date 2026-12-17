/* Unified Model Context Protocol stdio server, C11 + libc/POSIX only.
 * Combines all slimium and cu MCP operations in-process over ONE persistent
 * DevTools connection (~2.5 MB RSS, zero external daemon).
 * Tool arguments and results are never logged. stdout carries JSON-RPC only. */
#include "mcp.h"
#include "b64.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>

#define MCP_MAX_MESSAGE (16u << 20)
#define MCP_MAX_ARGS 128
#define S_STR "{\"type\":\"string\"}"
#define S_BOOL "{\"type\":\"boolean\"}"
#define S_NUM "{\"type\":\"number\"}"
#define S_ARGS "{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"maxItems\":128}"
#define P(n,s,r) {n,s,r}

typedef struct { const char *name, *schema; int required; } prop_def;
typedef enum {
    T_STATUS, T_START, T_STOP, T_TABS, T_OPEN, T_CLOSE, T_SWITCH, T_NAV,
    T_SNAPSHOT, T_FORWARD, T_CLICK, T_FILL, T_TYPE, T_PRESS, T_WAIT, T_EVAL, T_READ,
    T_SHOT, T_VIEWPORT, T_CLI, T_BATCH, T_CDP,
    T_ACT, T_INSPECT, T_MARK, T_MARKS, T_CONSOLE, T_NET, T_UPLOAD, T_DIALOG,
    T_DOWNLOADS, T_INJECT, T_GRANT, T_HANDOFF, T_CLOSE_CTX, T_SESSION_SAVE,
    T_SESSION_LOAD, T_DIAGNOSTICS, T_TARGETS, T_SUSPEND, T_WAKE, T_SEO, T_LOGIN_URL, T_OTP,
    T_SERP, T_VAULT_STATUS, T_VAULT_FILL, T_VAULT_SESSION, T_ASK, T_ASK_WAIT, T_OTP_CAPTURE, T_VAULT_BASIC
} tool_kind;
typedef struct {
    const char *name, *description, *command;
    const prop_def *props; size_t nprops;
    tool_kind kind;
} tool_def;

static const prop_def P_START[] = {
    P("port","{\"type\":\"integer\",\"minimum\":1,\"maximum\":65535}",0),
    P("profile","{\"type\":\"string\",\"enum\":[\"off\",\"balanced\",\"max\",\"speed\"]}",0),
    P("userDataDir",S_STR,0), P("headful",S_BOOL,0),
    P("window","{\"type\":\"string\",\"pattern\":\"^[0-9]+x[0-9]+$\"}",0),
    P("noGovernor",S_BOOL,0), P("engine",S_STR,0), P("xvfb",S_BOOL,0),
};
static const prop_def P_TABS[] = {
    P("gc",S_BOOL,0), P("stats",S_BOOL,0), P("suspend",S_BOOL,0),
    P("keep","{\"type\":\"integer\",\"minimum\":1,\"maximum\":100}",0),
};
static const prop_def P_OPEN[] = {
    P("url",S_STR,0), P("context",S_STR,0),
    P("wait","{\"type\":\"string\",\"enum\":[\"load\",\"dom\",\"none\"]}",0),
    P("background",S_BOOL,0),
};
static const prop_def P_CLOSE[] = { P("id",S_STR,0), P("tab",S_STR,0) };
static const prop_def P_SWITCH[] = { P("id",S_STR,1) };
static const prop_def P_NAV[] = {
    P("url",S_STR,1), P("wait","{\"type\":\"string\",\"enum\":[\"load\",\"dom\",\"none\"]}",0),
    P("snapshot",S_BOOL,0), P("new_tab",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_SNAP[] = {
    P("args",S_ARGS,0), P("interactive",S_BOOL,0), P("all",S_BOOL,0),
    P("selector",S_STR,0), P("max","{\"type\":\"integer\",\"minimum\":1,\"maximum\":2000}",0),
    P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_ARGS[] = { P("args",S_ARGS,0) };
static const prop_def P_CLICK[] = { P("selector",S_STR,0), P("ref",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0) };
static const prop_def P_FILL[] = {
    P("selector",S_STR,0), P("ref",S_STR,0), P("text",S_STR,1),
    P("submit",S_BOOL,0), P("clear",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_PRESS[] = { P("key",S_STR,1), P("tab",S_STR,0), P("context",S_STR,0) };
static const prop_def P_WAIT[] = {
    P("selector",S_STR,0), P("text",S_STR,0), P("url",S_STR,0),
    P("visible",S_BOOL,0), P("gone",S_BOOL,0),
    P("timeout","{\"type\":\"number\",\"exclusiveMinimum\":0,\"description\":\"Seconds. A value above 600 is read as milliseconds. Capped at the MCP wait limit (110 s).\"}",0),
    P("timeoutMs","{\"type\":\"integer\",\"minimum\":1,\"maximum\":86400000,\"description\":\"Milliseconds (wins over timeout). Capped at the MCP wait limit (110 s).\"}",0),
    P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_EVAL[] = { P("expression",S_STR,0), P("js",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0) };
static const prop_def P_READ[] = { P("selector",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0) };
static const prop_def P_SHOT[] = {
    P("path",S_STR,0), P("inline",S_BOOL,0), P("full",S_BOOL,0),
    P("selector",S_STR,0), P("ref",S_STR,0), P("padding",S_NUM,0),
    P("width","{\"type\":\"integer\",\"minimum\":1,\"maximum\":16384}",0),
    P("height","{\"type\":\"integer\",\"minimum\":1,\"maximum\":16384}",0),
    P("scale","{\"type\":\"number\",\"exclusiveMinimum\":0,\"maximum\":8}",0),
    P("marks",S_BOOL,0), P("annotate",S_STR,0),
    P("format","{\"type\":\"string\",\"enum\":[\"png\",\"jpeg\",\"webp\"]}",0),
    P("quality","{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}",0),
    P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_VIEWPORT[] = {
    P("width","{\"type\":\"integer\",\"minimum\":1,\"maximum\":10000000}",0),
    P("height","{\"type\":\"integer\",\"minimum\":1,\"maximum\":10000000}",0),
    P("scale","{\"type\":\"number\",\"exclusiveMinimum\":0,\"maximum\":10}",0),
    P("dpr","{\"type\":\"number\",\"exclusiveMinimum\":0,\"maximum\":10}",0),
    P("mobile",S_BOOL,0), P("mode","{\"type\":\"string\",\"enum\":[\"mobile\",\"tablet\",\"desktop\",\"custom\"]}",0),
    P("orientation","{\"type\":\"string\",\"enum\":[\"portrait\",\"landscape\",\"auto\"]}",0),
    P("reset",S_BOOL,0), P("off",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_CLI[] = {
    P("argv","{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"minItems\":1,\"maxItems\":128}",1),
};
static const prop_def P_BATCH[] = {
    P("commands","{\"type\":\"array\",\"items\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"minItems\":1,\"maxItems\":128},\"minItems\":1,\"maxItems\":128}",1),
    P("stopOnError",S_BOOL,0),
};
static const prop_def P_CDP[] = {
    P("method",S_STR,1), P("params","{\"type\":\"object\"}",0),
    P("target","{\"type\":\"string\",\"enum\":[\"auto\",\"browser\",\"page\"]}",0), P("tab",S_STR,0),
};
static const prop_def P_ACT[] = {
    P("actions","{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"minItems\":1,\"maxItems\":128}",1),
    P("stopOnError",S_BOOL,0), P("snapshot",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_INSPECT[] = {
    P("ref",S_STR,0), P("selector",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_MARK[] = {
    P("ref",S_STR,0), P("selector",S_STR,0), P("note",S_STR,1),
    P("severity","{\"type\":\"string\",\"enum\":[\"blocker\",\"major\",\"minor\",\"nit\"]}",0),
    P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_MARKS[] = {
    P("format","{\"type\":\"string\",\"enum\":[\"json\",\"md\"]}",0),
    P("clear",S_BOOL,0), P("all",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_CONSOLE[] = {
    P("level",S_STR,0), P("grep",S_STR,0),
    P("limit","{\"type\":\"integer\",\"minimum\":1,\"maximum\":10000}",0),
    P("since","{\"type\":\"integer\",\"minimum\":0}",0),
    P("clear",S_BOOL,0), P("json",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_NET[] = {
    P("grep",S_STR,0), P("failed",S_BOOL,0),
    P("limit","{\"type\":\"integer\",\"minimum\":1,\"maximum\":10000}",0),
    P("since","{\"type\":\"integer\",\"minimum\":0}",0),
    P("clear",S_BOOL,0), P("json",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_UPLOAD[] = {
    P("files",S_ARGS,1), P("ref",S_STR,0), P("selector",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_DIALOG[] = {
    P("answer","{\"type\":\"string\",\"enum\":[\"accept\",\"dismiss\"]}",0),
    P("text",S_STR,0), P("policy",S_STR,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_DOWNLOADS[] = { P("clear",S_BOOL,0) };
static const prop_def P_INJECT[] = {
    P("action","{\"type\":\"string\",\"enum\":[\"add\",\"list\",\"rm\",\"run\"]}",1),
    P("name",S_STR,0), P("match",S_STR,0), P("js",S_STR,0),
    P("retry_ms","{\"type\":\"integer\",\"minimum\":0}",0), P("keep_open",S_STR,0),
};
static const prop_def P_GRANT[] = {
    P("action","{\"type\":\"string\",\"enum\":[\"add\",\"list\",\"rm\"]}",1),
    P("name",S_STR,0), P("origin",S_STR,0), P("permissions",S_ARGS,0),
};
static const prop_def P_HANDOFF[] = {
    P("wait",S_NUM,0), P("release",S_BOOL,0), P("tab",S_STR,0), P("context",S_STR,0),
};
static const prop_def P_CLOSE_CTX[] = { P("name",S_STR,0), P("id",S_STR,0) };
static const prop_def P_SESSION[] = { P("name",S_STR,1), P("context",S_STR,0) };
static const prop_def P_SUSPEND[] = {
    P("id",S_STR,0), P("all_idle",S_BOOL,0),
    P("keep","{\"type\":\"integer\",\"minimum\":1,\"maximum\":100}",0),
};
static const prop_def P_WAKE[] = { P("id",S_STR,1) };
static const prop_def P_SEO[] = {
    P("url",S_STR,0), P("keywords",S_STR,0), P("md",S_BOOL,0), P("tab",S_STR,0),
    P("mode","{\"type\":\"string\",\"enum\":[\"audit\",\"robots\",\"crawl\"]}",0),
    P("max_pages","{\"type\":\"integer\",\"minimum\":1,\"maximum\":500}",0),
    P("delay_ms","{\"type\":\"integer\",\"minimum\":0,\"maximum\":60000}",0),
};
static const prop_def P_OTP[] = { P("name",S_STR,1) };

static const prop_def P_SERP[] = {
    P("query",S_STR,1), P("geo","{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"maxItems\":8}",0),
    P("hl",S_STR,0), P("gl",S_STR,0), P("num","{\"type\":\"integer\",\"minimum\":1,\"maximum\":100}",0), P("compare",S_BOOL,0),
};
static const prop_def P_VFILL[] = { P("domain",S_STR,0), P("user",S_STR,0), P("submit",S_BOOL,0), P("tab",S_STR,0) };
static const prop_def P_VSESS[] = {
    P("action","{\"type\":\"string\",\"enum\":[\"save\",\"load\",\"list\"]}",1), P("domain",S_STR,0), P("tab",S_STR,0),
};
static const prop_def P_ASK[] = {
    P("kind","{\"type\":\"string\",\"enum\":[\"login\",\"otp\",\"live\"]}",1), P("domain",S_STR,0), P("reason",S_STR,0),
    P("ttl_s","{\"type\":\"integer\",\"minimum\":30,\"maximum\":3600}",0), P("tab",S_STR,0),
};
static const prop_def P_ASKW[] = {
    P("id",S_STR,1), P("timeout_s","{\"type\":\"number\",\"minimum\":1,\"maximum\":3600}",0),
    P("fill",S_STR,0), P("submit",S_BOOL,0), P("tab",S_STR,0),
};
static const prop_def P_VBASIC[] = { P("url",S_STR,0), P("user",S_STR,0), P("tab",S_STR,0) };
static const prop_def P_OTPCAP[] = { P("name",S_STR,1), P("issuer",S_STR,0), P("account",S_STR,0), P("tab",S_STR,0) };
#define NP(a) (sizeof(a) / sizeof((a)[0]))
static const tool_def TOOLS[] = {
    {"browser_status","Browser/session liveness, profile, tabs, and memory.","status",NULL,0,T_STATUS},
    {"status","Alias for browser_status: engine, liveness, tabs, and memory.","status",NULL,0,T_STATUS},
    {"browser_start","Start the selected session's Chromium browser.","start",P_START,NP(P_START),T_START},
    {"browser_stop","Stop the selected session's own browser (or detach an attached session).","stop",NULL,0,T_STOP},
    {"tabs","List page tabs (incl. hibernated/suspended); gc:true collects/hibernates idle tabs; stats:true shows counts & RAM.","tabs",P_TABS,NP(P_TABS),T_TABS},
    {"open","Open a tab and make it current.","open",P_OPEN,NP(P_OPEN),T_OPEN},
    {"close","Close a tab by id, or the current tab when id is omitted.","close",P_CLOSE,NP(P_CLOSE),T_CLOSE},
    {"close_tab","Close a tab by id or tab parameter.","close",P_CLOSE,NP(P_CLOSE),T_CLOSE},
    {"switch","Switch to a tab by id or unique prefix.","switch",P_SWITCH,NP(P_SWITCH),T_SWITCH},
    {"navigate","Navigate the current tab (or new_tab/context) and wait for load, DOM, or no event; optional snapshot.","nav",P_NAV,NP(P_NAV),T_NAV},
    {"snapshot","Compact element tree with stable @eN/eN refs (shadow DOM + iframes).","snapshot",P_SNAP,NP(P_SNAP),T_SNAPSHOT},
    {"click","Click the center of a ref (e3/@e3) or CSS/XPath/text/role locator.","click",P_CLICK,NP(P_CLICK),T_CLICK},
    {"fill","Replace a field's contents using ref or selector; optional submit; input text is not logged.","fill",P_FILL,NP(P_FILL),T_FILL},
    {"type","Focus a ref/selector and type text with key events; optional clear/submit; input text is not logged.","type",P_FILL,NP(P_FILL),T_TYPE},
    {"press","Press a named key or modifier combination.","press",P_PRESS,NP(P_PRESS),T_PRESS},
    {"act","Run an array of actions in one round trip (supports both cu {do:...} and slimium {op:...} steps).","act",P_ACT,NP(P_ACT),T_ACT},
    {"wait","Wait for a selector, visible text, or URL substring (optionally visible or gone).","wait",P_WAIT,NP(P_WAIT),T_WAIT},
    {"eval","Evaluate JavaScript (expression or js) with promises awaited and values returned as JSON.","eval",P_EVAL,NP(P_EVAL),T_EVAL},
    {"text","Read visible text, optionally from one selector.","text",P_READ,NP(P_READ),T_READ},
    {"html","Read HTML, optionally from one selector.","html",P_READ,NP(P_READ),T_READ},
    {"screenshot","Capture screenshot to path and/or inline image block; supports full, ref/selector clip, padding, width/height/scale, QA marks & ref annotations.","shot",P_SHOT,NP(P_SHOT),T_SHOT},
    {"viewport","Set viewport size, scale/dpr, preset mode (mobile/tablet/desktop), orientation, or reset/off.","viewport",P_VIEWPORT,NP(P_VIEWPORT),T_VIEWPORT},
    {"inspect","Inspect element: unique shadow-piercing selector (a >>> b), testid, landmarks, box, styles, framework component & source file.","inspect",P_INSPECT,NP(P_INSPECT),T_INSPECT},
    {"mark","Pin a QA finding (blocker/major/minor/nit) to a ref or selector.","mark",P_MARK,NP(P_MARK),T_MARK},
    {"marks","List QA marks as JSON or Markdown report (format:'md'), or clear them.","marks",P_MARKS,NP(P_MARKS),T_MARKS},
    {"console","Read page console, uncaught exceptions, CSP violations and network failures.","console",P_CONSOLE,NP(P_CONSOLE),T_CONSOLE},
    {"net","Read page fetch/XHR requests (method, url, status, ms); filter by grep or failed:true.","net",P_NET,NP(P_NET),T_NET},
    {"upload","Set files on a file input (by ref, selector, or the page's sole file input).","upload",P_UPLOAD,NP(P_UPLOAD),T_UPLOAD},
    {"dialog","Inspect/answer JavaScript dialogs or set per-session dialog policy.","dialog",P_DIALOG,NP(P_DIALOG),T_DIALOG},
    {"downloads","List finished downloads with their paths, newest first.","downloads",P_DOWNLOADS,NP(P_DOWNLOADS),T_DOWNLOADS},
    {"inject","Manage persistent scripts auto-injected into tabs matching a URL glob (add|list|rm|run).","inject",P_INJECT,NP(P_INJECT),T_INJECT},
    {"grant","Manage persistent browser permission grants per origin (add|list|rm).","grant",P_GRANT,NP(P_GRANT),T_GRANT},
    {"handoff","Detect human-verification challenges (Cloudflare/CAPTCHA), wait or release.","handoff",P_HANDOFF,NP(P_HANDOFF),T_HANDOFF},
    {"close_context","Close an isolated browser context by name or id.","context-close",P_CLOSE_CTX,NP(P_CLOSE_CTX),T_CLOSE_CTX},
    {"session_save","Save cookies & storage under a named snapshot.","session",P_SESSION,NP(P_SESSION),T_SESSION_SAVE},
    {"session_load","Restore cookies & storage from a named snapshot.","session",P_SESSION,NP(P_SESSION),T_SESSION_LOAD},
    {"diagnostics","Engine, memory breakdown, governor, keeper, and cgroup diagnostics.","diagnostics",NULL,0,T_DIAGNOSTICS},
    {"targets","List all CDP targets (pages, iframes, workers, service workers).","targets",NULL,0,T_TARGETS},
    {"suspend","Virtually suspend idle tab(s) to free 100% RAM while keeping transparent tab handles.","suspend",P_SUSPEND,NP(P_SUSPEND),T_SUSPEND},
    {"wake","Wake a virtually suspended or hibernated tab.","wake",P_WAKE,NP(P_WAKE),T_WAKE},
    {"seo_audit","In-browser SEO: mode audit (one page, default), robots (robots.txt rules), crawl (same-origin BFS honouring robots.txt, max_pages, delay_ms).","seo",P_SEO,NP(P_SEO),T_SEO},
    {"otp_code","Current TOTP 2FA code for a stored entry (by name or issuer). Seeds are added on the CLI (slimium otp add) and never shown.","otp",P_OTP,NP(P_OTP),T_OTP},
    {"serp","Google results as seen from one or more locations (geo: [\"Sevilla,Andalusia,Spain\", ...]); compare:true lists domains whose rank differs. Run on a start xvfb:true browser if Google challenges headless.","serp",P_SERP,NP(P_SERP),T_SERP},
    {"vault_status","Encrypted vault: exists/locked, number of credentials and saved sessions. The person unlocks it on the CLI (slimium vault unlock).","vault",NULL,0,T_VAULT_STATUS},
    {"vault_fill","Fill the current page's login form with the vault credential for its domain (submit:true presses Enter). The password is typed, never returned.","vault",P_VFILL,NP(P_VFILL),T_VAULT_FILL},
    {"vault_basic_auth","Sign in to an HTTP basic-auth site (url, default the current page) with the vault credential for its host; the browser keeps it for later requests. Never returns the password.","vault",P_VBASIC,NP(P_VBASIC),T_VAULT_BASIC},
    {"vault_session","Encrypted sessions: save the current site's cookies+localStorage, load one into the browser, or list them.","vault",P_VSESS,NP(P_VSESS),T_VAULT_SESSION},
    {"ask_human","Hand a step to a person by link: kind login (username+password form, stored in the vault), otp (one-time code), live (watch and drive this tab for a captcha / 'confirm it's you'). Returns {id,url}: give the url to the person, then call ask_wait.","ask",P_ASK,NP(P_ASK),T_ASK},
    {"ask_wait","Block until the person answers an ask_human link. otp + fill:SELECTOR types the code without returning it; login + fill:\"auto\" fills the form from the vault; live returns when they press Done.","ask",P_ASKW,NP(P_ASKW),T_ASK_WAIT},
    {"otp_capture","On a 2FA setup page, store the TOTP seed under a name (from the otpauth link/QR data or the 'enter this key' text). The seed is never returned; use otp_code later.","otp",P_OTPCAP,NP(P_OTPCAP),T_OTP_CAPTURE},
    {"login_url","Manual sign-in / persistent profile instructions (to collect the person's credentials use ask_human kind login).","login",NULL,0,T_LOGIN_URL},
    {"record","Forward arguments to the merged media module's record command.","record",P_ARGS,NP(P_ARGS),T_FORWARD},
    {"profile","Forward arguments to the merged profile module.","profile",P_ARGS,NP(P_ARGS),T_FORWARD},
    {"slim_cli","Run one slimium argv array in-process. Process-entry and recursive commands are rejected.","",P_CLI,NP(P_CLI),T_CLI},
    {"slim_batch","Run argv arrays sequentially over this same context and connection.","",P_BATCH,NP(P_BATCH),T_BATCH},
    {"slim_cdp","Call a raw DevTools method with an object of parameters on the browser or page target.","cdp",P_CDP,NP(P_CDP),T_CDP},
};

typedef struct { char **v; int n, cap, overflow; } argv_t;
typedef struct {
    ctx_t *c;
    const char *session, *tab, *profile;
    int port, timeout, timeout_set;
    FILE *log; int close_log;
    sbuf tools;
    char *cancelled[16]; size_t ncancel;
} server_t;
typedef struct { int rc; char error[512]; } invoke_result;

static void av_add_owned(argv_t *a, char *s) {
    if (a->n >= MCP_MAX_ARGS) { free(s); a->overflow = 1; return; }
    if (a->n == a->cap) {
        a->cap = a->cap ? a->cap * 2 : 8;
        a->v = xrealloc(a->v, sizeof *a->v * (size_t)a->cap);
    }
    a->v[a->n++] = s;
}
static void av_add(argv_t *a, const char *s) { av_add_owned(a, xstrdup(s)); }
static void av_free(argv_t *a) {
    for (int i = 0; i < a->n; i++) free(a->v[i]);
    free(a->v); memset(a, 0, sizeof *a);
}
static void av_num(argv_t *a, jv v) { av_add_owned(a, xstrndup(v.p, v.n)); }

static int member(jv obj, const char *name, jtype type, jv *out) {
    if (!json_get(obj, name, out)) { memset(out, 0, sizeof *out); return 0; }
    if (out->t != type) return slim_seterr("'%s' has the wrong JSON type", name);
    return 0;
}
static int validate_args(const tool_def *t, jv args) {
    if (args.t == J_NONE || args.t == J_NULL) { args.p = "{}"; args.n = 2; args.t = J_OBJ; }
    if (args.t != J_OBJ) return slim_seterr("tool arguments must be an object");
    size_t pos = 0; jv key, val;
    while (json_next(args, &pos, &key, &val)) {
        size_t i;
        for (i = 0; i < t->nprops; i++) if (json_str_eq(key, t->props[i].name)) break;
        if (i == t->nprops) {
            char *k = json_str(key);
            int r = slim_seterr("unknown argument '%s' for %s", k, t->name);
            free(k); return r;
        }
    }
    for (size_t i = 0; i < t->nprops; i++)
        if (t->props[i].required && !json_get(args, t->props[i].name, NULL))
            return slim_seterr("%s requires '%s'", t->name, t->props[i].name);
    return 0;
}
static int put_str(argv_t *av, jv args, const char *name, const char *flag) {
    jv v; if (member(args, name, J_STR, &v)) return -1;
    if (v.t == J_NONE) return 0;
    if (flag) av_add(av, flag);
    av_add_owned(av, json_str(v));
    return 0;
}
static int put_num(argv_t *av, jv args, const char *name, const char *flag) {
    jv v; if (member(args, name, J_NUM, &v)) return -1;
    if (v.t == J_NONE) return 0;
    if (flag) av_add(av, flag);
    av_num(av, v);
    return 0;
}
static int put_flag(argv_t *av, jv args, const char *name, const char *flag) {
    jv v; if (member(args, name, J_BOOL, &v)) return -1;
    if (v.t != J_NONE && json_bool(v)) av_add(av, flag);
    return 0;
}
static int put_array(argv_t *av, jv value) {
    if (value.t != J_ARR) return slim_seterr("command arguments must be an array of strings");
    size_t pos = 0; jv s;
    while (json_next(value, &pos, NULL, &s)) {
        if (s.t != J_STR) return slim_seterr("every command argument must be a string");
        av_add_owned(av, json_str(s));
    }
    return av->overflow ? slim_seterr("too many command arguments") : 0;
}
static int put_named_array(argv_t *av, jv args, const char *name) {
    jv v; if (member(args, name, J_ARR, &v)) return -1;
    return v.t == J_NONE ? 0 : put_array(av, v);
}
static int allowed(jv args, const char *name, const char *const values[]) {
    jv v;
    if (member(args, name, J_STR, &v)) return -1;
    if (v.t == J_NONE) return 0;
    for (int i = 0; values[i]; i++) if (json_str_eq(v, values[i])) return 0;
    return slim_seterr("invalid value for '%s'", name);
}
/* MCP wait limit. The server runs one call at a time, so a wait longer than the client's own request
 * timeout (120 s in pi/Claude Code/codex) keeps running after the client gave up and every later call,
 * `status` included, queues behind it: the server looks dead. `wait {"timeout": 3000}` meant 3 s and
 * was read as 3000 s (50 min). Override with SLIM_MCP_MAX_WAIT_MS. */
#define MCP_WAIT_CAP_MS 110000.0
static double wait_cap_ms(void) {
    const char *e = getenv("SLIM_MCP_MAX_WAIT_MS");
    char *end = NULL;
    double v = e && *e ? strtod(e, &end) : 0;
    return end && end != e && !*end && v >= 1000 && v <= 3600000 ? v : MCP_WAIT_CAP_MS;
}
/* `timeoutMs` (ms) or `timeout` (s; above 600 it can only be ms) -> --timeout-s, capped. */
static int put_wait_timeout(argv_t *av, jv args) {
    jv s, ms;
    if (member(args, "timeout", J_NUM, &s) || member(args, "timeoutMs", J_NUM, &ms)) return -1;
    double v;
    if (ms.t != J_NONE) v = json_num(ms, 0);
    else if (s.t != J_NONE) { v = json_num(s, 0); if (v <= 600) v *= 1000.0; }
    else return 0;
    if (!(v > 0)) return slim_seterr("wait timeout must be positive");
    double cap = wait_cap_ms();
    if (v > cap) v = cap;
    if (v < 1) v = 1;
    char buf[32];
    snprintf(buf, sizeof buf, "%.3f", v / 1000.0);
    av_add(av, "--timeout-s"); av_add(av, buf);
    return 0;
}
static int put_common(argv_t *av, jv args) {
    if (put_str(av, args, "tab", "--tab")) return -1;
    return put_num(av, args, "timeoutMs", "--timeout");
}
static int put_ctx_prefix(argv_t *av, jv args) {
    jv ctx; if (member(args, "context", J_STR, &ctx)) return -1;
    if (ctx.t != J_NONE) { av_add(av, "--context"); av_add_owned(av, json_str(ctx)); }
    jv nt; if (member(args, "new_tab", J_BOOL, &nt)) return -1;
    if (nt.t != J_NONE && json_bool(nt)) av_add(av, "--new-tab");
    return 0;
}

static int build_args(server_t *s, const tool_def *t, jv args, argv_t *av, const char *shot_tmp_path) {
    static const char *const profiles[] = {"off","balanced","max","speed",NULL};
    static const char *const waits[] = {"load","dom","none",NULL};
    static const char *const formats[] = {"png","jpeg","webp",NULL};
    static const char *const targets[] = {"auto","browser","page",NULL};
    static const char *const sevs[] = {"blocker","major","minor","nit",NULL};
    static const char *const mfmts[] = {"json","md",NULL};
    static const char *const dlg_ans[] = {"accept","dismiss",NULL};
    static const char *const inj_acts[] = {"add","list","rm","run",NULL};
    static const char *const gr_acts[] = {"add","list","rm",NULL};
    if (validate_args(t, args)) return -1;
    /* Context / new_tab global prefix for page tools */
    switch (t->kind) {
    case T_NAV: case T_SNAPSHOT: case T_CLICK: case T_FILL: case T_TYPE: case T_PRESS:
    case T_WAIT: case T_EVAL: case T_READ: case T_SHOT: case T_VIEWPORT: case T_ACT:
    case T_INSPECT: case T_MARK: case T_MARKS: case T_CONSOLE: case T_NET: case T_UPLOAD:
    case T_DIALOG: case T_HANDOFF:
        if (put_ctx_prefix(av, args)) return -1;
        break;
    default: break;
    }
    if (t->kind != T_CLI) av_add(av, t->command);
    switch (t->kind) {
    case T_STATUS: case T_STOP: case T_DIAGNOSTICS: case T_TARGETS: case T_LOGIN_URL: break;
    case T_START:
        if (allowed(args, "profile", profiles)) return -1;
        if (json_get(args, "profile", NULL)) { if (put_str(av, args, "profile", "--profile")) return -1; }
        else if (s->profile) { av_add(av, "--profile"); av_add(av, s->profile); }
        if (put_num(av, args, "port", "--port") || put_str(av, args, "userDataDir", "--user-data-dir") ||
            put_flag(av, args, "headful", "--headful") || put_str(av, args, "window", "--window") ||
            put_flag(av, args, "noGovernor", "--no-gov") || put_str(av, args, "engine", "--engine") ||
            put_flag(av, args, "xvfb", "--xvfb")) return -1;
        break;
    case T_TABS:
        if (put_flag(av, args, "gc", "--gc") || put_flag(av, args, "stats", "--stats") ||
            put_flag(av, args, "suspend", "--suspend") || put_num(av, args, "keep", "--keep")) return -1;
        break;
    case T_OPEN:
        if (allowed(args, "wait", waits) || put_str(av, args, "url", NULL) ||
            put_str(av, args, "context", "--context") || put_str(av, args, "wait", "--wait") ||
            put_flag(av, args, "background", "--background")) return -1;
        break;
    case T_CLOSE:
        if (json_get(args, "id", NULL)) { if (put_str(av, args, "id", NULL)) return -1; }
        else if (json_get(args, "tab", NULL)) { if (put_str(av, args, "tab", NULL)) return -1; }
        break;
    case T_SWITCH:
        if (put_str(av, args, "id", NULL)) return -1;
        break;
    case T_NAV:
        if (allowed(args, "wait", waits) || put_str(av, args, "url", NULL) ||
            put_str(av, args, "wait", "--wait") || put_flag(av, args, "snapshot", "--snapshot") ||
            put_common(av, args)) return -1;
        break;
    case T_SNAPSHOT:
        if (put_named_array(av, args, "args") || put_flag(av, args, "interactive", "--interactive") ||
            put_flag(av, args, "all", "--all") || put_str(av, args, "selector", "--selector") ||
            put_num(av, args, "max", "--max") || put_common(av, args)) return -1;
        break;
    case T_FORWARD:
        if (put_named_array(av, args, "args")) return -1;
        break;
    case T_CLICK:
        if (json_get(args, "ref", NULL)) { if (put_str(av, args, "ref", NULL)) return -1; }
        else if (json_get(args, "selector", NULL)) { if (put_str(av, args, "selector", NULL)) return -1; }
        else return slim_seterr("click requires 'selector' or 'ref'");
        if (put_common(av, args)) return -1;
        break;
    case T_FILL: case T_TYPE:
        if (json_get(args, "ref", NULL)) { if (put_str(av, args, "ref", NULL)) return -1; }
        else if (json_get(args, "selector", NULL)) { if (put_str(av, args, "selector", NULL)) return -1; }
        else return slim_seterr("%s requires 'selector' or 'ref'", t->name);
        if (put_str(av, args, "text", NULL) || put_flag(av, args, "submit", "--submit")) return -1;
        if (t->kind == T_TYPE && put_flag(av, args, "clear", "--clear")) return -1;
        if (put_common(av, args)) return -1;
        break;
    case T_PRESS:
        if (put_str(av, args, "key", NULL) || put_common(av, args)) return -1;
        break;
    case T_WAIT:
        if (json_get(args, "text", NULL)) { if (put_str(av, args, "text", "--text")) return -1; }
        else if (json_get(args, "url", NULL)) { if (put_str(av, args, "url", "--url")) return -1; }
        else if (json_get(args, "selector", NULL)) { if (put_str(av, args, "selector", NULL)) return -1; }
        else return slim_seterr("wait requires 'selector', 'text', or 'url'");
        if (put_flag(av, args, "visible", "--visible") || put_flag(av, args, "gone", "--gone") ||
            put_wait_timeout(av, args) || put_str(av, args, "tab", "--tab")) return -1;
        break;
    case T_EVAL:
        if (json_get(args, "expression", NULL)) { if (put_str(av, args, "expression", NULL)) return -1; }
        else if (json_get(args, "js", NULL)) { if (put_str(av, args, "js", NULL)) return -1; }
        else return slim_seterr("eval requires 'expression' or 'js'");
        if (put_common(av, args)) return -1;
        break;
    case T_READ:
        if (put_str(av, args, "selector", NULL) || put_common(av, args)) return -1;
        break;
    case T_SHOT:
        if (allowed(args, "format", formats)) return -1;
        if (json_get(args, "path", NULL)) { if (put_str(av, args, "path", NULL)) return -1; }
        else if (shot_tmp_path) av_add(av, shot_tmp_path);
        else return slim_seterr("screenshot requires 'path' or inline:true");
        if (put_flag(av, args, "full", "--full") || put_str(av, args, "selector", "--selector") ||
            put_str(av, args, "ref", "--ref") || put_num(av, args, "padding", "--padding") ||
            put_num(av, args, "width", "--width") || put_num(av, args, "height", "--height") ||
            put_num(av, args, "scale", "--scale") || put_flag(av, args, "marks", "--marks") ||
            put_str(av, args, "annotate", "--annotate") || put_str(av, args, "format", "--format") ||
            put_num(av, args, "quality", "--quality") || put_common(av, args)) return -1;
        break;
    case T_VIEWPORT: {
        jv reset, off, width, height, mode;
        if (member(args, "reset", J_BOOL, &reset) || member(args, "off", J_BOOL, &off) ||
            member(args, "width", J_NUM, &width) || member(args, "height", J_NUM, &height) ||
            member(args, "mode", J_STR, &mode)) return -1;
        if ((reset.t != J_NONE && json_bool(reset)) || (off.t != J_NONE && json_bool(off))) {
            if (width.t != J_NONE || height.t != J_NONE || json_get(args, "scale", NULL) || json_get(args, "mobile", NULL))
                return slim_seterr("viewport reset cannot be combined with size, scale, or mobile");
            av_add(av, "reset");
        } else if (mode.t != J_NONE && !json_str_eq(mode, "custom")) {
            av_add_owned(av, json_str(mode));
            if (put_num(av, args, "scale", "--scale") || put_num(av, args, "dpr", "--dpr") ||
                put_str(av, args, "orientation", "--orientation")) return -1;
        } else {
            if (width.t == J_NONE || height.t == J_NONE) return slim_seterr("viewport requires width and height, mode, or reset:true");
            av_num(av, width); av_num(av, height);
            if (put_num(av, args, "scale", "--scale") || put_num(av, args, "dpr", "--dpr") ||
                put_flag(av, args, "mobile", "--mobile") || put_str(av, args, "orientation", "--orientation")) return -1;
        }
        if (put_common(av, args)) return -1;
        break;
    }
    case T_ACT: {
        jv actions;
        if (member(args, "actions", J_ARR, &actions) || actions.t == J_NONE) return slim_seterr("act requires 'actions' array");
        av_add_owned(av, xstrndup(actions.p, actions.n));
        if (put_flag(av, args, "stopOnError", "--stop-on-error") || put_flag(av, args, "snapshot", "--snapshot") ||
            put_common(av, args)) return -1;
        break;
    }
    case T_INSPECT:
        if (json_get(args, "ref", NULL)) { if (put_str(av, args, "ref", "--ref")) return -1; }
        else if (json_get(args, "selector", NULL)) { if (put_str(av, args, "selector", "--selector")) return -1; }
        else return slim_seterr("inspect requires 'ref' or 'selector'");
        if (put_common(av, args)) return -1;
        break;
    case T_MARK:
        if (allowed(args, "severity", sevs)) return -1;
        if (json_get(args, "ref", NULL)) { if (put_str(av, args, "ref", "--ref")) return -1; }
        else if (json_get(args, "selector", NULL)) { if (put_str(av, args, "selector", "--selector")) return -1; }
        else return slim_seterr("mark requires 'ref' or 'selector'");
        if (put_str(av, args, "note", NULL) || put_str(av, args, "severity", "--severity") || put_common(av, args)) return -1;
        break;
    case T_MARKS:
        if (allowed(args, "format", mfmts)) return -1;
        if (put_str(av, args, "format", "--format") || put_flag(av, args, "clear", "--clear") ||
            put_flag(av, args, "all", "--all") || put_common(av, args)) return -1;
        break;
    case T_CONSOLE: {
        int any = json_get(args, "level", NULL) || json_get(args, "grep", NULL) || json_get(args, "limit", NULL) ||
                  json_get(args, "since", NULL) || json_get(args, "clear", NULL);
        if (!any) { av_add(av, "--level"); av_add(av, "all"); }
        if (put_str(av, args, "level", "--level") || put_str(av, args, "grep", "--grep") ||
            put_num(av, args, "limit", "--limit") || put_num(av, args, "since", "--since") ||
            put_flag(av, args, "clear", "--clear") || put_common(av, args)) return -1;
        break;
    }
    case T_NET:
        if (put_str(av, args, "grep", "--grep") || put_flag(av, args, "failed", "--failed") ||
            put_num(av, args, "limit", "--limit") || put_num(av, args, "since", "--since") ||
            put_flag(av, args, "clear", "--clear") || put_common(av, args)) return -1;
        break;
    case T_UPLOAD:
        if (put_str(av, args, "ref", "--ref") || put_str(av, args, "selector", "--selector") ||
            put_named_array(av, args, "files") || put_common(av, args)) return -1;
        break;
    case T_DIALOG: {
        if (allowed(args, "answer", dlg_ans)) return -1;
        if (json_get(args, "policy", NULL)) {
            av_add(av, "policy");
            jv pv; if (member(args, "policy", J_STR, &pv)) return -1;
            char *ps = json_str(pv);
            av_add(av, !strcmp(ps, "default") ? "reset" : ps);
            free(ps);
        } else if (json_get(args, "answer", NULL)) {
            if (put_str(av, args, "answer", NULL) || put_str(av, args, "text", NULL)) return -1;
        } else {
            /* No args: return dialog log/pending state via 'dialogs' command */
            free(av->v[av->n - 1]); av->v[av->n - 1] = xstrdup("dialogs");
        }
        if (put_common(av, args)) return -1;
        break;
    }
    case T_DOWNLOADS:
        if (put_flag(av, args, "clear", "--clear")) return -1;
        break;
    case T_INJECT:
        if (allowed(args, "action", inj_acts) || put_str(av, args, "action", NULL) ||
            put_str(av, args, "name", NULL) || put_str(av, args, "match", "--match") ||
            put_str(av, args, "js", "--js") || put_num(av, args, "retry_ms", "--retry-ms") ||
            put_str(av, args, "keep_open", "--keep-open")) return -1;
        break;
    case T_GRANT: {
        if (allowed(args, "action", gr_acts) || put_str(av, args, "action", NULL) ||
            put_str(av, args, "name", NULL) || put_str(av, args, "origin", "--origin")) return -1;
        jv perms;
        if (member(args, "permissions", J_ARR, &perms)) return -1;
        if (perms.t == J_ARR) {
            sbuf csv = {0}; size_t pos = 0; jv pv; int k = 0;
            while (json_next(perms, &pos, NULL, &pv)) {
                if (pv.t != J_STR) { sb_free(&csv); return slim_seterr("permissions must be strings"); }
                if (k++) sb_putc(&csv, ',');
                char *ps = json_str(pv); sb_puts(&csv, ps); free(ps);
            }
            if (csv.n) { av_add(av, "--permission"); av_add(av, csv.p); }
            sb_free(&csv);
        }
        break;
    }
    case T_HANDOFF: {
        jv rel, w;
        if (member(args, "release", J_BOOL, &rel) || member(args, "wait", J_NUM, &w)) return -1;
        if (rel.t != J_NONE && json_bool(rel)) av_add(av, "release");
        else if (w.t != J_NONE) { av_add(av, "wait"); av_add(av, "--timeout-s"); av_num(av, w); }
        if (put_common(av, args)) return -1;
        break;
    }
    case T_CLOSE_CTX:
        if (json_get(args, "name", NULL)) { if (put_str(av, args, "name", NULL)) return -1; }
        else if (json_get(args, "id", NULL)) { if (put_str(av, args, "id", NULL)) return -1; }
        else return slim_seterr("close_context requires 'name' or 'id'");
        break;
    case T_SESSION_SAVE:
        av_add(av, "save");
        if (put_str(av, args, "name", NULL) || put_str(av, args, "context", "--context")) return -1;
        break;
    case T_SESSION_LOAD:
        av_add(av, "load");
        if (put_str(av, args, "name", NULL) || put_str(av, args, "context", "--context")) return -1;
        break;
    case T_SUSPEND:
        if (put_flag(av, args, "all_idle", "--all-idle") || put_num(av, args, "keep", "--keep") ||
            put_str(av, args, "id", NULL)) return -1;
        break;
    case T_WAKE:
        if (put_str(av, args, "id", NULL)) return -1;
        break;
    case T_SEO: {
        static const char *const modes[] = {"audit","robots","crawl",NULL};
        if (allowed(args, "mode", modes)) return -1;
        char *mode = json_get_str(args, "mode");
        av_add(av, mode ? mode : "audit");
        int crawl = mode && !strcmp(mode, "crawl");
        free(mode);
        if (crawl && !json_get(args, "url", NULL)) return slim_seterr("crawl needs 'url'");
        if (put_str(av, args, "url", NULL) || put_str(av, args, "keywords", "--keywords") ||
            put_flag(av, args, "md", "--md") || put_num(av, args, "max_pages", "--max-pages") ||
            put_num(av, args, "delay_ms", "--delay-ms") || put_common(av, args)) return -1;
        break;
    }
    case T_SERP: {
        if (put_str(av, args, "query", NULL)) return -1;
        jv g; if (member(args, "geo", J_ARR, &g)) return -1;
        if (g.t == J_ARR) { size_t pos = 0; jv one;
            while (json_next(g, &pos, NULL, &one)) { if (one.t != J_STR) return slim_seterr("geo must be strings"); av_add(av, "--geo"); av_add_owned(av, json_str(one)); } }
        if (put_str(av, args, "hl", "--hl") || put_str(av, args, "gl", "--gl") || put_num(av, args, "num", "--num") ||
            put_flag(av, args, "compare", "--compare")) return -1;
        break;
    }
    case T_VAULT_STATUS: av_add(av, "status"); break;
    case T_VAULT_FILL:
        av_add(av, "fill");
        if (put_str(av, args, "domain", NULL) || put_str(av, args, "user", "--user") || put_flag(av, args, "submit", "--submit") ||
            put_common(av, args)) return -1;
        break;
    case T_VAULT_BASIC:
        av_add(av, "basic-auth");
        if (put_str(av, args, "url", NULL) || put_str(av, args, "user", "--user") || put_common(av, args)) return -1;
        break;
    case T_VAULT_SESSION: {
        static const char *const acts[] = {"save","load","list",NULL};
        if (allowed(args, "action", acts)) return -1;
        av_add(av, "session");
        if (put_str(av, args, "action", NULL)) return -1;
        char *a = json_get_str(args, "action"); int needd = a && !strcmp(a, "load"); free(a);
        if (needd && !json_get(args, "domain", NULL)) return slim_seterr("load needs 'domain'");
        if (put_str(av, args, "domain", NULL) || put_common(av, args)) return -1;
        break;
    }
    case T_ASK: {
        static const char *const kinds[] = {"login","otp","live",NULL};
        if (allowed(args, "kind", kinds) || put_str(av, args, "kind", NULL)) return -1;
        char *k = json_get_str(args, "kind"); int live = k && !strcmp(k, "live"); free(k);
        if (!live && !json_get(args, "domain", NULL)) return slim_seterr("login and otp need 'domain'");
        if ((!live && put_str(av, args, "domain", NULL)) || put_str(av, args, "reason", "--reason") ||
            put_num(av, args, "ttl_s", "--ttl") || put_common(av, args)) return -1;
        break;
    }
    case T_ASK_WAIT:
        av_add(av, "wait");
        if (put_str(av, args, "id", NULL) || put_num(av, args, "timeout_s", "--timeout-s") || put_str(av, args, "fill", "--fill") ||
            put_flag(av, args, "submit", "--submit") || put_common(av, args)) return -1;
        break;
    case T_OTP_CAPTURE:
        av_add(av, "capture");
        if (put_str(av, args, "name", NULL) || put_str(av, args, "issuer", "--issuer") || put_str(av, args, "account", "--account") ||
            put_common(av, args)) return -1;
        break;
    case T_OTP:
        av_add(av, "code");
        if (put_str(av, args, "name", NULL)) return -1;
        break;
    case T_CLI:
        if (put_named_array(av, args, "argv")) return -1;
        if (!av->n) return slim_seterr("argv must not be empty");
        break;
    case T_CDP: {
        if (allowed(args, "target", targets) || put_str(av, args, "method", NULL)) return -1;
        jv params;
        if (member(args, "params", J_OBJ, &params)) return -1;
        if (params.t != J_NONE) av_add_owned(av, xstrndup(params.p, params.n));
        if (json_get(args, "target", NULL)) {
            jv target; json_get(args, "target", &target);
            if (!json_str_eq(target, "auto") && put_str(av, args, "target", "--target")) return -1;
        }
        if (put_common(av, args)) return -1;
        break;
    }
    case T_BATCH: break;
    }
    return av->overflow ? slim_seterr("too many command arguments") : 0;
}

static void clear_context(ctx_t *c) {
    ctx_disconnect(c);
    if (c->have_st) { state_free(&c->st); c->have_st = 0; }
}
static int forbidden_command(const char *cmd) {
    static const char *const names[] = {"mcp","pipe","batch","chrome","gov","__hold","__record-worker",NULL};
    for (int i = 0; names[i]; i++) if (!strcmp(cmd, names[i])) return 1;
    return 0;
}
static int same_str(const char *a, const char *b) {
    return a == b || (a && b && !strcmp(a, b));
}
static void invocation_error(invoke_result *ir, const char *message) {
    ir->rc = -1;
    snprintf(ir->error, sizeof ir->error, "%s", message);
}

/* Global options follow main.c's placement rules. Session/port changes are
 * scoped to this call; tab/context overrides never become the session's current tab. */
static void invoke_argv(server_t *s, char **args, int argc, int in_batch, invoke_result *ir) {
    ctx_t *c = s->c;
    const char *session = s->session, *tab = s->tab, *context = NULL;
    int port = s->port, timeout = s->timeout, tab_given = 0, new_tab = 0;
    ir->rc = -1; ir->error[0] = 0;
    sb_reset(&c->oj); sb_reset(&c->ot); c->usage = 0;
    char **v = xmalloc(sizeof *v * (size_t)(argc + 1));
    int n = 0;
    for (int i = 0; i < argc; i++) {
        char *a = args[i];
        if (!strcmp(a, "--")) { for (; i < argc; i++) v[n++] = args[i]; break; }
        if (!strcmp(a, "--json")) continue;
        if (!strcmp(a, "--new-tab")) { new_tab = 1; continue; }
        if (n == 0 && (!strcmp(a, "--context") || !strncmp(a, "--context=", 10))) {
            const char *cv = a[9] == '=' ? a + 10 : (i + 1 < argc ? args[++i] : NULL);
            if (!cv || !*cv) { invocation_error(ir, "--context needs a value"); goto out; }
            context = cv;
            continue;
        }
        static const char *const names[] = {"--session","--port","--tab","--timeout"};
        int which = -1, has = 0;
        const char *val = NULL;
        for (int k = 0; k < 4; k++) {
            size_t l = strlen(names[k]);
            if (!strncmp(a, names[k], l) && (a[l] == 0 || a[l] == '=')) {
                which = k; has = a[l] == '='; val = has ? a + l + 1 : NULL; break;
            }
        }
        if (which < 0) { v[n++] = a; continue; }
        if (!has) {
            if (i + 1 >= argc) { invocation_error(ir, "global option needs a value"); goto out; }
            val = args[++i];
        }
        long num;
        switch (which) {
        case 0:
            if (!state_valid_name(val)) { invocation_error(ir, "invalid session name"); goto out; }
            session = val; break;
        case 1:
            if (parse_int(val, &num) || num <= 0 || num > 65535) { invocation_error(ir, "bad port"); goto out; }
            port = (int)num; break;
        case 2: tab = val; tab_given = 1; break;
        case 3:
            if (parse_int(val, &num) || num <= 0 || num > 86400000) { invocation_error(ir, "bad timeout"); goto out; }
            timeout = (int)num; break;
        }
    }
    v[n] = NULL;
    if (!n) { invocation_error(ir, "no command"); goto out; }
    if (!strcmp(v[0], "--version") || !strcmp(v[0], "-V")) v[0] = (char *)"version";
    if (!strcmp(v[0], "--help") || !strcmp(v[0], "-h")) v[0] = (char *)"help";
    if (forbidden_command(v[0])) {
        snprintf(ir->error, sizeof ir->error, "command '%s' is not available through MCP", v[0]);
        goto out;
    }
    if (!strcmp(v[0], "eval") || !strcmp(v[0], "shot") || !strcmp(v[0], "screenshot") || !strcmp(v[0], "pdf")) {
        for (int i = 1; i < n; i++) if (!strcmp(v[i], "-")) {
            snprintf(ir->error, sizeof ir->error, "'-' is not allowed for %s through MCP (stdin/stdout belong to JSON-RPC)", v[0]);
            goto out;
        }
    }

    int mode_change = !same_str(session, s->session) || port != s->port;
    if (mode_change && !tab_given) tab = NULL;
    int scoped_match = !mode_change && !context && !new_tab && tab_given &&
                       c->sid && c->tid && !strcasecmp(c->tid, tab);
    int reset_before = !mode_change && (
        context != NULL || new_tab ||
        (!scoped_match && (!same_str(tab, c->tab) || c->tab_scoped)));
    if (mode_change) clear_context(c);
    else if (reset_before && c->tid) ctx_reset_page(c);
    c->session = session; c->port = port; c->tab = tab;
    c->context = context; c->new_tab = new_tab;
    c->timeout = timeout; c->timeout_set = timeout != s->timeout || s->timeout_set;
    c->json = 1; c->in_batch = in_batch;
    ir->rc = cli_invoke(c, n, v);
    if (ir->rc) snprintf(ir->error, sizeof ir->error, "%s", slim_errmsg());

    int lifecycle = !strcmp(v[0], "start") || !strcmp(v[0], "stop") || !strcmp(v[0], "attach");
    if ((!ir->rc && lifecycle) || (c->connected && !c->cdp.open)) clear_context(c);
    if (mode_change) {
        clear_context(c);
        c->session = s->session; c->port = s->port; c->tab = s->tab;
    } else {
        int keep_scoped = !ir->rc && !context && !new_tab && !c->reminimize &&
                          c->sid && c->tid && tab_given && c->tab == tab &&
                          !strcasecmp(c->tid, tab);
        if (keep_scoped) {
            c->tab_scoped = 1;
        } else {
            int tab_diff = !same_str(tab, s->tab) || context != NULL || new_tab;
            if ((tab_diff || c->tab != tab) && c->tid) ctx_reset_page(c);
        }
        c->tab = s->tab;
    }
    c->context = NULL; c->new_tab = 0;
    c->timeout = s->timeout; c->timeout_set = s->timeout_set; c->in_batch = 0;
out:
    free(v);
}

static void format_invoke(ctx_t *c, const invoke_result *ir, sbuf *out) {
    if (ir->rc) {
        sb_puts(out, "{\"ok\":false,\"error\":");
        sb_jstrz(out, ir->error[0] ? ir->error : "command failed");
        sb_putc(out, '}');
    } else {
        sb_puts(out, "{\"ok\":true");
        if (c->oj.n) sb_add(out, c->oj.p, c->oj.n);
        else if (c->ot.n) { sb_puts(out, ",\"text\":"); sb_jstr(out, c->ot.p, c->ot.n); }
        sb_putc(out, '}');
    }
    if (c->oj.cap > (1u << 20)) sb_free(&c->oj);
    if (c->ot.cap > (1u << 20)) sb_free(&c->ot);
}

static unsigned be16(const unsigned char *p) { return ((unsigned)p[0] << 8) | p[1]; }
static unsigned le16(const unsigned char *p) { return ((unsigned)p[1] << 8) | p[0]; }
static unsigned le24(const unsigned char *p) { return ((unsigned)p[2] << 16) | ((unsigned)p[1] << 8) | p[0]; }
static unsigned be32(const unsigned char *p) { return ((unsigned)be16(p) << 16) | be16(p + 2); }
static void image_dimensions(FILE *fp, unsigned *width, unsigned *height) {
    unsigned char d[32];
    size_t n = fread(d, 1, sizeof d, fp);
    if (n >= 24 && !memcmp(d, "\x89PNG\r\n\x1a\n", 8)) {
        *width = be32(d + 16); *height = be32(d + 20);
    } else if (n >= 30 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBP", 4)) {
        if (!memcmp(d + 12, "VP8X", 4)) {
            *width = le24(d + 24) + 1; *height = le24(d + 27) + 1;
        } else if (!memcmp(d + 12, "VP8L", 4) && d[20] == 0x2f) {
            *width = 1 + d[21] + ((d[22] & 0x3f) << 8);
            *height = 1 + (d[22] >> 6) + (d[23] << 2) + ((d[24] & 0x0f) << 10);
        } else if (!memcmp(d + 12, "VP8 ", 4) && d[23] == 0x9d && d[24] == 0x01 && d[25] == 0x2a) {
            *width = le16(d + 26) & 0x3fff; *height = le16(d + 28) & 0x3fff;
        }
    } else if (n >= 4 && d[0] == 0xff && d[1] == 0xd8) {
        /* Skip JPEG segments without reading potentially large APP payloads. */
        long pos = 2;
        while (pos < (1 << 20) && !fseek(fp, pos, SEEK_SET)) {
            if (fgetc(fp) != 0xff) break;
            int marker;
            do { marker = fgetc(fp); } while (marker == 0xff);
            if (marker == EOF || marker == 0xd9 || marker == 0xda) break;
            pos = ftell(fp);
            if (pos < 0) break;
            if (marker == 0x01 || (marker >= 0xd0 && marker <= 0xd8)) continue;
            if (fread(d, 1, 7, fp) != 7 || be16(d) < 2) break;
            if (marker >= 0xc0 && marker <= 0xcf && marker != 0xc4 && marker != 0xc8 && marker != 0xcc) {
                if (be16(d) >= 7) { *height = be16(d + 3); *width = be16(d + 5); }
                break;
            }
            pos += be16(d);
        }
    }
}

typedef struct { FILE *fp; size_t bytes; const char *mime; } inline_img;

static int run_tool(server_t *s, const tool_def *t, jv args, sbuf *out, int *is_error, inline_img *img) {
    *is_error = 0;
    memset(img, 0, sizeof *img);
    if (t->kind == T_BATCH) {
        if (validate_args(t, args)) return -1;
        jv commands, stop;
        if (member(args, "commands", J_ARR, &commands) || member(args, "stopOnError", J_BOOL, &stop)) return -1;
        if (commands.t == J_NONE || !json_len(commands)) return slim_seterr("commands must not be empty");
        sb_puts(out, "{\"results\":[");
        size_t pos = 0, index = 0; jv item; int failures = 0, stopped = 0;
        while (json_next(commands, &pos, NULL, &item)) {
            argv_t av = {0};
            if (put_array(&av, item)) { av_free(&av); sb_free(out); return -1; }
            if (!av.n) { av_free(&av); sb_free(out); return slim_seterr("batch argv must not be empty"); }
            invoke_result ir;
            invoke_argv(s, av.v, av.n, 1, &ir);
            sbuf one = {0}; format_invoke(s->c, &ir, &one);
            if (index++) sb_putc(out, ',');
            sb_printf(out, "{\"index\":%zu,\"result\":", index - 1);
            sb_add(out, one.p, one.n); sb_putc(out, '}');
            sb_free(&one);
            if (ir.rc) {
                failures++;
                if (stop.t != J_NONE && json_bool(stop)) { stopped = 1; av_free(&av); break; }
            }
            av_free(&av);
        }
        sb_putc(out, ']');
        if (stopped) sb_puts(out, ",\"stopped\":true");
        if (failures) *is_error = 1;
        sb_puts(out, failures ? ",\"ok\":false}" : ",\"ok\":true}");
        return 0;
    }

    char tmp_shot[] = "/tmp/slim-mcp-shot-XXXXXX";
    int temporary = 0;
    int want_inline = 0;
    if (t->kind == T_SHOT) {
        int has_path = json_get(args, "path", NULL);
        jv inl;
        if (member(args, "inline", J_BOOL, &inl)) return -1;
        want_inline = (inl.t != J_NONE) ? json_bool(inl) : !has_path;
        if (!has_path) {
            int fd = mkstemp(tmp_shot);
            if (fd < 0) return slim_seterr("cannot create temporary screenshot");
            close(fd);
            temporary = 1;
        }
    }

    argv_t av = {0};
    if (build_args(s, t, args, &av, temporary ? tmp_shot : NULL)) {
        if (temporary) unlink(tmp_shot);
        av_free(&av); return -1;
    }
    invoke_result ir;
    invoke_argv(s, av.v, av.n, 0, &ir);
    if (t->kind == T_SHOT && !ir.rc) {
        char *path = json_get_str(args, "path");
        const char *readp = path ? path : tmp_shot;
        FILE *fp = fopen(readp, "rb");
        if (fp) {
            unsigned w = 0, h = 0;
            image_dimensions(fp, &w, &h);
            if (w && h) { out_i(s->c, "width", w); out_i(s->c, "height", h); }
            struct stat st;
            if (want_inline && !fstat(fileno(fp), &st) && S_ISREG(st.st_mode) &&
                st.st_size > 0 && st.st_size <= (12 << 20) && !fseek(fp, 0, SEEK_SET)) {
                img->fp = fp;
                img->bytes = (size_t)st.st_size;
                char *fmt = json_get_str(args, "format");
                const char *ext = fmt ? fmt : (strrchr(readp, '.') ? strrchr(readp, '.') + 1 : "png");
                img->mime = (!strcasecmp(ext, "jpg") || !strcasecmp(ext, "jpeg")) ? "image/jpeg" :
                            !strcasecmp(ext, "webp") ? "image/webp" : "image/png";
                free(fmt);
            } else fclose(fp);
        }
        free(path);
    }
    if (temporary) unlink(tmp_shot);
    format_invoke(s->c, &ir, out);
    *is_error = ir.rc != 0;
    av_free(&av);
    return 0;
}

static void log_event(server_t *s, const char *event, const char *detail, int rc) {
    if (!s->log) return;
    fprintf(s->log, "%lld %s", now_ms(), event);
    if (detail) fprintf(s->log, " %s", detail);
    if (rc >= 0) fprintf(s->log, " rc=%d", rc);
    fputc('\n', s->log); fflush(s->log);
}

static int write_response(server_t *s, const sbuf *b) {
    (void)s;
    return fwrite(b->p, 1, b->n, stdout) == b->n && fputc('\n', stdout) != EOF && fflush(stdout) == 0 ? 0 : -1;
}
static void begin_response(sbuf *b, jv id) {
    sb_puts(b, "{\"jsonrpc\":\"2.0\",\"id\":");
    if (id.p) sb_add(b, id.p, id.n); else sb_puts(b, "null");
}
static void send_result(server_t *s, jv *id, int notification, const char *result, size_t n) {
    if (notification) return;
    sbuf b = {0}; begin_response(&b, id ? *id : (jv){0});
    sb_puts(&b, ",\"result\":"); sb_add(&b, result, n); sb_putc(&b, '}');
    if (write_response(s, &b)) log_event(s, "stdout-write-failed", NULL, -1);
    sb_free(&b);
}
static void send_error(server_t *s, jv *id, int notification, int code, const char *message) {
    if (notification) return;
    sbuf b = {0}; begin_response(&b, id ? *id : (jv){0});
    sb_printf(&b, ",\"error\":{\"code\":%d,\"message\":", code);
    sb_jstrz(&b, message); sb_puts(&b, "}}");
    if (write_response(s, &b)) log_event(s, "stdout-write-failed", NULL, -1);
    sb_free(&b);
}
static void send_tool(server_t *s, jv *id, int notification, const sbuf *result, int is_error, const inline_img *img) {
    if (notification) return;
    sbuf b = {0};
    begin_response(&b, *id);
    sb_puts(&b, ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":");
    sb_jstr(&b, result->p, result->n);
    sb_putc(&b, '}');
    if (img->fp) {
        /* Base64 needs no JSON escaping. Only the final chunk can be padded. */
        unsigned char raw[3 * 4096];
        char enc[4 * 4096 + 1];
        sb_puts(&b, ",{\"type\":\"image\",\"data\":\"");
        if (fwrite(b.p, 1, b.n, stdout) != b.n) goto failed;
        sb_reset(&b);
        for (size_t left = img->bytes; left;) {
            size_t n = left < sizeof raw ? left : sizeof raw;
            if (fread(raw, 1, n, img->fp) != n) { is_error = 1; break; }
            size_t used = b64_encode(raw, n, enc);
            if (fwrite(enc, 1, used, stdout) != used) goto failed;
            left -= n;
        }
        sb_puts(&b, "\",\"mimeType\":");
        sb_jstrz(&b, img->mime);
        sb_putc(&b, '}');
    }
    sb_printf(&b, "],\"isError\":%s}}", is_error ? "true" : "false");
    if (write_response(s, &b)) goto failed;
    sb_free(&b);
    return;
failed:
    log_event(s, "stdout-write-failed", NULL, -1);
    sb_free(&b);
}

static void build_tools(server_t *s) {
    if (s->tools.n) return;
    sb_puts(&s->tools, "{\"tools\":[");
    for (size_t i = 0; i < sizeof TOOLS / sizeof TOOLS[0]; i++) {
        const tool_def *t = &TOOLS[i];
        if (i) sb_putc(&s->tools, ',');
        sb_puts(&s->tools, "{\"name\":"); sb_jstrz(&s->tools, t->name);
        sb_puts(&s->tools, ",\"description\":"); sb_jstrz(&s->tools, t->description);
        sb_puts(&s->tools, ",\"inputSchema\":{\"type\":\"object\",\"properties\":{");
        int required = 0;
        for (size_t k = 0; k < t->nprops; k++) {
            if (k) sb_putc(&s->tools, ',');
            sb_jstrz(&s->tools, t->props[k].name); sb_putc(&s->tools, ':');
            sb_puts(&s->tools, t->props[k].schema);
            if (t->props[k].required) required++;
        }
        sb_puts(&s->tools, "}");
        if (required) {
            sb_puts(&s->tools, ",\"required\":[");
            int n = 0;
            for (size_t k = 0; k < t->nprops; k++) if (t->props[k].required) {
                if (n++) sb_putc(&s->tools, ',');
                sb_jstrz(&s->tools, t->props[k].name);
            }
            sb_putc(&s->tools, ']');
        }
        sb_puts(&s->tools, ",\"additionalProperties\":false}}");
    }
    sb_puts(&s->tools, "]}");
}

static void remember_cancel(server_t *s, jv params) {
    jv id;
    if (params.t != J_OBJ || !json_get(params, "requestId", &id) || (id.t != J_STR && id.t != J_NUM)) return;
    for (size_t i = 0; i < s->ncancel; i++)
        if (strlen(s->cancelled[i]) == id.n && !memcmp(s->cancelled[i], id.p, id.n)) return;
    if (s->ncancel == sizeof s->cancelled / sizeof s->cancelled[0]) {
        free(s->cancelled[0]);
        memmove(s->cancelled, s->cancelled + 1, sizeof s->cancelled - sizeof s->cancelled[0]);
        s->ncancel--;
    }
    s->cancelled[s->ncancel++] = xstrndup(id.p, id.n);
}
static int take_cancel(server_t *s, jv id) {
    for (size_t i = 0; i < s->ncancel; i++) if (strlen(s->cancelled[i]) == id.n && !memcmp(s->cancelled[i], id.p, id.n)) {
        free(s->cancelled[i]);
        for (size_t k = i + 1; k < s->ncancel; k++) s->cancelled[k - 1] = s->cancelled[k];
        s->ncancel--;
        return 1;
    }
    return 0;
}

static void handle_document(server_t *s, jv doc) {
    jv id = {0}, method = {0}, params = {0};
    int has_id = 0, notification = 0;
    if (doc.t != J_OBJ) { send_error(s, NULL, 0, -32600, "expected one JSON-RPC object (batches are not supported)"); return; }
    if (json_get(doc, "id", &id)) {
        has_id = 1;
        if (id.t != J_STR && id.t != J_NUM && id.t != J_NULL) {
            send_error(s, NULL, 0, -32600, "id must be a string, number, or null"); return;
        }
    }
    if (!json_get(doc, "jsonrpc", &method) || !json_str_eq(method, "2.0")) {
        send_error(s, has_id ? &id : NULL, 0, -32600, "jsonrpc must be \"2.0\""); return;
    }
    if (!json_get(doc, "method", &method) || method.t != J_STR) {
        send_error(s, has_id ? &id : NULL, 0, -32600, "method must be a string"); return;
    }
    notification = !has_id;
    char *name = json_str(method);
    json_get(doc, "params", &params);

    if (!strcmp(name, "notifications/cancelled")) { remember_cancel(s, params); free(name); return; }
    if (!strcmp(name, "notifications/initialized")) { log_event(s, "initialized", NULL, -1); free(name); return; }
    if (!strcmp(name, "initialize")) {
        if (params.t != J_NONE && params.t != J_NULL && params.t != J_OBJ) {
            send_error(s, &id, notification, -32602, "initialize params must be an object"); free(name); return;
        }
        const char *version = "2025-03-26";
        jv asked;
        if (params.t == J_OBJ && json_get(params, "protocolVersion", &asked)) {
            if (asked.t != J_STR) { send_error(s, &id, notification, -32602, "protocolVersion must be a string"); free(name); return; }
            if (json_str_eq(asked, "2024-11-05") || json_str_eq(asked, "2025-03-26")) version = json_str_eq(asked, "2024-11-05") ? "2024-11-05" : "2025-03-26";
        }
        sbuf b = {0};
        sb_puts(&b, "{\"protocolVersion\":"); sb_jstrz(&b, version);
        sb_puts(&b, ",\"capabilities\":{\"tools\":{\"listChanged\":false}},\"serverInfo\":{\"name\":\"slimium\",\"title\":\"slimium unified low-memory Chromium\",\"version\":"); sb_jstrz(&b, SLIM_VERSION);
        sb_puts(&b, "},\"instructions\":\"Drive one persistent low-RAM slimium browser session with full CLI & QA tools (navigate, snapshot, click, type, act, wait, eval, screenshot, console, net, inspect, mark/marks, upload, dialog, inject, grant, downloads, tabs/gc, suspend/wake, session_save/load, handoff, diagnostics, slim_cli, slim_batch, slim_cdp). Prefer snapshot/text before screenshots.\"}");
        send_result(s, &id, notification, b.p, b.n); sb_free(&b);
        log_event(s, "initialize", version, -1);
    } else if (!strcmp(name, "ping")) {
        send_result(s, &id, notification, "{}", 2);
    } else if (!strcmp(name, "tools/list")) {
        build_tools(s); send_result(s, &id, notification, s->tools.p, s->tools.n);
    } else if (!strcmp(name, "tools/call")) {
        if (params.t != J_OBJ) { send_error(s, &id, notification, -32602, "tools/call params must be an object"); free(name); return; }
        jv tool_name;
        if (!json_get(params, "name", &tool_name) || tool_name.t != J_STR) {
            send_error(s, &id, notification, -32602, "tools/call needs a string name"); free(name); return;
        }
        char *tn = json_str(tool_name);
        size_t i;
        for (i = 0; i < sizeof TOOLS / sizeof TOOLS[0]; i++) if (!strcmp(tn, TOOLS[i].name)) break;
        if (i == sizeof TOOLS / sizeof TOOLS[0]) {
            send_error(s, &id, notification, -32602, "unknown tool"); free(tn); free(name); return;
        }
        if (has_id && take_cancel(s, id)) {
            send_error(s, &id, notification, -32800, "request cancelled"); free(tn); free(name); return;
        }
        jv args;
        if (!json_get(params, "arguments", &args)) { args.p = "{}"; args.n = 2; args.t = J_OBJ; }
        sbuf result = {0}; int is_error = 0; inline_img img;
        if (run_tool(s, &TOOLS[i], args, &result, &is_error, &img)) {
            send_error(s, &id, notification, -32602, slim_errmsg());
            log_event(s, "tool-invalid", TOOLS[i].name, -1);
        } else {
            send_tool(s, &id, notification, &result, is_error, &img);
            log_event(s, "tool", TOOLS[i].name, is_error);
        }
        if (img.fp) fclose(img.fp);
        sb_free(&result); free(tn);
    } else {
        send_error(s, &id, notification, -32601, "method not found");
    }
    free(name);
}

static int blank_line(const char *s, size_t n) {
    for (size_t i = 0; i < n; i++) if (!isspace((unsigned char)s[i])) return 0;
    return 1;
}
static int read_message(char **msg, size_t *len) {
    char *line = NULL; size_t cap = 0; ssize_t n;
    *msg = NULL; *len = 0;
    for (;;) {
        n = getline(&line, &cap, stdin);
        if (n < 0) { free(line); return ferror(stdin) ? -1 : 0; }
        if (!blank_line(line, (size_t)n)) break;
    }
    if (n >= 15 && !strncasecmp(line, "Content-Length:", 15)) {
        char *end = NULL; errno = 0;
        const char *number = line + 15;
        while (*number == ' ' || *number == '\t') number++;
        if (*number == '-') { free(line); return 1; }
        unsigned long long want = strtoull(number, &end, 10);
        while (end && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n')) end++;
        if (errno || !end || *end) { free(line); return 1; }
        while ((n = getline(&line, &cap, stdin)) >= 0 && !blank_line(line, (size_t)n)) {}
        if (n < 0) { free(line); return ferror(stdin) ? -1 : 0; }
        if (want > MCP_MAX_MESSAGE) {
            unsigned char buf[8192]; unsigned long long left = want;
            while (left) {
                size_t take = left > sizeof buf ? sizeof buf : (size_t)left;
                size_t got = fread(buf, 1, take, stdin);
                if (!got) { free(line); return ferror(stdin) ? -1 : 0; }
                left -= got;
            }
            free(line); return 1;
        }
        char *body = xmalloc((size_t)want + 1);
        size_t got = 0;
        while (got < (size_t)want) {
            size_t r = fread(body + got, 1, (size_t)want - got, stdin);
            if (!r) { free(body); free(line); return ferror(stdin) ? -1 : 0; }
            got += r;
        }
        body[got] = 0; free(line); *msg = body; *len = got; return 1;
    }
    if ((size_t)n > MCP_MAX_MESSAGE) { free(line); return 1; }
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    *msg = line; *len = (size_t)n; return 1;
}

int slim_mcp_serve(ctx_t *c, const char *memory_profile) {
    server_t s;
    memset(&s, 0, sizeof s);
    s.c = c; s.session = c->session; s.tab = c->tab; s.profile = memory_profile;
    s.port = c->port; s.timeout = c->timeout; s.timeout_set = c->timeout_set;
    unsetenv("SLIM_DEBUG");
    /* One MCP connection is one agent: with SLIM_AGENT=auto it gets a tab of its own. */
    const char *ag = getenv("SLIM_AGENT");
    if (ag && !strcmp(ag, "auto")) { char b[32]; snprintf(b, sizeof b, "mcp-%d", (int)getpid()); setenv("SLIM_AGENT", b, 1); }
    c->json = 1;
    const char *lp = getenv("SLIM_MCP_LOG");
    if (lp && *lp && strcmp(lp, "0")) {
        if (!strcmp(lp, "1") || !strcmp(lp, "-") || !strcmp(lp, "stderr")) s.log = stderr;
        else {
            int fd = open(lp, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
            if (fd < 0 || !(s.log = fdopen(fd, "a"))) {
                int e = errno; if (fd >= 0) close(fd);
                return slim_seterr("SLIM_MCP_LOG %s: %s", lp, strerror(e));
            }
            s.close_log = 1;
        }
    }
    log_event(&s, "start", NULL, -1);
    int result = 0;
    for (;;) {
        char *msg; size_t len;
        int r = read_message(&msg, &len);
        if (r == 0) break;
        if (r < 0) { result = slim_seterr("MCP stdin: read failed"); break; }
        if (!msg) { send_error(&s, NULL, 0, -32700, "parse error or request too large"); continue; }
        jv doc;
        if (json_parse(msg, len, &doc)) send_error(&s, NULL, 0, -32700, "parse error");
        else handle_document(&s, doc);
        free(msg);
    }
    log_event(&s, "exit", NULL, result);
    for (size_t i = 0; i < s.ncancel; i++) free(s.cancelled[i]);
    sb_free(&s.tools);
    if (s.close_log) fclose(s.log);
    return result;
}
