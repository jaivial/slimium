/* Unified QA, observability, persistent grants/injects, virtual tab suspension,
 * named contexts, session save/load, diagnostics, handoff and SEO commands.
 * C11 + libc/POSIX only. Registered via src/cmd_modules.c. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "qa.h"
#include "b64.h"
#include "gov.h"
#include "hold.h"
#include "interact.h"
#include "mem.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- in-page console + fetch/XHR ring buffer ---- */
const char SLIM_CONSOLE_JS[] =
"(function(){"
"var K=Symbol.for('slimium.console'),CK=Symbol.for('cu.console');"
"if(window[K])return;"
"var buf=[],seq=0,MAX=1000,net=[],nseq=0,NMAX=500;"
"function req(m,u,st,ms,k,err){try{u=String(u);if(u.indexOf(location.origin+'/')===0)u=u.slice(location.origin.length);"
"if(u.length>600)u=u.slice(0,600)+'...';var e={n:++nseq,t:Date.now(),method:m,url:u,status:st,ms:ms,kind:k};"
"if(err)e.error=String(err).slice(0,200);net.push(e);if(net.length>NMAX)net.shift()}catch(x){}}"
"function str(a){try{if(typeof a==='string')return a;if(a instanceof Error)return a.stack||String(a);"
"if(typeof a==='function')return 'function '+a.name;if(a&&typeof a==='object'){var seen=[];"
"return JSON.stringify(a,function(k,v){if(typeof v==='bigint')return String(v);if(v&&typeof v==='object'){if(seen.indexOf(v)>-1)return '[Circular]';seen.push(v)}return v})}"
"return String(a)}catch(e){try{return String(a)}catch(e2){return '[unprintable]'}}}"
"function add(lv,tx,ex){tx=String(tx);if(tx.length>2000)tx=tx.slice(0,2000)+'...';"
"var e={n:++seq,t:Date.now(),level:lv,text:tx,page:location.href};if(ex)for(var k in ex)e[k]=ex[k];"
"buf.push(e);if(buf.length>MAX)buf.shift()}"
"var mp={log:'log',info:'info',debug:'debug',warn:'warn',error:'error',trace:'trace',assert:'error',table:'log',dir:'log',dirxml:'log'};"
"Object.keys(mp).forEach(function(m){var o=console[m];if(typeof o!=='function')return;try{"
"console[m]=new Proxy(o,{apply:function(tg,sf,ag){try{var a=Array.prototype.slice.call(ag);"
"if(m==='assert'){if(a[0])return Reflect.apply(tg,sf,ag);a=['Assertion failed:'].concat(a.slice(1))}"
"add(mp[m],a.map(str).join(' '))}catch(e){}return Reflect.apply(tg,sf,ag)}})}catch(e){}});"
"addEventListener('error',function(ev){try{var t=ev.target;if(t&&t!==window&&t.tagName){"
"add('network','Failed to load '+t.tagName.toLowerCase()+' '+(t.currentSrc||t.src||t.href||''),{kind:'resource'})}"
"else{add('exception',(ev.message||'error')+' at '+ev.filename+':'+ev.lineno+':'+ev.colno+(ev.error&&ev.error.stack?'\\n'+ev.error.stack:''))}}catch(e){}},true);"
"addEventListener('unhandledrejection',function(ev){try{add('exception','Unhandled promise rejection: '+str(ev.reason))}catch(e){}});"
"document.addEventListener('securitypolicyviolation',function(ev){try{add('csp','Blocked by CSP ('+ev.violatedDirective+'): '+ev.blockedURI+(ev.sourceFile?' from '+ev.sourceFile+':'+ev.lineNumber:''))}catch(e){}},true);"
"try{var of=window.fetch;if(typeof of==='function'){window.fetch=new Proxy(of,{apply:function(tg,sf,ag){"
"var p=Reflect.apply(tg,sf,ag),u='',m='GET',t0=Date.now();try{u=String(ag[0]&&ag[0].url?ag[0].url:ag[0]);m=String((ag[1]&&ag[1].method)||(ag[0]&&ag[0].method)||'GET').toUpperCase()}catch(e){}"
"p.then(function(r){req(m,u,r?r.status:0,Date.now()-t0,'fetch');if(r&&r.status>=400)add('network',m+' '+u+' -> '+r.status+' '+(r.statusText||''),{kind:'fetch',status:r.status})},"
"function(err){req(m,u,0,Date.now()-t0,'fetch',str(err));add('network',m+' '+u+' failed: '+str(err),{kind:'fetch'})});return p}})}}catch(e){}"
"try{var xo=XMLHttpRequest.prototype.open,xs=XMLHttpRequest.prototype.send;"
"XMLHttpRequest.prototype.open=new Proxy(xo,{apply:function(tg,sf,ag){try{sf.__sm=String(ag[0]||'GET').toUpperCase();sf.__su=String(ag[1]||'')}catch(e){}return Reflect.apply(tg,sf,ag)}});"
"XMLHttpRequest.prototype.send=new Proxy(xs,{apply:function(tg,sf,ag){try{var t0=Date.now();"
"sf.addEventListener('loadend',function(){var m=sf.__sm||'GET',u=sf.__su||'',st=sf.status||0;"
"req(m,u,st,Date.now()-t0,'xhr',st===0?'network error':'');"
"if(st===0||st>=400)add('network',m+' '+u+(st?' -> '+st:' failed'),{kind:'xhr',status:st})})}catch(e){}return Reflect.apply(tg,sf,ag)}})}catch(e){}"
"window[K]=window[CK]={buf:buf,net:net,clear:function(){buf.length=0},clearNet:function(){net.length=0},seq:function(){return seq},nseq:function(){return nseq}};"
"})()";

int qa_ensure_console(ctx_t *c) {
    if (ctx_page(c)) return -1;
    jv tmp;
    return ctx_eval_in(c, c->sid, SLIM_CONSOLE_JS, NULL, &tmp);
}

static const char *session_key(ctx_t *c, char buf[64]) {
    if (c->port) { snprintf(buf, 64, "port-%d", c->port); return buf; }
    return c->session;
}

static int qa_file(ctx_t *c, const char *ext, char *out, size_t n) {
    char key[64];
    return state_path(session_key(c, key), ext, out, (unsigned)n);
}

static void notify_keeper(ctx_t *c) {
    if (c->port) return;
    int pid = hold_owner(c->session, NULL);
    if (pid > 0) kill(pid, SIGUSR1);
}

/* Glob match (* and ?). */
int qa_glob_match(const char *pat, const char *str) {
    if (!pat || !str) return 0;
    const char *star = NULL, *ss = str;
    while (*str) {
        if (*pat == '?' || *pat == *str) { pat++; str++; }
        else if (*pat == '*') { star = pat++; ss = str; }
        else if (star) { pat = star + 1; str = ++ss; }
        else return 0;
    }
    while (*pat == '*') pat++;
    return *pat == 0;
}

/* ---- persistent console reader (cu-compatible) ---- */
static int level_mask(const char *spec, unsigned *mask) {
    static const char *const LVS[] = {"debug","log","info","trace","warn","error","exception","csp","network","dialog",NULL};
    *mask = 0;
    if (!spec || !*spec || !strcasecmp(spec, "all")) { *mask = 0x3FFu; return 0; }
    char *cp = xstrdup(spec), *sv = NULL;
    for (char *t = strtok_r(cp, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
        while (*t == ' ') t++;
        size_t l = strlen(t);
        while (l && t[l - 1] == ' ') t[--l] = 0;
        if (!l) continue;
        if (!strcasecmp(t, "all")) { *mask = 0x3FFu; free(cp); return 0; }
        int plus = t[l - 1] == '+';
        if (plus) t[--l] = 0;
        if (!strcasecmp(t, "verbose")) t = (char *)"debug";
        int idx = -1;
        for (int i = 0; LVS[i]; i++) if (!strcasecmp(t, LVS[i])) { idx = i; break; }
        if (idx < 0) { free(cp); return slim_seterr("unknown console level '%s'", spec); }
        if (plus) { for (int i = idx; LVS[i]; i++) *mask |= (1u << i); }
        else *mask |= (1u << idx);
    }
    free(cp);
    return 0;
}

int qa_console_read(ctx_t *c, const char *level, const char *grep, long limit, long since, int clear_buf) {
    unsigned mask = 0x3FFu;
    if (level_mask(level, &mask)) return -1;
    if (qa_ensure_console(c)) return -1;
    static const char *const LVS[] = {"debug","log","info","trace","warn","error","exception","csp","network","dialog",NULL};
    sbuf js = {0};
    sb_puts(&js, "(function(){var s=window[Symbol.for('slimium.console')];if(!s)return {entries:[],seq:0};var allow={");
    for (int i = 0; LVS[i]; i++) if (mask & (1u << i)) sb_printf(&js, "%s:1,", LVS[i]);
    sb_printf(&js, "_:0},g="); sb_jstrz(&js, grep ? grep : "");
    sb_printf(&js, ",si=%ld,lm=%ld,es=s.buf.filter(function(e){if(!allow[e.level])return false;if(e.n<=si)return false;if(g&&e.text.indexOf(g)<0)return false;return true});", since, limit);
    sb_puts(&js, "if(es.length>lm)es=es.slice(es.length-lm);var sq=s.seq();");
    if (clear_buf) sb_puts(&js, "s.clear();");
    sb_puts(&js, "return {entries:es,seq:sq}})()");
    char *resp; jv obj, val, arr, item;
    int rc = ctx_eval(c, js.p, &resp, &obj);
    sb_free(&js);
    if (rc) return -1;
    if (!json_get(obj, "value", &val) || !json_get(val, "entries", &arr)) { free(resp); return slim_seterr("console: bad reply"); }
    out_raw(c, "messages", arr.p, arr.n);
    out_raw(c, "entries", arr.p, arr.n);
    out_i(c, "seq", (long long)json_get_num(val, "seq", 0));
    size_t pos = 0; int n = 0;
    while (json_next(arr, &pos, NULL, &item)) {
        char *lv = json_get_str(item, "level"), *tx = json_get_str(item, "text");
        long long seq = (long long)json_get_num(item, "n", 0);
        out_t(c, "%s#%lld %s\t%s", n++ ? "\n" : "", seq, lv ? lv : "log", tx ? tx : "");
        free(lv); free(tx);
    }
    out_i(c, "count", n);
    free(resp);
    return 0;
}

/* ---- net ---- */
static int cmd_net(ctx_t *c, int argc, char **argv) {
    const char *grep = opt_val(c, &argc, argv, "--grep");
    const char *lims = opt_val(c, &argc, argv, "--limit");
    const char *sins = opt_val(c, &argc, argv, "--since");
    int failed = opt_flag(&argc, argv, "--failed");
    int clear_buf = opt_flag(&argc, argv, "--clear");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc) return usage_err(c, "net [--grep S] [--failed] [--limit N] [--since N] [--clear]");
    long limit = 200, since = 0;
    if (lims && (parse_int(lims, &limit) || limit < 1 || limit > 10000)) return usage_err(c, "bad --limit");
    if (sins && (parse_int(sins, &since) || since < 0)) return usage_err(c, "bad --since");
    if (qa_ensure_console(c)) return -1;
    sbuf js = {0};
    sb_puts(&js, "(function(){var s=window[Symbol.for('slimium.console')];if(!s)return {requests:[],seq:0};var g=");
    sb_jstrz(&js, grep ? grep : "");
    sb_printf(&js, ",fl=%s,si=%ld,lm=%ld,es=s.net.filter(function(e){if(e.n<=si)return false;if(fl&&!(e.status===0||e.status>=400))return false;if(g&&(e.method+' '+e.url).indexOf(g)<0)return false;return true});",
              failed ? "true" : "false", since, limit);
    sb_puts(&js, "if(es.length>lm)es=es.slice(es.length-lm);var sq=s.nseq();");
    if (clear_buf) sb_puts(&js, "s.clearNet();");
    sb_puts(&js, "return {requests:es,seq:sq}})()");
    char *resp; jv obj, val, arr, item;
    int rc = ctx_eval(c, js.p, &resp, &obj);
    sb_free(&js);
    if (rc) return -1;
    if (!json_get(obj, "value", &val) || !json_get(val, "requests", &arr)) { free(resp); return slim_seterr("net: bad reply"); }
    out_raw(c, "requests", arr.p, arr.n);
    out_i(c, "seq", (long long)json_get_num(val, "seq", 0));
    size_t pos = 0; int n = 0;
    while (json_next(arr, &pos, NULL, &item)) {
        char *m = json_get_str(item, "method"), *u = json_get_str(item, "url"), *err = json_get_str(item, "error");
        long long st = (long long)json_get_num(item, "status", 0);
        long long ms = (long long)json_get_num(item, "ms", 0);
        long long seq = (long long)json_get_num(item, "n", 0);
        out_t(c, "%s#%lld %s %s -> %lld (%lldms)%s%s", n++ ? "\n" : "", seq, m ? m : "GET", u ? u : "", st, ms, err ? " " : "", err ? err : "");
        free(m); free(u); free(err);
    }
    out_i(c, "count", n);
    free(resp);
    return 0;
}

