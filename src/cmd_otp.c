/* TOTP (RFC 6238 / RFC 4226) one-time codes from seeds kept in a private 0600 store.
 * `slimium otp add NAME SEED|otpauth://...`, `otp code NAME|--seed S|--uri U`, `otp list`, `otp rm`.
 * A seed is a permanent secret: no command ever prints it, and `list` shows only names,
 * issuers and accounts. C11 + libc only (own SHA-1). */
#include "cmd.h"
#include "qr.h"
#include "b64.h"
#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ---- SHA-1 ---- */
typedef struct { uint32_t h[5]; uint64_t len; unsigned char buf[64]; size_t n; } sha1_t;
static uint32_t rol(uint32_t x, int k) { return (x << k) | (x >> (32 - k)); }
static void sha1_block(sha1_t *s, const unsigned char *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void sha1_init(sha1_t *s) {
    s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
    s->len = 0; s->n = 0;
}
static void sha1_up(sha1_t *s, const unsigned char *p, size_t n) {
    s->len += n;
    while (n) {
        size_t k = 64 - s->n < n ? 64 - s->n : n;
        memcpy(s->buf + s->n, p, k); s->n += k; p += k; n -= k;
        if (s->n == 64) { sha1_block(s, s->buf); s->n = 0; }
    }
}
static void sha1_fin(sha1_t *s, unsigned char out[20]) {
    uint64_t bits = s->len * 8;
    unsigned char pad = 0x80, z = 0;
    sha1_up(s, &pad, 1);
    while (s->n != 56) sha1_up(s, &z, 1);
    unsigned char lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_up(s, lb, 8);
    for (int i = 0; i < 5; i++) { out[4 * i] = (unsigned char)(s->h[i] >> 24); out[4 * i + 1] = (unsigned char)(s->h[i] >> 16); out[4 * i + 2] = (unsigned char)(s->h[i] >> 8); out[4 * i + 3] = (unsigned char)s->h[i]; }
}
static void hmac_sha1(const unsigned char *key, size_t kl, const unsigned char *msg, size_t ml, unsigned char out[20]) {
    unsigned char k[64] = {0}, ip[64], op[64], inner[20];
    if (kl > 64) { sha1_t s; sha1_init(&s); sha1_up(&s, key, kl); sha1_fin(&s, k); }
    else memcpy(k, key, kl);
    for (int i = 0; i < 64; i++) { ip[i] = k[i] ^ 0x36; op[i] = k[i] ^ 0x5c; }
    sha1_t s;
    sha1_init(&s); sha1_up(&s, ip, 64); sha1_up(&s, msg, ml); sha1_fin(&s, inner);
    sha1_init(&s); sha1_up(&s, op, 64); sha1_up(&s, inner, 20); sha1_fin(&s, out);
    memset(k, 0, sizeof k); memset(ip, 0, sizeof ip); memset(op, 0, sizeof op);
}

/* ---- base32 (RFC 4648; spaces, dashes and padding ignored, case-insensitive) ---- */
static long b32_decode(const char *in, unsigned char *out, size_t cap) {
    uint32_t buf = 0; int bits = 0; size_t n = 0;
    for (; *in; in++) {
        int c = toupper((unsigned char)*in), v;
        if (c == ' ' || c == '-' || c == '=') continue;
        if (c >= 'A' && c <= 'Z') v = c - 'A';
        else if (c >= '2' && c <= '7') v = c - '2' + 26;
        else return -1;
        buf = buf << 5 | (uint32_t)v; bits += 5;
        if (bits >= 8) { if (n >= cap) return -1; out[n++] = (unsigned char)(buf >> (bits - 8)); bits -= 8; }
    }
    return (long)n;
}

static int totp(const char *seed_b32, long period, int digits, long long t, char *out) {
    unsigned char key[128], msg[8], h[20];
    long kl = b32_decode(seed_b32, key, sizeof key);
    if (kl <= 0) return -1;
    unsigned long long ctr = (unsigned long long)(t / period);
    for (int i = 7; i >= 0; i--) { msg[i] = (unsigned char)(ctr & 0xff); ctr >>= 8; }
    hmac_sha1(key, (size_t)kl, msg, 8, h);
    memset(key, 0, sizeof key);
    int off = h[19] & 0x0f;
    uint32_t bin = (uint32_t)(h[off] & 0x7f) << 24 | (uint32_t)h[off + 1] << 16 | (uint32_t)h[off + 2] << 8 | h[off + 3];
    uint32_t mod = 1; for (int i = 0; i < digits; i++) mod *= 10;
    sprintf(out, "%0*u", digits, bin % mod);
    return 0;
}

/* ---- otpauth://totp/LABEL?secret=..&issuer=..&digits=..&period=.. ---- */
typedef struct { char secret[256], issuer[256], account[256]; int digits; long period; } otp_t;
static void pct_decode(const char *s, size_t n, char *out, size_t cap) {
    size_t k = 0;
    for (size_t i = 0; i < n && k + 1 < cap; i++) {
        if (s[i] == '%' && i + 2 < n && isxdigit((unsigned char)s[i + 1]) && isxdigit((unsigned char)s[i + 2])) {
            char hx[3] = {s[i + 1], s[i + 2], 0}; out[k++] = (char)strtol(hx, NULL, 16); i += 2;
        } else out[k++] = s[i] == '+' ? ' ' : s[i];
    }
    out[k] = 0;
}
static int parse_uri(const char *u, otp_t *o) {
    memset(o, 0, sizeof *o); o->digits = 6; o->period = 30;
    if (strncasecmp(u, "otpauth://totp/", 15)) return slim_seterr("only otpauth://totp/ URIs are supported");
    const char *lab = u + 15, *q = strchr(lab, '?');
    char label[256];
    pct_decode(lab, q ? (size_t)(q - lab) : strlen(lab), label, sizeof label);
    char *colon = strchr(label, ':');
    if (colon) { *colon = 0; snprintf(o->issuer, sizeof o->issuer, "%s", label); snprintf(o->account, sizeof o->account, "%s", colon + 1); }
    else snprintf(o->account, sizeof o->account, "%s", label);
    for (const char *p = q ? q + 1 : NULL; p && *p;) {
        const char *amp = strchr(p, '&'), *eq = strchr(p, '=');
        size_t len = amp ? (size_t)(amp - p) : strlen(p);
        if (eq && (size_t)(eq - p) < len) {
            char key[32], val[256];
            pct_decode(p, (size_t)(eq - p), key, sizeof key);
            pct_decode(eq + 1, len - (size_t)(eq - p) - 1, val, sizeof val);
            if (!strcasecmp(key, "secret")) snprintf(o->secret, sizeof o->secret, "%s", val);
            else if (!strcasecmp(key, "issuer")) snprintf(o->issuer, sizeof o->issuer, "%s", val);
            else if (!strcasecmp(key, "digits")) o->digits = atoi(val);
            else if (!strcasecmp(key, "period")) o->period = atol(val);
            else if (!strcasecmp(key, "algorithm") && strcasecmp(val, "SHA1")) return slim_seterr("only SHA1 TOTP is supported (got %s)", val);
            memset(val, 0, sizeof val);
        }
        p = amp ? amp + 1 : NULL;
    }
    if (!o->secret[0]) return slim_seterr("otpauth URI has no secret");
    if (o->digits < 6 || o->digits > 8) o->digits = 6;
    if (o->period < 10 || o->period > 300) o->period = 30;
    return 0;
}

/* ---- store: ~/.local/share/slimium/otp.json (0600, dir 0700) ---- */
static int store_path(char *p, size_t n) {
    const char *x = getenv("SLIM_OTP_STORE");
    if (x && *x) { snprintf(p, n, "%s", x); return 0; }
    const char *d = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    char dir[3000];
    if (d && *d == '/') snprintf(dir, sizeof dir, "%s/slimium", d);
    else if (h && *h == '/') snprintf(dir, sizeof dir, "%s/.local/share/slimium", h);
    else return slim_seterr("no HOME for the otp store");
    if (mkdir_p(dir, 0700)) return -1;
    chmod(dir, 0700);
    snprintf(p, n, "%s/otp.json", dir);
    return 0;
}
static int store_load(char **raw, size_t *len, jv *arr) {
    char p[4096];
    if (store_path(p, sizeof p)) return -1;
    struct stat st;
    if (stat(p, &st) == 0 && (st.st_mode & 077)) return slim_seterr("%s is readable by others; chmod 600 it first", p);
    if (read_file(p, raw, len, 1u << 20)) { *raw = xstrdup("[]"); *len = 2; }
    if (json_parse(*raw, *len, arr) || arr->t != J_ARR) return slim_seterr("otp store is corrupt");
    return 0;
}
static int store_write(const char *data, size_t n) {
    char p[4096], tmp[4200];
    if (store_path(p, sizeof p)) return -1;
    snprintf(tmp, sizeof tmp, "%s.%d", p, (int)getpid());
    umask(077);
    if (write_file(tmp, data, n, 0)) return -1;
    chmod(tmp, 0600);
    if (rename(tmp, p)) { unlink(tmp); return slim_seterr("could not write the otp store"); }
    return 0;
}
static int valid_name(const char *s) {
    if (!s || !*s || strlen(s) > 64) return 0;
    for (; *s; s++) if (!isalnum((unsigned char)*s) && !strchr("-_.@", *s)) return 0;
    return 1;
}

/* Look up NAME (exact, or a unique match of issuer/name containing it, e.g. a domain). */
static int store_find(const char *name, otp_t *o, char *found, size_t fn) {
    char *raw; size_t len; jv arr, it; size_t pos = 0;
    if (store_load(&raw, &len, &arr)) return -1;
    int hits = 0;
    while (json_next(arr, &pos, NULL, &it)) {
        char *nm = json_get_str(it, "name"), *iss = json_get_str(it, "issuer");
        int exact = nm && !strcasecmp(nm, name);
        int partial = (nm && strcasestr(nm, name)) || (iss && strcasestr(iss, name));
        if (exact || partial) {
            if (exact) hits = 0;   /* an exact name always wins */
            hits++;
            memset(o, 0, sizeof *o);
            char *sec = json_get_str(it, "secret"), *acc = json_get_str(it, "account");
            snprintf(o->secret, sizeof o->secret, "%s", sec ? sec : "");
            snprintf(o->issuer, sizeof o->issuer, "%s", iss ? iss : "");
            snprintf(o->account, sizeof o->account, "%s", acc ? acc : "");
            o->digits = (int)json_get_num(it, "digits", 6); o->period = (long)json_get_num(it, "period", 30);
            snprintf(found, fn, "%s", nm ? nm : "");
            if (sec) { memset(sec, 0, strlen(sec)); free(sec); }
            free(acc);
            if (exact) { free(nm); free(iss); hits = 1; break; }
        }
        free(nm); free(iss);
    }
    memset(raw, 0, len); free(raw);
    if (!hits) return slim_seterr("no otp entry matches '%s' (see: slimium otp list)", name);
    if (hits > 1) return slim_seterr("'%s' matches %d otp entries; use the exact name", name, hits);
    return 0;
}

static int cmd_otp(ctx_t *c, int argc, char **argv);

/* Find a 2FA enrollment seed on the current page: an otpauth:// URI anywhere in the DOM (links,
 * attributes, QR image URLs, text, shadow roots, same-origin frames), the browser's
 * BarcodeDetector on QR-looking images when the engine has one, or the "can't scan? enter this
 * key" base32 text. Returns {uri} or {seed} or {none, qr:n}. */
static const char OTP_FIND_JS[] =
"(async function(){var re=/otpauth(?:%3A|:)(?:%2F|\\/){2}[^\\s\"'<>]+/i,docs=[document];"
"try{[...document.querySelectorAll('iframe')].forEach(function(f){try{if(f.contentDocument)docs.push(f.contentDocument)}catch(e){}})}catch(e){}"
"function dec(u){try{u=decodeURIComponent(u)}catch(e){}return u.replace(/&amp;/g,'&')}"
"function walk(root,cb){cb(root);root.querySelectorAll('*').forEach(function(e){cb(e);if(e.shadowRoot)walk(e.shadowRoot,cb)})}"
"var found=null;for(var d of docs){walk(d,function(e){if(found||!e.attributes)return;for(var a of e.attributes){var m=re.exec(a.value)||re.exec(dec(a.value));if(m){found=dec(m[0]);return}}});"
"if(!found){var m=re.exec(d.body?d.body.innerText:'');if(m)found=dec(m[0])}if(!found){var m2=re.exec(d.documentElement.innerHTML);if(m2)found=dec(m2[0])}}"
"if(found)return {uri:found};"
"var imgs=[...document.querySelectorAll('img,canvas,svg')].filter(function(e){var r=e.getBoundingClientRect();return r.width>=64&&r.height>=64&&r.width/r.height>0.7&&r.width/r.height<1.43});"
"if(typeof BarcodeDetector!=='undefined'){try{var bd=new BarcodeDetector({formats:['qr_code']});for(var el of imgs){var src=el;"
"if(el.tagName==='svg'||el.tagName==='SVG'){var im=new Image();im.src='data:image/svg+xml;charset=utf-8,'+encodeURIComponent(new XMLSerializer().serializeToString(el));await im.decode();src=im}"
"var codes=await bd.detect(src);for(var cd of codes)if(/^otpauth:/i.test(cd.rawValue))return {uri:cd.rawValue}}}catch(e){}}"
"var hint=/(secret|setup key|clave|key|código|code|manual|can.?t scan|no puedes escanear|enter this)/i,best=null;"
"walk(document,function(e){if(best||!e.childNodes)return;for(var n of e.childNodes){if(n.nodeType!==3)continue;var t=n.nodeValue.trim().replace(/[\\s-]/g,'');"
"if(/^[A-Z2-7]{16,128}=*$/i.test(t)&&/[2-7]/.test(t)){var ctx=(e.closest('section,div,form,li,p')||e).innerText||'';if(hint.test(ctx)){best=t.toUpperCase();return}}}});"
"if(best)return {seed:best};return {none:true,qr:imgs.length}})()";


/* Pixels of QR-looking element #i as a 1-bit bitmap (dark = 1), or {tainted, rect} when a
 * cross-origin image blocks reading it. With `src` (a data URL of a screenshot clip) it reads that. */
static const char QR_PIX_JS[] =
"(async function(i,src){function cands(){return [...document.querySelectorAll('img,canvas,svg')].filter(function(e){var r=e.getBoundingClientRect();"
"return r.width>=48&&r.height>=48&&r.width/r.height>0.7&&r.width/r.height<1.43}).sort(function(a,b){var h=/(qr|otp|2fa|totp|authenticator)/i;"
"function sc(e){var t=[e.alt,e.id,e.className&&e.className.baseVal!==undefined?e.className.baseVal:e.className,e.getAttribute('aria-label'),e.parentElement&&e.parentElement.className].join(' ');"
"var r=e.getBoundingClientRect();return (h.test(t)?1e9:0)+r.width*r.height}return sc(b)-sc(a)})}"
"var el=cands()[i];if(!el&&!src)return null;var img=null,W,H;"
"if(src){img=new Image();img.src=src;await img.decode();W=img.naturalWidth;H=img.naturalHeight}"
"else if(el.tagName==='CANVAS'){W=el.width;H=el.height}"
"else if(el.tagName.toLowerCase()==='svg'){var r0=el.getBoundingClientRect();img=new Image();img.src='data:image/svg+xml;charset=utf-8,'+encodeURIComponent((function(){var cl=el.cloneNode(true);cl.setAttribute('shape-rendering','crispEdges');"
"cl.setAttribute('xmlns','http://www.w3.org/2000/svg');cl.setAttribute('width',Math.round(r0.width));cl.setAttribute('height',Math.round(r0.height));"
"return new XMLSerializer().serializeToString(cl)})());"
"await img.decode();W=Math.max(img.naturalWidth||0,Math.round(r0.width*4));H=Math.max(img.naturalHeight||0,Math.round(r0.height*4))}"
"else{img=el;if(!img.complete)await img.decode().catch(function(){});W=img.naturalWidth;H=img.naturalHeight}"
"if(!W||!H||W*H>4e6)return null;var cv=document.createElement('canvas');cv.width=W;cv.height=H;var x=cv.getContext('2d');x.fillStyle='#fff';x.fillRect(0,0,W,H);"
"x.imageSmoothingEnabled=false;x.drawImage(img||el,0,0,W,H);var d;try{d=x.getImageData(0,0,W,H).data}catch(e){var r=el.getBoundingClientRect();"
"return {tainted:true,x:r.left+scrollX,y:r.top+scrollY,w:r.width,h:r.height}}"
"var lo=255,hi=0,L=new Uint8Array(W*H);for(var k=0;k<W*H;k++){var v=(d[4*k]*299+d[4*k+1]*587+d[4*k+2]*114)/1000;L[k]=v;if(v<lo)lo=v;if(v>hi)hi=v}"
"if(hi-lo<60)return null;var t=(lo+hi)/2,out=new Uint8Array(Math.ceil(W*H/8));for(var k=0;k<W*H;k++)if(L[k]<t)out[k>>3]|=128>>(k&7);"
"var s='';for(var k=0;k<out.length;k+=8192)s+=String.fromCharCode.apply(null,out.subarray(k,k+8192));return {w:W,h:H,b:btoa(s)}})";

static int qr_from_js(ctx_t *c, int idx, const char *src, char *out, size_t outn, int *tainted, double rect[4]) {
    sbuf js = {0};
    sb_puts(&js, QR_PIX_JS); sb_printf(&js, "(%d,", idx);
    if (src) sb_jstrz(&js, src); else sb_puts(&js, "null");
    sb_putc(&js, ')');
    char *resp; jv o, val;
    int r = ctx_eval(c, js.p, &resp, &o);
    sb_free(&js);
    if (r) return -1;
    *tainted = 0;
    if (!json_get(o, "value", &val) || val.t != J_OBJ) { free(resp); return -1; }
    jv tv;
    if (json_get(val, "tainted", &tv) && json_bool(tv)) {
        *tainted = 1;
        rect[0] = json_get_num(val, "x", 0); rect[1] = json_get_num(val, "y", 0);
        rect[2] = json_get_num(val, "w", 0); rect[3] = json_get_num(val, "h", 0);
        free(resp); return -1;
    }
    int w = (int)json_get_num(val, "w", 0), h = (int)json_get_num(val, "h", 0);
    char *b = json_get_str(val, "b");
    free(resp);
    if (!b || w <= 0 || h <= 0) { free(b); return -1; }
    long n = b64_decode(b, strlen(b), (unsigned char *)b);
    int k = -1;
    if (n >= ((long)w * h + 7) / 8) k = qr_decode((const unsigned char *)b, w, h, out, outn);
    free(b);
    return k;
}

/* Decode the page's QR-looking elements (most likely first). 0 and *uri set when one holds otpauth. */
static int qr_capture(ctx_t *c, int ncand, char **uri) {
    char txt[4096];
    for (int i = 0; i < ncand && i < 6; i++) {
        int tainted = 0; double rc[4];
        int k = qr_from_js(c, i, NULL, txt, sizeof txt, &tainted, rc);
        if (k <= 0 && tainted && rc[2] > 0) {
            /* cross-origin image: screenshot that rectangle, then read the PNG as a data URL */
            char p[256], *resp; jv res, data;
            snprintf(p, sizeof p, "{\"format\":\"png\",\"captureBeyondViewport\":true,\"clip\":{\"x\":%.1f,\"y\":%.1f,\"width\":%.1f,\"height\":%.1f,\"scale\":3}}", rc[0], rc[1], rc[2], rc[3]);
            if (ctx_call(c, 1, "Page.captureScreenshot", p, &resp, &res) == 0 && json_get(res, "data", &data) && data.t == J_STR) {
                sbuf u = {0}; sb_puts(&u, "data:image/png;base64,"); sb_add(&u, data.p + 1, data.n - 2);
                k = qr_from_js(c, i, u.p, txt, sizeof txt, &tainted, rc);
                sb_free(&u);
            }
            if (resp) free(resp);
        }
        if (k > 0 && !strncasecmp(txt, "otpauth://", 10)) { *uri = xstrdup(txt); memset(txt, 0, sizeof txt); return 0; }
    }
    memset(txt, 0, sizeof txt);
    return -1;
}

static int otp_capture(ctx_t *c, int argc, char **argv) {
    const char *iss = opt_val(c, &argc, argv, "--issuer");
    const char *acc = opt_val(c, &argc, argv, "--account");
    if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "otp capture NAME [--issuer I] [--account A]");
    if (!valid_name(argv[0])) return usage_err(c, "bad otp name (letters, digits, - _ . @)");
    if (ctx_page(c)) return -1;
    char *resp; jv o, val;
    if (ctx_eval(c, OTP_FIND_JS, &resp, &o) || !json_get(o, "value", &val)) return slim_seterr("could not read the page");
    char *uri = json_get_str(val, "uri"), *seed = json_get_str(val, "seed");
    int nqr = (int)json_get_num(val, "qr", 0);
    free(resp);
    int from_qr = 0;
    if (!uri && !seed && nqr && qr_capture(c, nqr, &uri) == 0) from_qr = 1;
    char *secret = uri ? uri : seed;
    if (!secret) {
        out_i(c, "qr_candidates", nqr);
        return slim_seterr(nqr ? "found %d QR-like images but none decoded to an otpauth URI; click the page's \"can't scan it?\" link to show the key, then retry" :
                                 "no 2FA setup QR, otpauth URI or setup key on this page", nqr);
    }
    char *av[8] = {"add", argv[0], secret}; int n = 3;
    if (iss) { av[n++] = "--issuer"; av[n++] = (char *)iss; }
    if (acc) { av[n++] = "--account"; av[n++] = (char *)acc; }
    av[n] = NULL;
    int r = cmd_otp(c, n, av);
    out_s(c, "source", from_qr ? "qr" : uri ? "otpauth" : "setup-key");
    memset(secret, 0, strlen(secret));
    free(uri); free(seed);
    return r;
}