/* ---- QA marks & overlays ---- */
static int marks_load(ctx_t *c, char **raw, size_t *len, jv *arr) {
    char p[PATH_MAX];
    *raw = NULL; *len = 0;
    if (qa_file(c, ".marks.json", p, sizeof p)) return -1;
    if (read_file(p, raw, len, 4u << 20)) { *raw = xstrdup("[]"); *len = 2; }
    if (json_parse(*raw, *len, arr) || arr->t != J_ARR) { free(*raw); *raw = xstrdup("[]"); *len = 2; json_parse(*raw, *len, arr); }
    return 0;
}

static int cmd_mark(ctx_t *c, int argc, char **argv) {
    const char *by_sel = opt_val(c, &argc, argv, "--selector");
    const char *by_ref = opt_val(c, &argc, argv, "--ref");
    const char *sev = opt_val(c, &argc, argv, "--severity");
    if (opt_done(c, &argc, argv)) return -1;
    if (!sev) sev = "major";
    if (strcmp(sev, "blocker") && strcmp(sev, "major") && strcmp(sev, "minor") && strcmp(sev, "nit"))
        return usage_err(c, "bad --severity '%s' (blocker|major|minor|nit)", sev);
    const char *loc = NULL, *note = NULL;
    if (by_ref || by_sel) {
        if (argc != 1) return usage_err(c, "mark (--ref REF | --selector CSS) NOTE [--severity S]");
        loc = by_ref ? by_ref : by_sel; note = argv[0];
    } else {
        if (argc != 2) return usage_err(c, "mark REF|LOCATOR NOTE [--severity S]");
        loc = argv[0]; note = argv[1];
    }
    if (ctx_page(c)) return -1;
    char *info_json = NULL, *ref = NULL;
    if (interact_inspect_json(c, loc, &info_json, &ref)) return -1;
    char *uresp = NULL; jv uobj;
    char *page_url = NULL;
    if (ctx_eval(c, "location.href", &uresp, &uobj) == 0) {
        page_url = json_get_str(uobj, "value");
        free(uresp);
    }
    char *raw = NULL; size_t len = 0; jv arr, item;
    if (marks_load(c, &raw, &len, &arr)) { free(info_json); free(ref); free(page_url); return -1; }
    int next_id = 1;
    sbuf out = {0}; sb_putc(&out, '[');
    size_t pos = 0; int n = 0;
    while (json_next(arr, &pos, NULL, &item)) {
        if (n++) sb_putc(&out, ',');
        sb_add(&out, item.p, item.n);
        char *tid = json_get_str(item, "tab");
        if (tid && !strcmp(tid, c->tid)) {
            int id = (int)json_get_num(item, "id", 0);
            if (id >= next_id) next_id = id + 1;
        }
        free(tid);
    }
    if (n) sb_putc(&out, ',');
    sbuf entry = {0};
    sb_printf(&entry, "{\"id\":%d,\"time\":%lld,\"tab\":", next_id, (long long)time(NULL) * 1000);
    sb_jstrz(&entry, c->tid);
    sb_puts(&entry, ",\"url\":"); sb_jstrz(&entry, page_url ? page_url : "");
    sb_puts(&entry, ",\"severity\":"); sb_jstrz(&entry, sev);
    sb_puts(&entry, ",\"note\":"); sb_jstrz(&entry, note);
    sb_puts(&entry, ",\"element\":"); sb_puts(&entry, info_json);
    sb_putc(&entry, '}');
    sb_add(&out, entry.p, entry.n);
    sb_puts(&out, "]\n");
    char p[PATH_MAX];
    int rc = qa_file(c, ".marks.json", p, sizeof p) || write_file(p, out.p, out.n, 1);
    if (!rc) {
        out_i(c, "id", next_id); out_s(c, "severity", sev); out_s(c, "note", note);
        out_s(c, "ref", ref); out_raw(c, "mark", entry.p, entry.n);
        out_t(c, "#%d [%s] %s (%s)", next_id, sev, note, ref ? ref : loc);
    }
    sb_free(&entry); sb_free(&out); free(raw); free(info_json); free(ref); free(page_url);
    return rc;
}

static int cmd_marks(ctx_t *c, int argc, char **argv) {
    int md = opt_flag(&argc, argv, "--md");
    int all_tabs = opt_flag(&argc, argv, "--all");
    const char *fmt = opt_val(c, &argc, argv, "--format");
    if (fmt && !strcmp(fmt, "md")) md = 1;
    int do_clear = opt_flag(&argc, argv, "--clear");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc == 1 && !strcmp(argv[0], "clear")) { do_clear = 1; argc = 0; }
    if (argc) return usage_err(c, "marks [--md] [--all] [clear]");
    if (ctx_page(c)) return -1;
    char *raw = NULL; size_t len = 0; jv arr, item;
    if (marks_load(c, &raw, &len, &arr)) return -1;
    if (do_clear) {
        sbuf keep = {0}; sb_putc(&keep, '[');
        size_t pos = 0; int k = 0, removed = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *tid = json_get_str(item, "tab");
            int mine = all_tabs || (tid && !strcmp(tid, c->tid));
            free(tid);
            if (mine) { removed++; continue; }
            if (k++) sb_putc(&keep, ',');
            sb_add(&keep, item.p, item.n);
        }
        sb_puts(&keep, "]\n");
        char p[PATH_MAX];
        if (qa_file(c, ".marks.json", p, sizeof p) == 0) {
            if (k) write_file(p, keep.p, keep.n, 1); else unlink(p);
        }
        sb_free(&keep); free(raw);
        out_i(c, "cleared", removed); out_t(c, "cleared %d mark%s", removed, removed == 1 ? "" : "s");
        return 0;
    }
    sbuf list = {0}; sb_putc(&list, '[');
    sbuf mdb = {0};
    size_t pos = 0; int n = 0;
    while (json_next(arr, &pos, NULL, &item)) {
        char *tid = json_get_str(item, "tab");
        int mine = all_tabs || (tid && !strcmp(tid, c->tid));
        free(tid);
        if (!mine) continue;
        if (n++) sb_putc(&list, ',');
        sb_add(&list, item.p, item.n);
        int id = (int)json_get_num(item, "id", n);
        char *sev = json_get_str(item, "severity"), *note = json_get_str(item, "note"), *url = json_get_str(item, "url");
        char *sel = json_get_str(item, "element.selector"), *testid = json_get_str(item, "element.testid");
        char *lms = json_get_str(item, "element.landmarks"), *cmp = json_get_str(item, "element.component");
        char *src = json_get_str(item, "element.source"), *ref = json_get_str(item, "element.ref");
        long long bx = (long long)json_get_num(item, "element.box.x", 0), by = (long long)json_get_num(item, "element.box.y", 0);
        long long bw = (long long)json_get_num(item, "element.box.w", 0), bh = (long long)json_get_num(item, "element.box.h", 0);
        if (md) {
            sb_printf(&mdb, "### #%d [%s] %s\n", id, sev ? sev : "major", note ? note : "");
            if (url && *url) sb_printf(&mdb, "- **URL**: `%s`\n", url);
            if (sel && *sel) sb_printf(&mdb, "- **Selector**: `%s`%s%s\n", sel, ref ? " (" : "", ref ? ref : "");
            if (ref && *ref && sel && *sel) { mdb.n--; sb_puts(&mdb, ")\n"); }
            if (testid && *testid) sb_printf(&mdb, "- **Test ID**: `%s`\n", testid);
            if (lms && *lms) sb_printf(&mdb, "- **Landmarks**: `%s`\n", lms);
            if ((cmp && *cmp) || (src && *src))
                sb_printf(&mdb, "- **Component**: `%s`%s%s\n", cmp && *cmp ? cmp : "-", src && *src ? " at " : "", src && *src ? src : "");
            sb_printf(&mdb, "- **Box**: `%lld,%lld %lldx%lld`\n\n", bx, by, bw, bh);
        } else {
            out_t(c, "%s#%d [%s] %s\t%s", n > 1 ? "\n" : "", id, sev ? sev : "major", note ? note : "", sel ? sel : "");
        }
        free(sev); free(note); free(url); free(sel); free(testid); free(lms); free(cmp); free(src); free(ref);
    }
    sb_putc(&list, ']');
    out_i(c, "count", n);
    out_raw(c, "marks", list.p, list.n);
    if (md) {
        if (!n) sb_puts(&mdb, "_No QA marks on this tab._\n");
        out_sn(c, "markdown", mdb.p, mdb.n);
        sb_add(&c->ot, mdb.p, mdb.n);
    } else if (!n) out_t(c, "no marks");
    sb_free(&mdb); sb_free(&list); free(raw);
    return 0;
}

int qa_overlay_marks(ctx_t *c, const char *tid) {
    char *raw = NULL; size_t len = 0; jv arr, item;
    if (marks_load(c, &raw, &len, &arr)) return -1;
    sbuf boxes = {0}; sb_putc(&boxes, '[');
    size_t pos = 0; int n = 0;
    while (json_next(arr, &pos, NULL, &item)) {
        char *t = json_get_str(item, "tab");
        int mine = !tid || (t && !strcmp(t, tid));
        free(t);
        if (!mine) continue;
        char *sel = json_get_str(item, "element.selector"), *sev = json_get_str(item, "severity");
        int id = (int)json_get_num(item, "id", n + 1);
        if (sel) {
            if (n++) sb_putc(&boxes, ',');
            sb_printf(&boxes, "{\"id\":%d,\"sev\":", id); sb_jstrz(&boxes, sev ? sev : "major");
            sb_puts(&boxes, ",\"sel\":"); sb_jstrz(&boxes, sel); sb_putc(&boxes, '}');
        }
        free(sel); free(sev);
    }
    sb_putc(&boxes, ']');
    free(raw);
    if (!n) { sb_free(&boxes); return 0; }
    sbuf js = {0};
    sb_puts(&js, "(function(ms){var root=document.getElementById('__slimium_ov');if(root)root.remove();"
      "root=document.createElement('div');root.id='__slimium_ov';root.style.cssText='position:fixed;inset:0;pointer-events:none;z-index:2147483647';"
      "function F(s){var r=document,e=null,ps=s.split(' >>> ');for(var i=0;i<ps.length;i++){if(!r)return null;e=r.querySelector(ps[i]);r=e&&e.shadowRoot}return e}"
      "var col={blocker:'#dc2626',major:'#ea580c',minor:'#ca8a04',nit:'#2563eb'};"
      "ms.forEach(function(m){var e=F(m.sel);if(!e)return;var b=e.getBoundingClientRect();if(b.width<=0||b.height<=0)return;"
      "var c=col[m.sev]||'#dc2626',d=document.createElement('div');d.style.cssText='position:fixed;left:'+b.left+'px;top:'+b.top+'px;width:'+b.width+'px;height:'+b.height+'px;border:2px solid '+c+';box-sizing:border-box;background:'+c+'18';"
      "var l=document.createElement('span');l.textContent='#'+m.id;l.style.cssText='position:absolute;top:-18px;left:-2px;background:'+c+';color:#fff;font:700 11px/16px sans-serif;padding:0 5px;border-radius:3px';"
      "d.appendChild(l);root.appendChild(d)});document.documentElement.appendChild(root);return ms.length})(");
    sb_add(&js, boxes.p, boxes.n); sb_putc(&js, ')');
    jv tmp;
    int rc = ctx_eval(c, js.p, NULL, &tmp);
    sb_free(&js); sb_free(&boxes);
    return rc;
}

int qa_overlay_annotate(ctx_t *c, const char *spec) {
    sbuf js = {0};
    sb_puts(&js, "(function(spec){var refs=window.__slimiumRefs||{};var ks=Object.keys(refs);"
      "if(spec&&spec!=='all'){var w={};spec.split(',').forEach(function(x){x=x.trim();if(x){w[x]=1;w[x[0]==='@'?x:'@'+x]=1}});ks=ks.filter(function(k){return w[k]})}"
      "var root=document.getElementById('__slimium_ov');if(!root){root=document.createElement('div');root.id='__slimium_ov';root.style.cssText='position:fixed;inset:0;pointer-events:none;z-index:2147483647';document.documentElement.appendChild(root)}"
      "ks.forEach(function(k){var e=refs[k];if(!e||!e.isConnected)return;var b=e.getBoundingClientRect();if(b.width<=0||b.height<=0)return;"
      "var d=document.createElement('div');d.style.cssText='position:fixed;left:'+b.left+'px;top:'+b.top+'px;width:'+b.width+'px;height:'+b.height+'px;border:1.5px solid #2563eb;box-sizing:border-box';"
      "var l=document.createElement('span');l.textContent=k.replace(/^@/,'');l.style.cssText='position:absolute;top:-15px;left:-1px;background:#2563eb;color:#fff;font:700 10px/14px monospace;padding:0 3px;border-radius:2px';"
      "d.appendChild(l);root.appendChild(d)});return ks.length})(");
    sb_jstrz(&js, spec ? spec : "all"); sb_putc(&js, ')');
    jv tmp;
    int rc = ctx_eval(c, js.p, NULL, &tmp);
    sb_free(&js);
    return rc;
}

void qa_overlay_clear(ctx_t *c) {
    jv tmp;
    ctx_eval(c, "(function(){var r=document.getElementById('__slimium_ov');if(r)r.remove()})()", NULL, &tmp);
}

/* ---- persistent inject scripts ---- */
static int cmd_inject(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "inject add NAME --match GLOB (--js CODE|--file F) [--retry-ms N] [--keep-open URL] | list | rm NAME | run NAME");
    const char *sub = argv[0]; argc--; argv++;
    char p[PATH_MAX];
    if (qa_file(c, ".injects.json", p, sizeof p)) return -1;
    char *raw = NULL; size_t len = 0; jv arr, item;
    if (read_file(p, &raw, &len, 4u << 20) || json_parse(raw, len, &arr) || arr.t != J_ARR) {
        free(raw); raw = xstrdup("[]"); len = 2; json_parse(raw, len, &arr);
    }
    if (!strcmp(sub, "list")) {
        if (opt_done(c, &argc, argv) || argc) { free(raw); return usage_err(c, "inject list"); }
        out_raw(c, "injects", arr.p, arr.n);
        size_t pos = 0; int n = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name"), *m = json_get_str(item, "match");
            out_t(c, "%s%s\t%s", n++ ? "\n" : "", nm ? nm : "", m ? m : "");
            free(nm); free(m);
        }
        if (!n) out_t(c, "no registered scripts");
        out_i(c, "count", n); free(raw); return 0;
    }
    if (!strcmp(sub, "add")) {
        const char *match = opt_val(c, &argc, argv, "--match");
        const char *js_arg = opt_val(c, &argc, argv, "--js");
        const char *file_arg = opt_val(c, &argc, argv, "--file");
        const char *retry_s = opt_val(c, &argc, argv, "--retry-ms");
        const char *keep_open = opt_val(c, &argc, argv, "--keep-open");
        if (opt_done(c, &argc, argv) || argc != 1 || !match || (!js_arg && !file_arg)) {
            free(raw); return usage_err(c, "inject add NAME --match GLOB (--js CODE | --file F) [--retry-ms N] [--keep-open URL]");
        }
        const char *name = argv[0];
        char *owned_js = NULL;
        if (file_arg) {
            if (read_file(file_arg, &owned_js, NULL, 1u << 20)) { free(raw); return -1; }
            js_arg = owned_js;
        }
        long retry_ms = 0;
        if (retry_s && parse_int(retry_s, &retry_ms)) { free(owned_js); free(raw); return usage_err(c, "bad --retry-ms"); }
        sbuf out = {0}; sb_putc(&out, '[');
        size_t pos = 0; int k = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name");
            int same = nm && !strcmp(nm, name);
            free(nm);
            if (same) continue;
            if (k++) sb_putc(&out, ',');
            sb_add(&out, item.p, item.n);
        }
        if (k) sb_putc(&out, ',');
        sb_puts(&out, "{\"name\":"); sb_jstrz(&out, name);
        sb_puts(&out, ",\"match\":"); sb_jstrz(&out, match);
        sb_puts(&out, ",\"js\":"); sb_jstrz(&out, js_arg);
        if (retry_ms > 0) sb_printf(&out, ",\"retry_ms\":%ld", retry_ms);
        if (keep_open) { sb_puts(&out, ",\"keep_open\":"); sb_jstrz(&out, keep_open); }
        sb_puts(&out, "}]\n");
        int rc = write_file(p, out.p, out.n, 1);
        sb_free(&out); free(owned_js); free(raw);
        if (rc) return -1;
        notify_keeper(c);
        out_s(c, "name", name); out_s(c, "match", match); out_t(c, "inject %s registered (%s)", name, match);
        return 0;
    }
    if (!strcmp(sub, "rm")) {
        if (opt_done(c, &argc, argv) || argc != 1) { free(raw); return usage_err(c, "inject rm NAME"); }
        const char *name = argv[0];
        sbuf out = {0}; sb_putc(&out, '[');
        size_t pos = 0; int k = 0, found = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name");
            int same = nm && !strcmp(nm, name);
            free(nm);
            if (same) { found = 1; continue; }
            if (k++) sb_putc(&out, ',');
            sb_add(&out, item.p, item.n);
        }
        sb_puts(&out, "]\n");
        if (k) write_file(p, out.p, out.n, 1); else unlink(p);
        sb_free(&out); free(raw);
        if (!found) return slim_seterr("no inject named '%s'", name);
        notify_keeper(c);
        out_s(c, "removed", name); out_t(c, "removed inject %s", name);
        return 0;
    }
    if (!strcmp(sub, "run")) {
        if (opt_done(c, &argc, argv) || argc != 1) { free(raw); return usage_err(c, "inject run NAME"); }
        const char *name = argv[0];
        char *match = NULL, *js_code = NULL;
        size_t pos = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name");
            if (nm && !strcmp(nm, name)) { match = json_get_str(item, "match"); js_code = json_get_str(item, "js"); free(nm); break; }
            free(nm);
        }
        free(raw);
        if (!match || !js_code) { free(match); free(js_code); return slim_seterr("no inject named '%s'", name); }
        char *tresp; jv tarr, t;
        if (ctx_targets(c, &tresp, &tarr)) { free(match); free(js_code); return -1; }
        pos = 0; int ran = 0;
        sbuf res = {0}; sb_putc(&res, '[');
        while (json_next(tarr, &pos, NULL, &t)) {
            if (!json_streq_path(t, "type", "page")) continue;
            char *tid = json_get_str(t, "targetId"), *u = json_get_str(t, "url");
            if (tid && u && qa_glob_match(match, u)) {
                char *sid = NULL;
                if (cdp_attach(&c->cdp, tid, 5000, &sid) == 0) {
                    char *er = NULL; jv eo, ev;
                    int erc = ctx_eval_in(c, sid, js_code, &er, &eo);
                    if (ran++) sb_putc(&res, ',');
                    sb_puts(&res, "{\"tab\":"); sb_jstrz(&res, tid);
                    sb_puts(&res, ",\"url\":"); sb_jstrz(&res, u);
                    if (!erc && json_get(eo, "value", &ev)) { sb_puts(&res, ",\"value\":"); sb_add(&res, ev.p, ev.n); }
                    else if (erc) { sb_puts(&res, ",\"error\":"); sb_jstrz(&res, slim_errmsg()); }
                    sb_putc(&res, '}');
                    free(er);
                    cdp_detach(&c->cdp, sid, 2000);
                }
                free(sid);
            }
            free(tid); free(u);
        }
        sb_putc(&res, ']');
        free(tresp); free(match); free(js_code);
        out_s(c, "name", name); out_i(c, "matched", ran); out_raw(c, "results", res.p, res.n);
        out_t(c, "ran inject %s on %d tab%s", name, ran, ran == 1 ? "" : "s");
        sb_free(&res);
        return 0;
    }
    free(raw);
    return usage_err(c, "unknown inject subcommand '%s' (add|list|rm|run)", sub);
}

/* ---- persistent permission grants ---- */
static int cmd_grant(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "grant add NAME --origin O --permission P[,P] | list | rm NAME");
    const char *sub = argv[0]; argc--; argv++;
    char p[PATH_MAX];
    if (qa_file(c, ".grants.json", p, sizeof p)) return -1;
    char *raw = NULL; size_t len = 0; jv arr, item;
    if (read_file(p, &raw, &len, 1u << 20) || json_parse(raw, len, &arr) || arr.t != J_ARR) {
        free(raw); raw = xstrdup("[]"); len = 2; json_parse(raw, len, &arr);
    }
    if (!strcmp(sub, "list")) {
        if (opt_done(c, &argc, argv) || argc) { free(raw); return usage_err(c, "grant list"); }
        out_raw(c, "grants", arr.p, arr.n);
        size_t pos = 0; int n = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name"), *org = json_get_str(item, "origin");
            jv perms; json_get(item, "permissions", &perms);
            out_t(c, "%s%s\t%s\t%.*s", n++ ? "\n" : "", nm ? nm : "", org ? org : "", (int)perms.n, perms.p ? perms.p : "[]");
            free(nm); free(org);
        }
        if (!n) out_t(c, "no grants");
        out_i(c, "count", n); free(raw); return 0;
    }
    if (!strcmp(sub, "add")) {
        const char *origin = opt_val(c, &argc, argv, "--origin");
        const char *perms = opt_val(c, &argc, argv, "--permission");
        if (!perms) perms = opt_val(c, &argc, argv, "--permissions");
        if (opt_done(c, &argc, argv) || argc != 1 || !origin || !perms) {
            free(raw); return usage_err(c, "grant add NAME --origin ORIGIN --permission P[,P]");
        }
        const char *name = argv[0];
        sbuf plist = {0}; sb_putc(&plist, '[');
        char *cp = xstrdup(perms), *sv = NULL; int np = 0;
        for (char *t = strtok_r(cp, ",", &sv); t; t = strtok_r(NULL, ",", &sv)) {
            while (*t == ' ') t++;
            size_t l = strlen(t); while (l && t[l - 1] == ' ') t[--l] = 0;
            if (!l) continue;
            if (np++) sb_putc(&plist, ',');
            sb_jstrz(&plist, t);
        }
        free(cp); sb_putc(&plist, ']');
        if (!np) { sb_free(&plist); free(raw); return usage_err(c, "grant needs at least one permission"); }
        /* Apply live immediately too */
        if (ctx_browser(c) == 0) {
            sbuf q = {0};
            sb_puts(&q, "{\"origin\":"); sb_jstrz(&q, origin);
            sb_puts(&q, ",\"permissions\":"); sb_add(&q, plist.p, plist.n); sb_putc(&q, '}');
            int gr = cdp_call(&c->cdp, NULL, "Browser.grantPermissions", q.p, c->timeout, NULL, NULL);
            sb_free(&q);
            if (gr) { sb_free(&plist); free(raw); return -1; }
        }
        sbuf out = {0}; sb_putc(&out, '[');
        size_t pos = 0; int k = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name");
            int same = nm && !strcmp(nm, name);
            free(nm);
            if (same) continue;
            if (k++) sb_putc(&out, ',');
            sb_add(&out, item.p, item.n);
        }
        if (k) sb_putc(&out, ',');
        sb_puts(&out, "{\"name\":"); sb_jstrz(&out, name);
        sb_puts(&out, ",\"origin\":"); sb_jstrz(&out, origin);
        sb_puts(&out, ",\"permissions\":"); sb_add(&out, plist.p, plist.n);
        sb_puts(&out, "}]\n");
        int rc = write_file(p, out.p, out.n, 1);
        sb_free(&out); sb_free(&plist); free(raw);
        if (rc) return -1;
        notify_keeper(c);
        out_s(c, "name", name); out_s(c, "origin", origin); out_t(c, "granted %s for %s", perms, origin);
        return 0;
    }
    if (!strcmp(sub, "rm")) {
        if (opt_done(c, &argc, argv) || argc != 1) { free(raw); return usage_err(c, "grant rm NAME"); }
        const char *name = argv[0];
        sbuf out = {0}; sb_putc(&out, '[');
        size_t pos = 0; int k = 0, found = 0;
        while (json_next(arr, &pos, NULL, &item)) {
            char *nm = json_get_str(item, "name");
            int same = nm && !strcmp(nm, name);
            free(nm);
            if (same) { found = 1; continue; }
            if (k++) sb_putc(&out, ',');
            sb_add(&out, item.p, item.n);
        }
        sb_puts(&out, "]\n");
        if (k) write_file(p, out.p, out.n, 1); else unlink(p);
        sb_free(&out); free(raw);
        if (!found) return slim_seterr("no grant named '%s'", name);
        if (ctx_browser(c) == 0) cdp_call(&c->cdp, NULL, "Browser.resetPermissions", "{}", c->timeout, NULL, NULL);
        notify_keeper(c);
        out_s(c, "removed", name); out_t(c, "removed grant %s", name);
        return 0;
    }
    free(raw);
    return usage_err(c, "unknown grant subcommand '%s' (add|list|rm)", sub);
}