static int cmd_otp(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "otp add NAME SEED|otpauth://... [--issuer I] [--account A] | code NAME|--seed S|--uri U | list | rm NAME");
    const char *sub = argv[0]; argc--; argv++;
    if (!strcmp(sub, "capture")) return otp_capture(c, argc, argv);
    if (!strcmp(sub, "code")) {
        const char *seed = opt_val(c, &argc, argv, "--seed");
        const char *uri = opt_val(c, &argc, argv, "--uri");
        const char *at = opt_val(c, &argc, argv, "--time");
        if (opt_done(c, &argc, argv)) return -1;
        otp_t o; char name[80] = "";
        memset(&o, 0, sizeof o); o.digits = 6; o.period = 30;
        if (uri) { if (parse_uri(uri, &o)) return -1; }
        else if (seed) snprintf(o.secret, sizeof o.secret, "%s", seed);
        else if (argc == 1) { if (store_find(argv[0], &o, name, sizeof name)) return -1; }
        else return usage_err(c, "otp code NAME | --seed BASE32 | --uri otpauth://...");
        long long now = at ? atoll(at) : (long long)time(NULL);
        char code[16];
        int r = totp(o.secret, o.period, o.digits, now, code);
        memset(&o.secret, 0, sizeof o.secret);
        if (r) return slim_seterr("the seed is not valid base32");
        long left = o.period - (long)(now % o.period);
        out_s(c, "code", code); out_i(c, "expires_in", left);
        if (name[0]) out_s(c, "name", name);
        if (o.issuer[0]) out_s(c, "issuer", o.issuer);
        out_t(c, "%s", code);
        return 0;
    }
    if (!strcmp(sub, "add")) {
        const char *iss = opt_val(c, &argc, argv, "--issuer");
        const char *acc = opt_val(c, &argc, argv, "--account");
        if (opt_done(c, &argc, argv) || argc != 2) return usage_err(c, "otp add NAME SEED|otpauth://... [--issuer I] [--account A]");
        if (!valid_name(argv[0])) return usage_err(c, "bad otp name (letters, digits, - _ . @)");
        char line[1024];
        if (!strcmp(argv[1], "-")) {   /* seed on stdin: never in argv / ps */
            if (!fgets(line, sizeof line, stdin)) return slim_seterr("no seed on stdin");
            line[strcspn(line, "\r\n")] = 0;
            argv[1] = line;
        }
        otp_t o;
        if (!strncasecmp(argv[1], "otpauth://", 10)) { if (parse_uri(argv[1], &o)) return -1; }
        else { memset(&o, 0, sizeof o); o.digits = 6; o.period = 30; { size_t sl = strlen(argv[1]); if (sl >= sizeof o.secret) return slim_seterr("seed too long"); memcpy(o.secret, argv[1], sl + 1); } }
        if (iss) snprintf(o.issuer, sizeof o.issuer, "%s", iss);
        if (acc) snprintf(o.account, sizeof o.account, "%s", acc);
        char probe[16];
        if (totp(o.secret, o.period, o.digits, (long long)time(NULL), probe)) { memset(&o, 0, sizeof o); return slim_seterr("the seed is not valid base32"); }
        char *raw; size_t len; jv arr, it; size_t pos = 0;
        if (store_load(&raw, &len, &arr)) { memset(&o, 0, sizeof o); return -1; }
        sbuf b = {0}; sb_putc(&b, '['); int k = 0;
        while (json_next(arr, &pos, NULL, &it)) {
            char *nm = json_get_str(it, "name");
            int same = nm && !strcmp(nm, argv[0]); free(nm);
            if (same) continue;
            if (k++) sb_putc(&b, ',');
            sb_add(&b, it.p, it.n);
        }
        if (k) sb_putc(&b, ',');
        sb_puts(&b, "{\"name\":"); sb_jstrz(&b, argv[0]);
        sb_puts(&b, ",\"secret\":"); sb_jstrz(&b, o.secret);
        sb_puts(&b, ",\"issuer\":"); sb_jstrz(&b, o.issuer);
        sb_puts(&b, ",\"account\":"); sb_jstrz(&b, o.account);
        sb_printf(&b, ",\"digits\":%d,\"period\":%ld,\"added\":%lld}]\n", o.digits, o.period, (long long)time(NULL));
        int r = store_write(b.p, b.n);
        memset(b.p, 0, b.n); sb_free(&b); memset(raw, 0, len); free(raw);
        memset(&o.secret, 0, sizeof o.secret);
        if (r) return -1;
        out_s(c, "name", argv[0]); out_s(c, "issuer", o.issuer); out_s(c, "account", o.account);
        out_t(c, "stored otp %s%s%s (the seed is never shown again)", argv[0], o.issuer[0] ? " for " : "", o.issuer);
        memset(line, 0, sizeof line);
        return 0;
    }
    if (!strcmp(sub, "list")) {
        if (opt_done(c, &argc, argv) || argc) return usage_err(c, "otp list");
        char *raw; size_t len; jv arr, it; size_t pos = 0;
        if (store_load(&raw, &len, &arr)) return -1;
        sb_puts(&c->oj, ",\"entries\":["); int n = 0;
        while (json_next(arr, &pos, NULL, &it)) {
            char *nm = json_get_str(it, "name"), *iss = json_get_str(it, "issuer"), *acc = json_get_str(it, "account");
            if (n++) sb_putc(&c->oj, ',');
            sb_puts(&c->oj, "{\"name\":"); sb_jstrz(&c->oj, nm);
            sb_puts(&c->oj, ",\"issuer\":"); sb_jstrz(&c->oj, iss);
            sb_puts(&c->oj, ",\"account\":"); sb_jstrz(&c->oj, acc); sb_putc(&c->oj, '}');
            out_t(c, "%s%s\t%s\t%s", n > 1 ? "\n" : "", nm ? nm : "", iss ? iss : "", acc ? acc : "");
            free(nm); free(iss); free(acc);
        }
        sb_putc(&c->oj, ']'); out_i(c, "count", n);
        if (!n) out_t(c, "no otp entries");
        memset(raw, 0, len); free(raw);
        return 0;
    }
    if (!strcmp(sub, "rm")) {
        if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "otp rm NAME");
        char *raw; size_t len; jv arr, it; size_t pos = 0;
        if (store_load(&raw, &len, &arr)) return -1;
        sbuf b = {0}; sb_putc(&b, '['); int k = 0, found = 0;
        while (json_next(arr, &pos, NULL, &it)) {
            char *nm = json_get_str(it, "name");
            int same = nm && !strcmp(nm, argv[0]); free(nm);
            if (same) { found = 1; continue; }
            if (k++) sb_putc(&b, ',');
            sb_add(&b, it.p, it.n);
        }
        sb_puts(&b, "]\n");
        int r = found ? store_write(b.p, b.n) : 0;
        memset(b.p, 0, b.n); sb_free(&b); memset(raw, 0, len); free(raw);
        if (!found) return slim_seterr("no otp entry named '%s'", argv[0]);
        if (r) return -1;
        out_s(c, "removed", argv[0]); out_t(c, "removed otp %s", argv[0]);
        return 0;
    }
    if (!strcmp(sub, "selftest")) {   /* RFC 6238 appendix B vectors (SHA1, 8 digits) */
        static const struct { long long t; const char *want; } v[] = {
            {59, "94287082"}, {1111111109, "07081804"}, {1111111111, "14050471"},
            {1234567890, "89005924"}, {2000000000, "69279037"}, {20000000000LL, "65353130"}};
        const char *seed = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ";  /* "12345678901234567890" */
        int ok = 0;
        for (size_t i = 0; i < sizeof v / sizeof v[0]; i++) {
            char code[16]; totp(seed, 30, 8, v[i].t, code);
            if (!strcmp(code, v[i].want)) ok++;
        }
        out_i(c, "passed", ok); out_i(c, "total", (long long)(sizeof v / sizeof v[0]));
        out_t(c, "rfc6238 vectors: %d/%zu", ok, sizeof v / sizeof v[0]);
        return ok == (int)(sizeof v / sizeof v[0]) ? 0 : slim_seterr("TOTP self-test failed");
    }
    return usage_err(c, "unknown otp subcommand '%s' (add|code|list|rm|selftest)", sub);
}

static const cmd_def OTP_COMMANDS[] = {
    {"otp", cmd_otp, 0, "add NAME SEED|otpauth://..|- (stdin) | capture NAME (from the 2FA setup page) | code NAME|--seed S|--uri U | list | rm NAME  TOTP 2FA codes (seeds never shown)"},
};
const cmd_def *slim_otp_commands(size_t *count) {
    *count = sizeof OTP_COMMANDS / sizeof OTP_COMMANDS[0];
    return OTP_COMMANDS;
}