/* ---- downloads ---- */
static int cmd_downloads(ctx_t *c, int argc, char **argv) {
    int clear = opt_flag(&argc, argv, "--clear");
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "downloads [--clear]");
    char p[PATH_MAX];
    if (qa_file(c, ".downloads.jsonl", p, sizeof p)) return -1;
    if (clear) { unlink(p); out_b(c, "cleared", 1); out_t(c, "downloads cleared"); return 0; }
    char *d = NULL; size_t n = 0;
    if (read_file(p, &d, &n, 2u << 20)) { d = NULL; n = 0; }
    /* Collect lines newest-first */
    const char *lines[256]; size_t lens[256]; int nl = 0;
    for (size_t i = 0; i < n && nl < 256;) {
        char *e = memchr(d + i, '\n', n - i);
        size_t l = e ? (size_t)(e - (d + i)) : n - i;
        if (l) { lines[nl] = d + i; lens[nl] = l; nl++; }
        i += l + 1;
    }
    sb_puts(&c->oj, ",\"downloads\":[");
    int count = 0;
    for (int i = nl - 1; i >= 0; i--) {
        jv doc;
        if (json_parse(lines[i], lens[i], &doc) != 0) continue;
        if (count++) sb_putc(&c->oj, ',');
        sb_add(&c->oj, lines[i], lens[i]);
        char *fn = json_get_str(doc, "file"), *fp = json_get_str(doc, "path");
        long long bytes = (long long)json_get_num(doc, "bytes", 0);
        out_t(c, "%s%s\t%lld bytes\t%s", count > 1 ? "\n" : "", fn ? fn : "", bytes, fp ? fp : "");
        free(fn); free(fp);
    }
    sb_putc(&c->oj, ']');
    out_i(c, "count", count);
    if (!count) out_t(c, "no downloads");
    free(d);
    return 0;
}

/* ---- named contexts ---- */
int qa_context_resolve(ctx_t *c, const char *name, int create, char **out_id) {
    char p[PATH_MAX], *raw = NULL; size_t len = 0; jv doc, v;
    if (qa_file(c, ".contexts.json", p, sizeof p)) return -1;
    if (read_file(p, &raw, &len, 1u << 20) == 0 && json_parse(raw, len, &doc) == 0 && doc.t == J_OBJ) {
        if (json_get(doc, name, &v) && v.t == J_STR) {
            char *cid = json_str(v);
            free(raw);
            /* Verify context still exists in browser */
            char *r; jv res, arr, item; size_t pos = 0; int alive = 0;
            if (ctx_call(c, 0, "Target.getBrowserContexts", NULL, &r, &res) == 0 && json_get(res, "browserContextIds", &arr)) {
                while (json_next(arr, &pos, NULL, &item)) if (json_str_eq(item, cid)) { alive = 1; break; }
                free(r);
            }
            if (alive) { *out_id = cid; return 0; }
            free(cid);
            qa_context_forget(c, name);
        } else free(raw);
    } else free(raw);
    if (!create) return slim_seterr("no named context '%s'", name);
    char *resp; jv res;
    if (ctx_call(c, 0, "Target.createBrowserContext", "{\"disposeOnDetach\":false}", &resp, &res)) return -1;
    char *cid = json_get_str(res, "browserContextId");
    free(resp);
    if (!cid) return slim_seterr("createBrowserContext failed");
    /* Save mapping */
    raw = NULL; len = 0;
    sbuf out = {0}; sb_putc(&out, '{'); int k = 0;
    if (read_file(p, &raw, &len, 1u << 20) == 0 && json_parse(raw, len, &doc) == 0 && doc.t == J_OBJ) {
        size_t pos = 0; jv kk, vv;
        while (json_next(doc, &pos, &kk, &vv)) {
            if (json_str_eq(kk, name)) continue;
            if (k++) sb_putc(&out, ',');
            sb_add(&out, kk.p, kk.n); sb_putc(&out, ':'); sb_add(&out, vv.p, vv.n);
        }
    }
    free(raw);
    if (k) sb_putc(&out, ',');
    sb_jstrz(&out, name); sb_putc(&out, ':'); sb_jstrz(&out, cid); sb_puts(&out, "}\n");
    write_file(p, out.p, out.n, 1);
    sb_free(&out);
    *out_id = cid;
    return 0;
}

int qa_context_forget(ctx_t *c, const char *name_or_id) {
    char p[PATH_MAX], *raw = NULL; size_t len = 0; jv doc;
    if (qa_file(c, ".contexts.json", p, sizeof p) || read_file(p, &raw, &len, 1u << 20)) return 0;
    if (json_parse(raw, len, &doc) != 0 || doc.t != J_OBJ) { free(raw); return 0; }
    sbuf out = {0}; sb_putc(&out, '{');
    size_t pos = 0; jv kk, vv; int k = 0;
    while (json_next(doc, &pos, &kk, &vv)) {
        if (json_str_eq(kk, name_or_id) || json_str_eq(vv, name_or_id)) continue;
        if (k++) sb_putc(&out, ',');
        sb_add(&out, kk.p, kk.n); sb_putc(&out, ':'); sb_add(&out, vv.p, vv.n);
    }
    sb_puts(&out, "}\n");
    if (k) write_file(p, out.p, out.n, 1); else unlink(p);
    sb_free(&out); free(raw);
    return 0;
}

/* ---- virtual tab suspension (<udd>/.slimium-suspended) ---- */
static int susp_path(ctx_t *c, char *out, size_t n) {
    if (c->have_st && c->st.udd && *c->st.udd) {
        return snprintf(out, n, "%s/.slimium-suspended", c->st.udd) < (int)n ? 0 : -1;
    }
    return qa_file(c, ".suspended", out, n);
}

static void clean_tsv(char *dst, size_t cap, const char *src) {
    if (!src) { dst[0] = 0; return; }
    size_t k = 0;
    for (; *src && k + 1 < cap; src++) dst[k++] = (*src == '\n' || *src == '\r' || *src == '\t') ? ' ' : *src;
    dst[k] = 0;
}

int qa_suspend_tab(ctx_t *c, const char *tid, char **out_url) {
    if (ctx_browser(c)) return -1;
    char *tresp; jv arr, t; size_t pos = 0;
    if (ctx_targets(c, &tresp, &arr)) return -1;
    char *url = NULL, *title = NULL, *bctx = NULL;
    int pages = 0, found = 0;
    while (json_next(arr, &pos, NULL, &t)) {
        if (!json_streq_path(t, "type", "page")) continue;
        pages++;
        char *id = json_get_str(t, "targetId");
        if (id && !strcmp(id, tid)) {
            found = 1;
            url = json_get_str(t, "url");
            title = json_get_str(t, "title");
            bctx = json_get_str(t, "browserContextId");
        }
        free(id);
    }
    free(tresp);
    if (!found) { free(url); free(title); free(bctx); return slim_seterr("no open tab '%s'", tid); }
    if (pages <= 1) { free(url); free(title); free(bctx); return slim_seterr("cannot suspend the browser's last open tab"); }
    if (!url || (!strncmp(url, "about:", 6) && strcmp(url, "about:blank") == 0)) {
        free(url); free(title); free(bctx); return slim_seterr("tab %s is already blank", tid);
    }
    long sx = 0, sy = 0;
    char *sid = NULL;
    if (cdp_attach(&c->cdp, tid, 3000, &sid) == 0) {
        char *sr = NULL; jv so;
        if (ctx_eval_in(c, sid, "[Math.round(scrollX||0),Math.round(scrollY||0)]", &sr, &so) == 0) {
            sx = (long)json_get_num(so, "value.0", 0);
            sy = (long)json_get_num(so, "value.1", 0);
            free(sr);
        }
        cdp_detach(&c->cdp, sid, 2000);
        free(sid);
    }
    if (c->tid && !strcmp(c->tid, tid)) ctx_reset_page(c);
    sbuf cp = {0}; sb_puts(&cp, "{\"targetId\":"); sb_jstrz(&cp, tid); sb_putc(&cp, '}');
    int rc = cdp_call(&c->cdp, NULL, "Target.closeTarget", cp.p, c->timeout, NULL, NULL);
    sb_free(&cp);
    if (rc) { free(url); free(title); free(bctx); return -1; }
    char sp[PATH_MAX];
    if (susp_path(c, sp, sizeof sp) == 0) {
        char uclean[1024], tclean[256];
        clean_tsv(uclean, sizeof uclean, url);
        clean_tsv(tclean, sizeof tclean, title);
        sbuf line = {0};
        sb_printf(&line, "%s %s %ld %ld %s\t%s\n", tid, (bctx && *bctx) ? bctx : "-", sx, sy, uclean, tclean);
        int fd = open(sp, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        if (fd >= 0) { ssize_t w = write(fd, line.p, line.n); (void)w; close(fd); }
        sb_free(&line);
    }
    if (out_url) *out_url = url; else free(url);
    free(title); free(bctx);
    return 0;
}

int qa_wake_if_suspended(ctx_t *c, const char *id_or_prefix, char **out_real_tid) {
    char sp[PATH_MAX], *raw = NULL; size_t len = 0;
    if (susp_path(c, sp, sizeof sp) || read_file(sp, &raw, &len, 2u << 20)) return 0; /* not suspended */
    size_t pl = strlen(id_or_prefix);
    sbuf keep = {0};
    char matched_ctx[128] = "", matched_url[1024] = "";
    long sx = 0, sy = 0;
    int hit = 0;
    for (char *l = raw; l && *l;) {
        char *nl = strchr(l, '\n');
        size_t ll = nl ? (size_t)(nl - l) : strlen(l);
        char vid[64] = "", bctx[128] = "", rest[1400] = "";
        long x = 0, y = 0;
        if (ll > 0 && sscanf(l, "%63s %127s %ld %ld %1399[^\n]", vid, bctx, &x, &y, rest) >= 5 &&
            !hit && pl >= 1 && !strncasecmp(vid, id_or_prefix, pl)) {
            hit = 1;
            snprintf(matched_ctx, sizeof matched_ctx, "%s", bctx);
            char *tb = strchr(rest, '\t');
            if (tb) *tb = 0;
            snprintf(matched_url, sizeof matched_url, "%.1023s", rest);
            sx = x; sy = y;
        } else if (ll > 0) {
            sb_add(&keep, l, ll); sb_putc(&keep, '\n');
        }
        l = nl ? nl + 1 : NULL;
    }
    free(raw);
    if (!hit) { sb_free(&keep); return 0; }
    if (ctx_browser(c)) { sb_free(&keep); return -1; }
    sbuf p = {0};
    sb_puts(&p, "{\"url\":"); sb_jstrz(&p, matched_url);
    if (strcmp(matched_ctx, "-")) { sb_puts(&p, ",\"browserContextId\":"); sb_jstrz(&p, matched_ctx); }
    sb_putc(&p, '}');
    char *resp; jv res;
    int rc = cdp_call(&c->cdp, NULL, "Target.createTarget", p.p, c->timeout, &resp, &res);
    sb_free(&p);
    if (rc) { sb_free(&keep); return -1; }
    char *ntid = json_get_str(res, "targetId");
    free(resp);
    if (!ntid) { sb_free(&keep); return slim_seterr("wake failed: no targetId"); }
    if (keep.n) write_file(sp, keep.p, keep.n, 1); else unlink(sp);
    sb_free(&keep);
    /* Wait briefly for page load and restore scroll */
    char *sid = NULL;
    if (cdp_attach(&c->cdp, ntid, c->timeout, &sid) == 0) {
        cdp_call(&c->cdp, sid, "Page.enable", NULL, 5000, NULL, NULL);
        long long dl = now_ms() + (c->timeout < 10000 ? c->timeout : 10000);
        for (; now_ms() < dl; sleep_ms(50)) {
            char *rr = NULL; jv ro, rv;
            if (ctx_eval_in(c, sid, "document.readyState==='complete'", &rr, &ro) == 0) {
                int done = json_get(ro, "value", &rv) && json_bool(rv);
                free(rr);
                if (done) break;
            }
        }
        if (sx || sy) {
            char js[96]; jv tmp;
            snprintf(js, sizeof js, "window.scrollTo(%ld,%ld)", sx, sy);
            ctx_eval_in(c, sid, js, NULL, &tmp);
        }
        cdp_detach(&c->cdp, sid, 2000);
        free(sid);
    }
    *out_real_tid = ntid;
    return 1;
}

int qa_suspended_list(ctx_t *c, sbuf *json_out, sbuf *text_out, int *count) {
    *count = 0;
    char sp[PATH_MAX], *raw = NULL; size_t len = 0;
    if (susp_path(c, sp, sizeof sp) || read_file(sp, &raw, &len, 2u << 20)) return 0;
    for (char *l = raw; l && *l;) {
        char *nl = strchr(l, '\n');
        size_t ll = nl ? (size_t)(nl - l) : strlen(l);
        char vid[64] = "", bctx[128] = "", rest[1400] = "";
        long x = 0, y = 0;
        if (ll > 0 && sscanf(l, "%63s %127s %ld %ld %1399[^\n]", vid, bctx, &x, &y, rest) >= 5) {
            char *tb = strchr(rest, '\t'), *title = "";
            if (tb) { *tb = 0; title = tb + 1; }
            if (json_out) {
                if (json_out->n > 1) sb_putc(json_out, ',');
                sb_puts(json_out, "{\"id\":"); sb_jstrz(json_out, vid);
                sb_puts(json_out, ",\"url\":"); sb_jstrz(json_out, rest);
                sb_puts(json_out, ",\"title\":"); sb_jstrz(json_out, title);
                sb_puts(json_out, ",\"current\":false,\"suspended\":true}");
            }
            if (text_out) sb_printf(text_out, "%s  %s\t[suspended]\t%s\t%s", text_out->n ? "\n" : "", vid, rest, title);
            (*count)++;
        }
        l = nl ? nl + 1 : NULL;
    }
    free(raw);
    return 0;
}

static int cmd_suspend(ctx_t *c, int argc, char **argv) {
    int all_idle = opt_flag(&argc, argv, "--all-idle");
    const char *keeps = opt_val(c, &argc, argv, "--keep");
    if (opt_done(c, &argc, argv)) return -1;
    if (ctx_browser(c)) return -1;
    if (all_idle) {
        long keep = 1;
        if (keeps && (parse_int(keeps, &keep) || keep < 1 || keep > 100)) return usage_err(c, "bad --keep");
        char *tresp; jv arr, t; size_t pos = 0;
        if (ctx_targets(c, &tresp, &arr)) return -1;
        const char *cur = c->tid ? c->tid : (c->have_st ? c->st.target : NULL);
        char *ids[128]; int n = 0;
        while (json_next(arr, &pos, NULL, &t) && n < 128) {
            if (!json_streq_path(t, "type", "page")) continue;
            char *id = json_get_str(t, "targetId"), *u = json_get_str(t, "url");
            if (id && u && (!cur || strcmp(id, cur)) && strcmp(u, "about:blank")) ids[n++] = id;
            else free(id);
            free(u);
        }
        free(tresp);
        int suspended = 0;
        int skip_tail = (int)keep - 1;
        if (skip_tail < 0) skip_tail = 0;
        for (int i = 0; i < n - skip_tail; i++) {
            if (qa_suspend_tab(c, ids[i], NULL) == 0) suspended++;
            free(ids[i]);
        }
        for (int i = (n - skip_tail > 0 ? n - skip_tail : 0); i < n; i++) free(ids[i]);
        if (suspended > 0) {
            /* Run GC + critical pressure so Chromium releases freed Blink/V8/GPU RAM immediately */
            cdp_call(&c->cdp, NULL, "Memory.simulatePressureNotification", "{\"level\":\"critical\"}", 5000, NULL, NULL);
            if (ctx_page(c) == 0) {
                cdp_call(&c->cdp, c->sid, "HeapProfiler.collectGarbage", NULL, 5000, NULL, NULL);
                sleep_ms(200);
                cdp_call(&c->cdp, c->sid, "HeapProfiler.collectGarbage", NULL, 5000, NULL, NULL);
            }
        }
        out_i(c, "suspended", suspended);
        out_t(c, "suspended %d tab%s", suspended, suspended == 1 ? "" : "s");
        return 0;
    }
    char *tid = NULL;
    if (argc == 1) { if (ctx_resolve_target(c, argv[0], &tid)) return -1; }
    else if (argc == 0) { if (ctx_page(c)) return -1; tid = xstrdup(c->tid); }
    else return usage_err(c, "suspend [ID | --all-idle [--keep N]]");
    char *url = NULL;
    int rc = qa_suspend_tab(c, tid, &url);
    if (!rc) {
        cdp_call(&c->cdp, NULL, "Memory.simulatePressureNotification", "{\"level\":\"critical\"}", 5000, NULL, NULL);
        out_s(c, "id", tid); out_s(c, "url", url); out_b(c, "suspended", 1);
        out_t(c, "suspended %s (%s)", tid, url ? url : "");
    }
    free(url); free(tid);
    return rc;
}

static int cmd_wake(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "wake ID");
    char *ntid = NULL;
    int r = qa_wake_if_suspended(c, argv[0], &ntid);
    if (r < 0) return -1;
    if (r == 0) {
        /* Maybe it is a live or hibernated tab: attach to trigger hibernation restore */
        c->tab = argv[0];
        ctx_reset_page(c);
        if (ctx_page(c)) return -1;
        out_s(c, "id", c->tid); out_b(c, "woken", 1); out_t(c, "woke %s", c->tid);
        return 0;
    }
    ctx_set_target(c, ntid);
    out_s(c, "id", ntid); out_b(c, "woken", 1); out_t(c, "woke %s", ntid);
    free(ntid);
    return 0;
}

/* ---- diagnostics & targets ---- */
static int cmd_diagnostics(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "diagnostics");
    int pid, port;
    if (c->port) { port = c->port; pid = find_browser_pid(port); }
    else {
        if (ctx_state(c)) return -1;
        port = c->st.port; pid = c->st.pid;
        if (c->st.attached || !pid) pid = find_browser_pid(port);
    }
    char *url = NULL, *product = NULL;
    if (cdp_browser_url(port, 3000, &url, &product)) return slim_seterr("no browser reachable on port %d", port);
    free(url);
    slim_mem m; memset(&m, 0, sizeof m);
    int hm = pid > 0 && slim_mem_tree(pid, &m) == 0;
    pid_t gp = pid > 0 ? slim_gov_find(pid) : 0;
    int kp = !c->port ? hold_owner(c->session, NULL) : 0;
    char exe[PATH_MAX] = "", cg[512] = "";
    if (pid > 0) {
        char p[64]; ssize_t l;
        snprintf(p, sizeof p, "/proc/%d/exe", pid);
        l = readlink(p, exe, sizeof exe - 1); if (l > 0) exe[l] = 0;
        snprintf(p, sizeof p, "/proc/%d/cgroup", pid);
        char *d = NULL; size_t n = 0;
        if (read_file(p, &d, &n, 2048) == 0) {
            char *s = strstr(d, "0::");
            if (s) { s += 3; size_t cl = strcspn(s, "\n"); if (cl >= sizeof cg) cl = sizeof cg - 1; memcpy(cg, s, cl); cg[cl] = 0; }
            free(d);
        }
    }
    int is_hs = strstr(exe, "headless-shell") != NULL || strstr(exe, "headless_shell") != NULL;
    out_s(c, "version", SLIM_VERSION);
    out_s(c, "engine", is_hs ? "slimium-headless-shell" : "slimium-chromium");
    out_s(c, "executable", exe);
    out_s(c, "product", product ? product : "");
    out_b(c, "headless", c->have_st ? c->st.headless : 1);
    out_b(c, "headless_shell", is_hs);
    out_i(c, "pid", pid); out_i(c, "port", port);
    out_i(c, "governor", gp); out_i(c, "keeper", kp);
    out_s(c, "cgroup", cg);
    if (hm) {
        out_i(c, "procs", m.procs); out_i(c, "iso_kb", m.iso_kb); out_i(c, "pss_kb", m.pss_kb);
        out_i(c, "rss_kb", m.rss_kb); out_i(c, "anon_kb", m.anon_kb); out_i(c, "shmem_kb", m.shmem_kb);
        out_i(c, "file_union_kb", m.file_union_kb);
    }
    out_t(c, "slimium %s | engine=%s | product=%s | pid=%d port=%d gov=%d keeper=%d",
          SLIM_VERSION, is_hs ? "headless-shell" : "chromium", product ? product : "?", pid, port, (int)gp, kp);
    if (hm) out_t(c, "\nmem: iso=%.1fMB pss=%.1fMB anon=%.1fMB shm=%.1fMB fileU=%.1fMB procs=%d",
                  m.iso_kb / 1024.0, m.pss_kb / 1024.0, m.anon_kb / 1024.0, m.shmem_kb / 1024.0, m.file_union_kb / 1024.0, m.procs);
    free(product);
    return 0;
}

static int cmd_targets(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "targets");
    char *resp; jv arr, t; size_t pos = 0;
    if (ctx_targets(c, &resp, &arr)) return -1;
    out_raw(c, "targets", arr.p, arr.n);
    int n = 0;
    while (json_next(arr, &pos, NULL, &t)) {
        char *id = json_get_str(t, "targetId"), *ty = json_get_str(t, "type"), *u = json_get_str(t, "url");
        out_t(c, "%s%-14s %s\t%s", n++ ? "\n" : "", ty ? ty : "?", id ? id : "", u ? u : "");
        free(id); free(ty); free(u);
    }
    out_i(c, "count", n);
    free(resp);
    return 0;
}

/* ---- handoff / challenge detection ---- */
static const char CHALLENGE_JS[] =
"(function(){var t=(document.title||'').toLowerCase(),u=location.href,h=document.body?document.body.innerText.slice(0,1500).toLowerCase():'';"
"var kind='';"
"if(document.querySelector('iframe[src*=\"challenges.cloudflare.com\"],#cf-challenge-running,.cf-turnstile')||t.indexOf('just a moment')>=0||h.indexOf('verifying you are human')>=0)kind='cloudflare';"
"else if(document.querySelector('iframe[src*=\"hcaptcha.com\"],.h-captcha'))kind='hcaptcha';"
"else if(document.querySelector('iframe[src*=\"recaptcha\"],.g-recaptcha'))kind='recaptcha';"
"else if(h.indexOf('unusual traffic')>=0||t.indexOf('attention required')>=0)kind='challenge';"
"return {needed:!!kind,kind:kind,url:u,title:document.title||''}})()";

static int cmd_handoff(ctx_t *c, int argc, char **argv) {
    const char *tos = opt_val(c, &argc, argv, "--timeout-s");
    if (opt_done(c, &argc, argv)) return -1;
    int do_wait = 0, do_release = 0;
    if (argc == 1 && !strcmp(argv[0], "wait")) do_wait = 1;
    else if (argc == 1 && !strcmp(argv[0], "release")) do_release = 1;
    else if (argc != 0) return usage_err(c, "handoff [wait [--timeout-s S] | release]");
    if (ctx_page(c)) return -1;
    if (do_release) {
        out_b(c, "released", 1); out_b(c, "needed", 0); out_t(c, "handoff released");
        return 0;
    }
    long long dl = now_ms() + (tos ? (long long)(atof(tos) * 1000.0) : (c->timeout_set ? c->timeout : 60000));
    for (;;) {
        char *r; jv o, val, nv;
        if (ctx_eval(c, CHALLENGE_JS, &r, &o)) return -1;
        int needed = json_get(o, "value", &val) && json_get(val, "needed", &nv) && json_bool(nv);
        char *kind = json_get_str(val, "kind"), *url = json_get_str(val, "url");
        if (!do_wait || !needed || now_ms() >= dl) {
            out_b(c, "needed", needed); out_s(c, "kind", kind ? kind : ""); out_s(c, "url", url ? url : "");
            out_t(c, needed ? "human needed (%s): %s" : "clear: %s", needed ? (kind ? kind : "challenge") : (url ? url : ""), needed ? (url ? url : "") : "");
            free(kind); free(url); free(r);
            return (do_wait && needed) ? slim_seterr("handoff wait timed out; challenge still active") : 0;
        }
        free(kind); free(url); free(r);
        sleep_ms(500);
    }
}

/* ---- session save / load / list / rm ---- */
static int sess_store_dir(char *buf, size_t n) {
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    if (x && *x == '/') snprintf(buf, n, "%s/slimium/saved-sessions", x);
    else if (h && *h == '/') snprintf(buf, n, "%s/.local/share/slimium/saved-sessions", h);
    else snprintf(buf, n, "/tmp/slimium-%u-sessions", (unsigned)getuid());
    return mkdir_p(buf, 0700);
}

static int valid_sname(const char *s) {
    if (!s || !*s || strlen(s) > 64) return 0;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && *s != '-' && *s != '_') return 0;
    return 1;
}

static int cmd_session(ctx_t *c, int argc, char **argv) {
    const char *ctx_name = opt_val(c, &argc, argv, "--context");
    if (opt_done(c, &argc, argv) || argc < 1) return usage_err(c, "session save NAME [--context C] | load NAME [--context C] | list | rm NAME");
    char dir[PATH_MAX], fp[PATH_MAX];
    if (sess_store_dir(dir, sizeof dir)) return -1;
    const char *sub = argv[0];
    if (!strcmp(sub, "list")) {
        DIR *d = opendir(dir);
        if (!d) return slim_seterr("cannot open %s", dir);
        struct dirent *de; int n = 0;
        sb_puts(&c->oj, ",\"sessions\":[");
        while ((de = readdir(d))) {
            size_t l = strlen(de->d_name);
            if (l < 6 || strcmp(de->d_name + l - 5, ".json")) continue;
            char nm[80]; memcpy(nm, de->d_name, l - 5); nm[l - 5] = 0;
            if (n++) sb_putc(&c->oj, ',');
            sb_jstrz(&c->oj, nm);
            out_t(c, "%s%s", n > 1 ? "\n" : "", nm);
        }
        closedir(d);
        sb_putc(&c->oj, ']'); out_i(c, "count", n);
        if (!n) out_t(c, "no saved sessions");
        return 0;
    }
    if (argc != 2 || !valid_sname(argv[1])) return usage_err(c, "bad session name (use letters, digits, - and _)");
    if (snprintf(fp, sizeof fp, "%.3900s/%.64s.json", dir, argv[1]) >= (int)sizeof fp) return slim_seterr("path too long");
    if (!strcmp(sub, "rm")) {
        if (unlink(fp)) return slim_seterr("saved session '%s' not found", argv[1]);
        out_s(c, "removed", argv[1]); out_t(c, "removed saved session %s", argv[1]);
        return 0;
    }
    char *bctx = NULL;
    if (ctx_name && qa_context_resolve(c, ctx_name, !strcmp(sub, "load"), &bctx)) return -1;
    if (!strcmp(sub, "save")) {
        sbuf params = {0};
        if (bctx) { sb_puts(&params, "{\"browserContextId\":"); sb_jstrz(&params, bctx); sb_putc(&params, '}'); }
        char *cresp; jv cres, cookies;
        int rc = ctx_call(c, 0, "Storage.getCookies", bctx ? params.p : NULL, &cresp, &cres);
        sb_free(&params); free(bctx);
        if (rc || !json_get(cres, "cookies", &cookies)) { free(cresp); return slim_seterr("session save: getCookies failed"); }
        char *url = NULL, *ls = NULL;
        if (ctx_page(c) == 0) {
            char *er; jv eo;
            if (ctx_eval(c, "JSON.stringify({url:location.href,ls:Object.assign({},localStorage)})", &er, &eo) == 0) {
                char *s = json_get_str(eo, "value"); jv d, lsv;
                if (s && json_parse(s, strlen(s), &d) == 0) {
                    url = json_get_str(d, "url");
                    if (json_get(d, "ls", &lsv)) ls = xstrndup(lsv.p, lsv.n);
                }
                free(s); free(er);
            }
        }
        sbuf out = {0};
        sb_printf(&out, "{\"name\":"); sb_jstrz(&out, argv[1]);
        sb_printf(&out, ",\"saved_at\":%lld,\"url\":", (long long)time(NULL)); sb_jstrz(&out, url ? url : "");
        sb_puts(&out, ",\"cookies\":"); sb_add(&out, cookies.p, cookies.n);
        sb_puts(&out, ",\"localStorage\":"); sb_puts(&out, ls ? ls : "{}");
        sb_puts(&out, "}\n");
        rc = write_file(fp, out.p, out.n, 1);
        if (!rc) chmod(fp, 0600);
        out_s(c, "name", argv[1]); out_i(c, "cookies", (long long)json_len(cookies)); out_s(c, "file", fp);
        out_t(c, "saved session %s (%zu cookies)", argv[1], json_len(cookies));
        sb_free(&out); free(url); free(ls); free(cresp);
        return rc;
    }
    if (!strcmp(sub, "load")) {
        char *raw = NULL; size_t len = 0; jv doc, cookies, ls;
        if (read_file(fp, &raw, &len, 8u << 20) || json_parse(raw, len, &doc) || !json_get(doc, "cookies", &cookies)) {
            free(raw); free(bctx); return slim_seterr("saved session '%s' not found or corrupt", argv[1]);
        }
        sbuf p = {0};
        sb_puts(&p, "{\"cookies\":"); sb_add(&p, cookies.p, cookies.n);
        if (bctx) { sb_puts(&p, ",\"browserContextId\":"); sb_jstrz(&p, bctx); }
        sb_putc(&p, '}');
        int rc = ctx_call(c, 0, "Storage.setCookies", p.p, NULL, NULL);
        sb_free(&p);
        char *url = json_get_str(doc, "url");
        if (!rc && json_get(doc, "localStorage", &ls) && ls.t == J_OBJ && json_len(ls) > 0 && ctx_page(c) == 0) {
            sbuf js = {0};
            sb_puts(&js, "(function(d){try{Object.keys(d).forEach(function(k){localStorage.setItem(k,d[k])})}catch(e){}})(");
            sb_add(&js, ls.p, ls.n); sb_putc(&js, ')');
            jv tmp; ctx_eval(c, js.p, NULL, &tmp); sb_free(&js);
        }
        out_s(c, "name", argv[1]); out_i(c, "cookies", (long long)json_len(cookies));
        if (url && *url) out_s(c, "url", url);
        out_t(c, "loaded session %s (%zu cookies)", argv[1], json_len(cookies));
        free(url); free(raw); free(bctx);
        return rc;
    }
    free(bctx);
    return usage_err(c, "unknown session subcommand '%s' (save|load|list|rm)", sub);
}

/* ---- SEO audit ---- */
static const char SEO_JS[] =
"(function(kws){"
"var m=function(n){var e=document.querySelector('meta[name=\"'+n+'\"],meta[property=\"'+n+'\"]');return e?e.getAttribute('content')||'':''};"
"var can=document.querySelector('link[rel=\"canonical\"]');"
"var hs={};['h1','h2','h3'].forEach(function(t){hs[t]=Array.prototype.map.call(document.querySelectorAll(t),function(e){return e.innerText.trim().slice(0,120)}).slice(0,20)});"
"var imgs=document.querySelectorAll('img'),noalt=0;for(var i=0;i<imgs.length;i++)if(!imgs[i].getAttribute('alt'))noalt++;"
"var as=document.querySelectorAll('a[href]'),il=0,el=0;for(var i=0;i<as.length;i++){try{var u=new URL(as[i].href,location.href);if(u.origin===location.origin)il++;else el++}catch(x){}}"
"var ld=Array.prototype.map.call(document.querySelectorAll('script[type=\"application/ld+json\"]'),function(e){try{var j=JSON.parse(e.textContent);return j['@type']||'json-ld'}catch(x){return 'invalid'}});"
"var txt=(document.body?document.body.innerText:'').replace(/\\s+/g,' ').trim(),words=txt?txt.split(' ').length:0;"
"var kc={};if(kws)kws.split(',').forEach(function(k){k=k.trim();if(!k)return;var re=new RegExp(k.replace(/[.*+?^${}()|[\\]\\\\]/g,'\\\\$&'),'gi');kc[k]=(txt.match(re)||[]).length});"
"return {url:location.href,title:document.title||'',title_len:(document.title||'').length,"
"description:m('description'),desc_len:m('description').length,canonical:can?can.href:'',robots:m('robots'),"
"og_title:m('og:title'),og_image:m('og:image'),lang:document.documentElement.lang||'',"
"words:words,headings:hs,h1_count:hs.h1.length,images:imgs.length,images_missing_alt:noalt,"
"links_internal:il,links_external:el,json_ld:ld,keywords:kc}})";

/* robots.txt of the current page's origin (or URL's), fetched by the page itself. */
static int seo_robots(ctx_t *c, const char *url) {
    if (url) {
        char *nav_av[3] = {"nav", (char *)url, NULL};
        if (cli_invoke(c, 2, nav_av)) return -1;
        sb_reset(&c->oj); sb_reset(&c->ot);
    }
    const char *js =
        "fetch(location.origin+'/robots.txt',{credentials:'omit'}).then(async r=>{var t=r.ok?await r.text():'';"
        "var lines=t.split(/\\r?\\n/),groups=[],cur=null,sitemaps=[];"
        "lines.forEach(function(l){l=l.replace(/#.*/,'').trim();if(!l)return;var i=l.indexOf(':');if(i<0)return;"
        "var k=l.slice(0,i).trim().toLowerCase(),v=l.slice(i+1).trim();"
        "if(k==='user-agent'){if(!cur||cur.rules.length){cur={agents:[],rules:[]};groups.push(cur)}cur.agents.push(v)}"
        "else if(k==='sitemap')sitemaps.push(v);"
        "else if((k==='allow'||k==='disallow')&&cur)cur.rules.push({type:k,path:v})});"
        "var star=groups.find(function(g){return g.agents.indexOf('*')>=0});"
        "function allowed(path){if(!star)return true;var best=null;star.rules.forEach(function(r){if(r.path&&path.indexOf(r.path)===0&&(!best||r.path.length>best.path.length))best=r});return !best||best.type==='allow'}"
        "return {url:location.origin+'/robots.txt',status:r.status,found:r.ok,groups:groups,sitemaps:sitemaps,"
        "current_path_allowed:allowed(location.pathname),bytes:t.length}})";
    char *resp; jv obj, val;
    if (ctx_eval(c, js, &resp, &obj) || !json_get(obj, "value", &val)) { free(resp); return slim_seterr("robots: fetch failed"); }
    out_raw(c, "robots", val.p, val.n);
    char *u = json_get_str(val, "url");
    jv f, a, sm, g;
    int found = json_get(val, "found", &f) && json_bool(f), allow = json_get(val, "current_path_allowed", &a) && json_bool(a);
    out_t(c, "%s: %s, %zu groups, %zu sitemaps, this path %s", u ? u : "robots.txt", found ? "found" : "missing",
          json_get(val, "groups", &g) ? json_len(g) : 0, json_get(val, "sitemaps", &sm) ? json_len(sm) : 0,
          allow ? "allowed" : "DISALLOWED for *");
    free(u); free(resp);
    return 0;
}

/* Breadth-first same-origin crawl in a tab of its own (closed afterwards), one audit per page,
 * honouring robots.txt Disallow for '*' and a polite delay. */
static int seo_crawl(ctx_t *c, const char *start, int max_pages, int delay_ms, const char *kws) {
    if (ctx_browser(c)) return -1;
    char *resp; jv res;
    if (cdp_call(&c->cdp, NULL, "Target.createTarget", "{\"url\":\"about:blank\",\"background\":true}", c->timeout, &resp, &res)) return -1;
    char *tid = json_get_str(res, "targetId"); free(resp);
    if (!tid) return slim_seterr("crawl: could not open a tab");
    const char *saved_tab = c->tab;
    ctx_reset_page(c);
    c->tab = tid;
    char **queue = xmalloc(sizeof *queue * 2048); int qn = 0, qi = 0;
    queue[qn++] = xstrdup(start);
    sbuf pages = {0}; sb_putc(&pages, '[');
    int done = 0, issues_title = 0, issues_desc = 0, issues_h1 = 0, issues_alt = 0, errors = 0;
    char *disallow = NULL;   /* JSON array of Disallow paths for '*' */
    while (qi < qn && done < max_pages) {
        char *url = queue[qi++];
        char *nav_av[3] = {"nav", url, NULL};
        if (cli_invoke(c, 2, nav_av)) { errors++; continue; }
        sb_reset(&c->oj); sb_reset(&c->ot);
        if (!disallow) {
            char *r2; jv o2, v2;
            const char *rj = "fetch(location.origin+'/robots.txt').then(r=>r.ok?r.text():'').then(t=>{var on=false,d=[];"
                "t.split(/\\r?\\n/).forEach(function(l){l=l.replace(/#.*/,'').trim();var i=l.indexOf(':');if(i<0)return;"
                "var k=l.slice(0,i).trim().toLowerCase(),v=l.slice(i+1).trim();if(k==='user-agent')on=(v==='*');"
                "else if(on&&k==='disallow'&&v)d.push(v)});return JSON.stringify(d)})";
            disallow = (ctx_eval(c, rj, &r2, &o2) == 0 && json_get(o2, "value", &v2)) ? json_str(v2) : xstrdup("[]");
            if (r2) free(r2);
        }
        sbuf js = {0};
        sb_puts(&js, "(function(){var a=("); sb_puts(&js, SEO_JS); sb_puts(&js, ")(");
        sb_jstrz(&js, kws ? kws : "");
        sb_puts(&js, ");var dis="); sb_puts(&js, disallow);
        sb_puts(&js, ";var seen={},links=[];document.querySelectorAll('a[href]').forEach(function(e){try{var u=new URL(e.href,location.href);"
                     "u.hash='';if(u.origin!==location.origin)return;if(dis.some(function(p){return u.pathname.indexOf(p)===0}))return;"
                     "var s=u.href;if(!seen[s]){seen[s]=1;links.push(s)}}catch(x){}});a.links=links.slice(0,200);return a})()");
        char *r; jv o, v, l;
        if (ctx_eval(c, js.p, &r, &o) || !json_get(o, "value", &v)) { sb_free(&js); free(r); errors++; continue; }
        sb_free(&js);
        done++;
        if (json_get_num(v, "title_len", 0) < 10 || json_get_num(v, "title_len", 0) > 65) issues_title++;
        if (json_get_num(v, "desc_len", 0) < 50 || json_get_num(v, "desc_len", 0) > 160) issues_desc++;
        if (json_get_num(v, "h1_count", 0) != 1) issues_h1++;
        if (json_get_num(v, "images_missing_alt", 0) > 0) issues_alt++;
        if (done > 1) sb_putc(&pages, ',');
        sb_puts(&pages, "{\"url\":"); { char *pu = json_get_str(v, "url"); sb_jstrz(&pages, pu); free(pu); }
        sb_printf(&pages, ",\"title_len\":%.0f,\"desc_len\":%.0f,\"h1\":%.0f,\"words\":%.0f,\"missing_alt\":%.0f,\"links\":%zu}",
                  json_get_num(v, "title_len", 0), json_get_num(v, "desc_len", 0), json_get_num(v, "h1_count", 0),
                  json_get_num(v, "words", 0), json_get_num(v, "images_missing_alt", 0),
                  json_get(v, "links", &l) ? json_len(l) : 0);
        size_t pos = 0; jv lk;
        if (json_get(v, "links", &l))
            while (json_next(l, &pos, NULL, &lk) && qn < 2048) {
                char *s2 = json_str(lk); int dup = 0;
                for (int i = 0; i < qn && !dup; i++) dup = !strcmp(queue[i], s2);
                if (dup) free(s2); else queue[qn++] = s2;
            }
        free(r);
        if (delay_ms > 0 && qi < qn && done < max_pages) sleep_ms(delay_ms);
    }
    sb_putc(&pages, ']');
    /* close our tab and restore the caller's */
    ctx_reset_page(c);
    { char q[128]; snprintf(q, sizeof q, "{\"targetId\":\"%s\"}", tid); cdp_call(&c->cdp, NULL, "Target.closeTarget", q, 5000, NULL, NULL); }
    c->tab = saved_tab;
    for (int i = 0; i < qn; i++) free(queue[i]);
    free(queue); free(tid); free(disallow);
    out_i(c, "pages", done); out_i(c, "errors", errors); out_i(c, "discovered", qn);
    sb_printf(&c->oj, ",\"issues\":{\"title_length\":%d,\"description_length\":%d,\"h1_not_one\":%d,\"images_missing_alt\":%d}",
              issues_title, issues_desc, issues_h1, issues_alt);
    out_raw(c, "results", pages.p, pages.n);
    out_t(c, "crawled %d pages (%d discovered, %d errors; robots.txt Disallow for * honoured)\n"
             "issues: title length %d, description length %d, h1 != 1: %d, images without alt: %d",
          done, qn, errors, issues_title, issues_desc, issues_h1, issues_alt);
    sb_free(&pages);
    return 0;
}

static int cmd_seo(ctx_t *c, int argc, char **argv) {
    const char *kws = opt_val(c, &argc, argv, "--keywords");
    const char *maxs = opt_val(c, &argc, argv, "--max-pages");
    const char *dels = opt_val(c, &argc, argv, "--delay-ms");
    int md = opt_flag(&argc, argv, "--md");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc >= 1 && !strcmp(argv[0], "robots")) {
        if (argc > 2) return usage_err(c, "seo robots [URL]");
        return seo_robots(c, argc == 2 ? argv[1] : NULL);
    }
    if (argc >= 1 && !strcmp(argv[0], "crawl")) {
        if (argc != 2) return usage_err(c, "seo crawl URL [--max-pages N] [--delay-ms MS] [--keywords a,b]");
        long mp = 20, dl = 500;
        if (maxs && (parse_int(maxs, &mp) || mp < 1 || mp > 500)) return usage_err(c, "--max-pages must be 1..500");
        if (dels && (parse_int(dels, &dl) || dl < 0 || dl > 60000)) return usage_err(c, "bad --delay-ms");
        return seo_crawl(c, argv[1], (int)mp, (int)dl, kws);
    }
    if (argc < 1 || strcmp(argv[0], "audit"))
        return usage_err(c, "seo audit [URL] [--keywords a,b] [--md] | seo robots [URL] | seo crawl URL [--max-pages N] [--delay-ms MS]");
    if (argc == 2) {
        char *nav_av[3] = {"nav", argv[1], NULL};
        if (cli_invoke(c, 2, nav_av)) return -1;
        sb_reset(&c->oj); sb_reset(&c->ot);
    } else if (argc != 1) return usage_err(c, "seo audit [URL] [--keywords a,b] [--md]");
    sbuf js = {0};
    sb_puts(&js, SEO_JS); sb_putc(&js, '('); sb_jstrz(&js, kws ? kws : ""); sb_putc(&js, ')');
    char *resp; jv obj, val;
    int rc = ctx_eval(c, js.p, &resp, &obj);
    sb_free(&js);
    if (rc || !json_get(obj, "value", &val)) { free(resp); return slim_seterr("seo audit failed"); }
    out_raw(c, "audit", val.p, val.n);
    char *title = json_get_str(val, "title"), *desc = json_get_str(val, "description"), *can = json_get_str(val, "canonical");
    long long words = (long long)json_get_num(val, "words", 0), h1c = (long long)json_get_num(val, "h1_count", 0);
    long long imgs = (long long)json_get_num(val, "images", 0), noalt = (long long)json_get_num(val, "images_missing_alt", 0);
    if (md) {
        out_t(c, "# SEO Audit\n- **Title** (%zu): %s\n- **Description** (%zu): %s\n- **Canonical**: %s\n- **H1 count**: %lld | **Words**: %lld | **Images**: %lld (%lld missing alt)",
              title ? strlen(title) : 0, title ? title : "", desc ? strlen(desc) : 0, desc ? desc : "", can ? can : "-", h1c, words, imgs, noalt);
    } else {
        out_t(c, "title(%zu): %s | h1=%lld words=%lld imgs=%lld(noalt=%lld)",
              title ? strlen(title) : 0, title ? title : "", h1c, words, imgs, noalt);
    }
    free(title); free(desc); free(can); free(resp);
    return 0;
}


/* ---- serp: Google results as seen from a location (uule + hl/gl) ---- */
static void uule_of(const char *canonical, sbuf *out) {
    static const char keys[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    size_t n = strlen(canonical);
    char *b = xmalloc(((n + 2) / 3) * 4 + 4);
    size_t bl = b64_encode((const unsigned char *)canonical, n, b);
    b[bl] = 0;
    sb_puts(out, "w+CAIQICI");
    sb_putc(out, keys[n % (sizeof keys - 1)]);
    for (size_t i = 0; i < bl; i++) {   /* URL-encode '+', '/', '=' */
        char ch = b[i];
        if (ch == '+') sb_puts(out, "%2B"); else if (ch == '/') sb_puts(out, "%2F"); else if (ch == '=') sb_puts(out, "%3D"); else sb_putc(out, ch);
    }
    free(b);
}
static void url_q(sbuf *b, const char *s) {
    for (; *s; s++) {
        unsigned char ch = (unsigned char)*s;
        if (isalnum(ch) || strchr("-_.~", ch)) sb_putc(b, (char)ch);
        else if (ch == ' ') sb_putc(b, '+');
        else sb_printf(b, "%%%02X", ch);
    }
}
static const char SERP_JS[] =
"(function(){if(/\\/sorry\\//.test(location.pathname)||document.querySelector('form#captcha-form,#recaptcha'))return {blocked:true,url:location.href};"
"function real(a,box){var h=a.getAttribute('data-href')||a.getAttribute('href')||'';try{var u=new URL(h,location.href);"
"if(!/(^|\\.)google\\./.test(u.hostname)&&/^https?:/.test(u.href))return u.href;"
"var t=u.searchParams.get('q')||u.searchParams.get('adurl')||u.searchParams.get('url');if(t&&/^https?:\\/\\//.test(t))return t}catch(e){}"
"var c=box&&box.querySelector('cite');if(c){var m=c.innerText.trim().split(/\\s+\u203a\\s+/)[0];if(/^https?:\\/\\//.test(m))return m;if(/^[\\w.-]+\\.[a-z]{2,}/i.test(m))return 'https://'+m}return null}"
"var out=[],seen={};document.querySelectorAll('#search a h3, #rso a h3').forEach(function(h){var a=h.closest('a');if(!a)return;"
"var box=a.closest('[data-hveid],.g,.MjjYud')||a.parentElement;var u=real(a,box);if(!u||seen[u+h.innerText])return;seen[u+h.innerText]=1;"
"var sn=box?(box.querySelector('[data-sncf],.VwiC3b,[style*=\"-webkit-line-clamp\"]')||{}).innerText||'':'';"
"out.push({rank:out.length+1,title:h.innerText.trim(),url:u,domain:(new URL(u)).hostname.replace(/^www\\./,''),snippet:sn.replace(/\\s+/g,' ').trim().slice(0,300)})});"
"var local=[...document.querySelectorAll('[data-local-attribute] , .VkpGBb')].length;"
"var ads=document.querySelectorAll('[data-text-ad], #tads [data-hveid]').length;"
"return {blocked:false,url:location.href,results:out.slice(0,20),local_pack:local>0,ads:ads}})()";

static int serp_one(ctx_t *c, const char *query, const char *geo, const char *hl, const char *gl, int num, sbuf *json) {
    sbuf u = {0};
    sb_puts(&u, "https://www.google.com/search?q="); url_q(&u, query);
    sb_printf(&u, "&num=%d&pws=0", num);
    if (hl) { sb_puts(&u, "&hl="); url_q(&u, hl); }
    if (gl) { sb_puts(&u, "&gl="); url_q(&u, gl); }
    if (geo) { sb_puts(&u, "&uule="); uule_of(geo, &u); }
    char *nav_av[3] = {"nav", u.p, NULL};
    int rc = cli_invoke(c, 2, nav_av);
    sb_free(&u);
    sb_reset(&c->oj); sb_reset(&c->ot);
    if (rc) return -1;
    char *resp; jv obj, val;
    /* EU consent wall on a fresh profile: "Reject all" (stores nothing) and let the results show */
    if (ctx_eval(c, "(function(){var b=document.getElementById('W0wltc');if(b&&b.offsetParent){b.click();return 1}return 0})()", &resp, &obj) == 0) {
        int clicked = (int)json_get_num(obj, "value", 0);
        free(resp);
        if (clicked) sleep_ms(1500);
    }
    if (ctx_eval(c, SERP_JS, &resp, &obj) || !json_get(obj, "value", &val)) { free(resp); return slim_seterr("serp: could not read the results page"); }
    jv b;
    if (json_get(val, "blocked", &b) && json_bool(b)) {
        free(resp);
        return slim_seterr("Google answered with a challenge (\"unusual traffic\"): stop, wait, or hand the tab to a person (slimium handoff); try start --xvfb");
    }
    sb_puts(json, "{\"geo\":"); sb_jstrz(json, geo ? geo : "");
    sb_puts(json, ",\"page\":"); sb_add(json, val.p, val.n); sb_putc(json, '}');
    free(resp);
    return 0;
}

static int cmd_serp(ctx_t *c, int argc, char **argv) {
    const char *geos[8]; int ng = 0;
    for (int i = 0; i < argc; i++)   /* --geo may repeat */
        if (!strcmp(argv[i], "--geo") && i + 1 < argc && ng < 8) {
            geos[ng++] = argv[i + 1];
            for (int j = i; j + 2 < argc; j++) argv[j] = argv[j + 2];   /* argv[argc] may not exist (MCP) */
            argc -= 2; i--;
        }
    const char *uu = opt_val(c, &argc, argv, "--uule");
    if (uu) { sbuf e = {0}; uule_of(uu, &e); out_s(c, "uule", e.p); out_t(c, "%s", e.p); sb_free(&e); return 0; }
    const char *hl = opt_val(c, &argc, argv, "--hl");
    const char *gl = opt_val(c, &argc, argv, "--gl");
    const char *nums = opt_val(c, &argc, argv, "--num");
    int cmp = opt_flag(&argc, argv, "--compare");
    if (opt_done(c, &argc, argv)) return -1;
    if (argc >= 1 && !strcmp(argv[0], "compare")) { cmp = 1; argc--; argv++; }
    if (argc != 1) return usage_err(c, "serp QUERY [--geo \"Town,Region,Country\"]... [--hl es] [--gl ES] [--num 10] [--compare]");
    long num = 10;
    if (nums && (parse_int(nums, &num) || num < 1 || num > 100)) return usage_err(c, "--num must be 1..100");
    if (cmp && ng < 2) return usage_err(c, "serp --compare needs at least two --geo");
    sbuf all = {0}; sb_putc(&all, '[');
    int n = ng ? ng : 1;
    for (int i = 0; i < n; i++) {
        if (i) { sb_putc(&all, ','); sleep_ms(1500 + (int)(now_ms() % 1500)); }  /* polite spacing */
        if (serp_one(c, argv[0], ng ? geos[i] : NULL, hl, gl, (int)num, &all)) { sb_free(&all); return -1; }
    }
    sb_putc(&all, ']');
    out_s(c, "query", argv[0]);
    out_raw(c, "serps", all.p, all.n);
    jv arr, one; size_t pos = 0;
    if (json_parse(all.p, all.n, &arr) == 0)
        while (json_next(arr, &pos, NULL, &one)) {
            char *g = json_get_str(one, "geo");
            out_t(c, "%s== %s\n", c->ot.n ? "\n" : "", g && *g ? g : "(this machine's location)");
            jv res, r; size_t rp = 0;
            if (json_get(one, "page.results", &res))
                while (json_next(res, &rp, NULL, &r)) {
                    char *d = json_get_str(r, "domain"), *t = json_get_str(r, "title");
                    out_t(c, "%2.0f. %-28s %s\n", json_get_num(r, "rank", 0), d ? d : "", t ? t : "");
                    free(d); free(t);
                }
            free(g);
        }
    if (cmp && ng >= 2 && json_parse(all.p, all.n, &arr) == 0) {
        /* domains in each location's top results, and what differs */
        out_t(c, "\n== differences (domain: rank per location)\n");
        char *doms[256]; int nd = 0;
        pos = 0;
        while (json_next(arr, &pos, NULL, &one)) {
            jv res, r; size_t rp = 0;
            if (json_get(one, "page.results", &res))
                while (json_next(res, &rp, NULL, &r) && nd < 256) {
                    char *d = json_get_str(r, "domain"); int dup = 0;
                    for (int k = 0; k < nd && !dup; k++) dup = d && !strcmp(doms[k], d);
                    if (d && !dup) doms[nd++] = d; else free(d);
                }
        }
        for (int k = 0; k < nd; k++) {
            sbuf line = {0}; int ranks_differ = 0, first = -2;
            pos = 0;
            while (json_next(arr, &pos, NULL, &one)) {
                int rank = -1; jv res, r; size_t rp = 0;
                if (json_get(one, "page.results", &res))
                    while (json_next(res, &rp, NULL, &r)) {
                        char *d = json_get_str(r, "domain");
                        if (d && !strcmp(d, doms[k]) && rank < 0) rank = (int)json_get_num(r, "rank", 0);
                        free(d);
                    }
                if (first == -2) first = rank; else if (rank != first) ranks_differ = 1;
                if (rank > 0) sb_printf(&line, " %3d", rank); else sb_puts(&line, "   -");
            }
            if (ranks_differ) out_t(c, "%-30s%s\n", doms[k], line.p ? line.p : "");
            sb_free(&line); free(doms[k]);
        }
    }
    if (!ng) out_t(c, "\nnote: no --geo given; results reflect this machine's IP and settings");
    sb_free(&all);
    return 0;
}

static int cmd_login(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "login");
    out_s(c, "mode", "direct");
    out_s(c, "hint", "Stored credentials: `slimium vault fill [--submit]` (or vault basic-auth). The person's own credentials: `slimium ask login DOMAIN` gives a link to a form that stores them in the vault; `ask wait ID --fill auto --submit` signs in. Codes: `ask otp DOMAIN` + `ask wait ID --fill SEL`, or `otp code NAME`. A captcha: `ask live`. Persistent profile: `start --xvfb --user NAME`.");
    out_t(c, "stored credentials: slimium vault fill [--submit] | basic auth: vault basic-auth\n"
             "the person's credentials: slimium ask login DOMAIN -> link -> ask wait ID --fill auto --submit\n"
             "one-time code: ask otp DOMAIN -> ask wait ID --fill SEL | TOTP: otp code NAME (otp capture NAME on a 2FA setup page)\n"
             "captcha / confirm it's you: ask live -> ask wait ID | persistent profile: start --xvfb --user NAME");
    return 0;
}

static const cmd_def QA_COMMANDS[] = {
    {"net", cmd_net, 0, "[--grep S] [--failed] [--limit N] [--since N] [--clear]  page fetch/XHR requests"},
    {"mark", cmd_mark, 0, "REF|--selector CSS NOTE [--severity blocker|major|minor|nit]  pin QA finding to element"},
    {"marks", cmd_marks, 0, "[--md] [--all] [clear]  list QA marks, Markdown report, or clear"},
    {"inject", cmd_inject, 0, "add|list|rm|run  persistent scripts auto-injected into matching tabs"},
    {"grant", cmd_grant, 0, "add|list|rm  persistent browser permission grants per origin"},
    {"downloads", cmd_downloads, 0, "[--clear]  list finished downloads with paths"},
    {"diagnostics", cmd_diagnostics, 0, "engine, memory, governor, keeper, cgroup diagnostics"},
    {"targets", cmd_targets, 0, "list all CDP targets (pages, iframes, workers)"},
    {"suspend", cmd_suspend, 0, "[ID | --all-idle [--keep N]]  virtually suspend tabs to free 100% RAM"},
    {"wake", cmd_wake, 0, "ID  wake a suspended or hibernated tab"},
    {"handoff", cmd_handoff, 0, "[wait [--timeout-s S] | release]  human-verification challenge handoff"},
    {"challenge", cmd_handoff, 0, "alias for handoff"},
    {"session", cmd_session, 0, "save|load|list|rm NAME [--context C]  save/restore cookies & storage"},
    {"seo", cmd_seo, 0, "audit [URL] [--keywords a,b] [--md] | robots [URL] | crawl URL [--max-pages N] [--delay-ms MS]  in-browser SEO"},
    {"serp", cmd_serp, 0, "QUERY [--geo \"Town,Region,Country\"]... [--hl es] [--gl ES] [--num N] [--compare]  Google results as seen from a location"},
    {"login", cmd_login, 0, "manual sign-in / credential guidance"},
};

const cmd_def *slim_qa_commands(size_t *count) {
    *count = sizeof QA_COMMANDS / sizeof QA_COMMANDS[0];
    return QA_COMMANDS;
}
