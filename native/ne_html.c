/* HTML tokenizer + simplified tree builder (WHATWG-shaped, not complete): implied html/head/body,
 * void elements, raw text / RCDATA elements, implied end tags (p, li, dd/dt, option, table rows
 * and cells with implicit tbody), foreign content (svg/math keep case), named + numeric
 * character references. Emits open/close/text/comment to a sink; the DOM lives in dom.js. */
#include "ne.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define MAXD 512
typedef struct {
    html_sink *k;
    char *stk[MAXD]; int ns_[MAXD]; int depth;
    int frag;
    int have_html, have_head, head_open, have_body, head_closed;
} tb;

static const struct { const char *n; const char *v; } ENT[] = {
    {"amp", "&"}, {"lt", "<"}, {"gt", ">"}, {"quot", "\""}, {"apos", "'"}, {"nbsp", "\xc2\xa0"},
    {"copy", "\xc2\xa9"}, {"reg", "\xc2\xae"}, {"trade", "\xe2\x84\xa2"}, {"hellip", "\xe2\x80\xa6"},
    {"mdash", "\xe2\x80\x94"}, {"ndash", "\xe2\x80\x93"}, {"laquo", "\xc2\xab"}, {"raquo", "\xc2\xbb"},
    {"bull", "\xe2\x80\xa2"}, {"middot", "\xc2\xb7"}, {"times", "\xc3\x97"}, {"divide", "\xc3\xb7"},
    {"euro", "\xe2\x82\xac"}, {"pound", "\xc2\xa3"}, {"yen", "\xc2\xa5"}, {"cent", "\xc2\xa2"},
    {"sect", "\xc2\xa7"}, {"para", "\xc2\xb6"}, {"deg", "\xc2\xb0"}, {"plusmn", "\xc2\xb1"},
    {"lsquo", "\xe2\x80\x98"}, {"rsquo", "\xe2\x80\x99"}, {"ldquo", "\xe2\x80\x9c"}, {"rdquo", "\xe2\x80\x9d"},
    {"sbquo", "\xe2\x80\x9a"}, {"bdquo", "\xe2\x80\x9e"}, {"larr", "\xe2\x86\x90"}, {"rarr", "\xe2\x86\x92"},
    {"uarr", "\xe2\x86\x91"}, {"darr", "\xe2\x86\x93"}, {"harr", "\xe2\x86\x94"}, {"check", "\xe2\x9c\x93"},
    {"iexcl", "\xc2\xa1"}, {"iquest", "\xc2\xbf"}, {"aacute", "\xc3\xa1"}, {"eacute", "\xc3\xa9"},
    {"iacute", "\xc3\xad"}, {"oacute", "\xc3\xb3"}, {"uacute", "\xc3\xba"}, {"ntilde", "\xc3\xb1"},
    {"Aacute", "\xc3\x81"}, {"Eacute", "\xc3\x89"}, {"Iacute", "\xc3\x8d"}, {"Oacute", "\xc3\x93"},
    {"Uacute", "\xc3\x9a"}, {"Ntilde", "\xc3\x91"}, {"uuml", "\xc3\xbc"}, {"ouml", "\xc3\xb6"},
    {"auml", "\xc3\xa4"}, {"Uuml", "\xc3\x9c"}, {"Ouml", "\xc3\x96"}, {"Auml", "\xc3\x84"}, {"szlig", "\xc3\x9f"},
    {"ccedil", "\xc3\xa7"}, {"Ccedil", "\xc3\x87"}, {"agrave", "\xc3\xa0"}, {"egrave", "\xc3\xa8"},
    {"igrave", "\xc3\xac"}, {"ograve", "\xc3\xb2"}, {"ugrave", "\xc3\xb9"}, {"acirc", "\xc3\xa2"},
    {"ecirc", "\xc3\xaa"}, {"icirc", "\xc3\xae"}, {"ocirc", "\xc3\xb4"}, {"ucirc", "\xc3\xbb"},
    {"atilde", "\xc3\xa3"}, {"otilde", "\xc3\xb5"}, {"ordf", "\xc2\xaa"}, {"ordm", "\xc2\xba"},
    {"shy", "\xc2\xad"}, {"zwj", "\xe2\x80\x8d"}, {"zwnj", "\xe2\x80\x8c"}, {"lrm", "\xe2\x80\x8e"}, {"rlm", "\xe2\x80\x8f"},
    {"thinsp", "\xe2\x80\x89"}, {"ensp", "\xe2\x80\x82"}, {"emsp", "\xe2\x80\x83"}, {"hearts", "\xe2\x99\xa5"},
    {"star", "\xe2\x98\x86"}, {"infin", "\xe2\x88\x9e"}, {"minus", "\xe2\x88\x92"}, {"le", "\xe2\x89\xa4"},
    {"ge", "\xe2\x89\xa5"}, {"ne", "\xe2\x89\xa0"}, {"asymp", "\xe2\x89\x88"}, {"frac12", "\xc2\xbd"},
    {"frac14", "\xc2\xbc"}, {"frac34", "\xc2\xbe"}, {"sup2", "\xc2\xb2"}, {"sup3", "\xc2\xb3"}, {"micro", "\xc2\xb5"},
    {"dagger", "\xe2\x80\xa0"}, {"prime", "\xe2\x80\xb2"}, {"lsaquo", "\xe2\x80\xb9"}, {"rsaquo", "\xe2\x80\xba"},
    {"Tab", "\t"}, {"NewLine", "\n"}, {"colon", ":"}, {"comma", ","}, {"period", "."}, {"sol", "/"},
    {"lpar", "("}, {"rpar", ")"}, {"lbrack", "["}, {"rbrack", "]"}, {"lcub", "{"}, {"rcub", "}"},
    {"excl", "!"}, {"quest", "?"}, {"num", "#"}, {"dollar", "$"}, {"percnt", "%"}, {"ast", "*"},
    {"plus", "+"}, {"equals", "="}, {"verbar", "|"}, {"bsol", "\\"}, {"grave", "`"}, {"lowbar", "_"},
    {NULL, NULL}};

static void put_utf8(sbuf *b, unsigned long c) {
    if (c == 0 || c > 0x10FFFF || (c >= 0xD800 && c <= 0xDFFF)) c = 0xFFFD;
    if (c < 0x80) sb_putc(b, (char)c);
    else if (c < 0x800) { sb_putc(b, (char)(0xC0 | c >> 6)); sb_putc(b, (char)(0x80 | (c & 63))); }
    else if (c < 0x10000) { sb_putc(b, (char)(0xE0 | c >> 12)); sb_putc(b, (char)(0x80 | ((c >> 6) & 63))); sb_putc(b, (char)(0x80 | (c & 63))); }
    else { sb_putc(b, (char)(0xF0 | c >> 18)); sb_putc(b, (char)(0x80 | ((c >> 12) & 63))); sb_putc(b, (char)(0x80 | ((c >> 6) & 63))); sb_putc(b, (char)(0x80 | (c & 63))); }
}

/* decode character references in s[0..n) into b */
static void decode(sbuf *b, const char *s, size_t n, int in_attr) {
    size_t i = 0;
    while (i < n) {
        const char *amp = memchr(s + i, '&', n - i);
        if (!amp) { sb_add(b, s + i, n - i); break; }
        sb_add(b, s + i, (size_t)(amp - s - i));
        i = (size_t)(amp - s);
        const char *p = amp + 1, *e = s + n;
        if (p < e && *p == '#') {
            p++;
            int hex = p < e && (*p == 'x' || *p == 'X');
            if (hex) p++;
            unsigned long v = 0; const char *q = p;
            while (q < e && (hex ? isxdigit((unsigned char)*q) : isdigit((unsigned char)*q)) && q - p < 8) {
                v = v * (hex ? 16 : 10) + (unsigned long)(isdigit((unsigned char)*q) ? *q - '0' : (tolower((unsigned char)*q) - 'a' + 10));
                q++;
            }
            if (q == p) { sb_putc(b, '&'); i++; continue; }
            if (q < e && *q == ';') q++;
            put_utf8(b, v);
            i = (size_t)(q - s);
            continue;
        }
        const char *q = p;
        while (q < e && isalnum((unsigned char)*q) && q - p < 32) q++;
        size_t nl = (size_t)(q - p);
        int done = 0;
        if (nl) {
            for (int k = 0; ENT[k].n; k++) {
                if (strlen(ENT[k].n) == nl && !memcmp(ENT[k].n, p, nl)) {
                    int semi = q < e && *q == ';';
                    if (!semi && in_attr && q < e && (*q == '=' || isalnum((unsigned char)*q))) break;
                    sb_puts(b, ENT[k].v);
                    i = (size_t)(q - s) + (semi ? 1 : 0);
                    done = 1;
                    break;
                }
            }
        }
        if (!done) { sb_putc(b, '&'); i++; }
    }
}

static int is_in(const char *t, const char *const *set) {
    for (int i = 0; set[i]; i++) if (!strcmp(t, set[i])) return 1;
    return 0;
}
static const char *const VOID[] = {"area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "param", "source", "track", "wbr", "keygen", NULL};
static const char *const RAW[] = {"script", "style", "xmp", "iframe", "noembed", "noframes", "noscript", NULL};
static const char *const RCDATA[] = {"textarea", "title", NULL};
static const char *const HEADY[] = {"meta", "link", "title", "script", "style", "base", "noscript", "template", NULL};
static const char *const PCLOSE[] = {"address", "article", "aside", "blockquote", "center", "details", "dialog", "dir", "div", "dl",
    "fieldset", "figcaption", "figure", "footer", "form", "h1", "h2", "h3", "h4", "h5", "h6", "header", "hgroup", "hr", "main",
    "menu", "nav", "ol", "p", "pre", "section", "summary", "table", "ul", "li", "dd", "dt", "listing", "search", NULL};
static const char *const SCOPE[] = {"applet", "caption", "html", "table", "td", "th", "marquee", "object", "template", "button", NULL};

static const char *cur(tb *t) { return t->depth ? t->stk[t->depth - 1] : ""; }
static int cur_ns(tb *t) { return t->depth ? t->ns_[t->depth - 1] : 0; }

static void push(tb *t, const char *tag, size_t tl, const char **a, size_t *al, int na, int ns) {
    t->k->open(t->k->ud, tag, tl, a, al, na, ns);
    if (t->depth < MAXD) { t->stk[t->depth] = xstrndup(tag, tl); t->ns_[t->depth] = ns; }
    t->depth++;
}
static void pop(tb *t) {
    if (!t->depth) return;
    t->depth--;
    if (t->depth < MAXD) free(t->stk[t->depth]);
    t->k->close(t->k->ud);
}
static int in_stack(tb *t, const char *tag, const char *const *stop) {
    for (int i = t->depth - 1; i >= 0 && i < MAXD; i--) {
        if (!strcmp(t->stk[i], tag)) return i;
        if (stop && is_in(t->stk[i], stop)) return -1;
    }
    return -1;
}
static void pop_to(tb *t, int idx) { while (t->depth > idx) pop(t); }

static void ensure_html(tb *t) {
    if (t->frag || t->have_html) return;
    t->have_html = 1;
    push(t, "html", 4, NULL, NULL, 0, 0);
}
static void ensure_body(tb *t) {
    if (t->frag || t->have_body) return;
    ensure_html(t);
    if (t->head_open) { pop_to(t, in_stack(t, "head", NULL)); t->head_open = 0; }
    if (!t->have_head) { t->have_head = 1; push(t, "head", 4, NULL, NULL, 0, 0); pop(t); }
    t->have_body = 1;
    push(t, "body", 4, NULL, NULL, 0, 0);
}

static void text(tb *t, const char *s, size_t n) {
    if (!n) return;
    if (!t->frag && !t->have_body) {
        size_t i = 0;
        while (i < n && (s[i] == ' ' || s[i] == '\n' || s[i] == '\t' || s[i] == '\r' || s[i] == '\f')) i++;
        if (t->head_open && i) t->k->text(t->k->ud, s, i);
        if (i == n) return;
        s += i; n -= i;
        ensure_body(t);
    }
    t->k->text(t->k->ud, s, n);
}

static void start_tag(tb *t, char *tag, size_t tl, const char **a, size_t *al, int na, int selfclose) {
    int ns = cur_ns(t);
    if (!ns && !strcmp(tag, "svg")) ns = 1;
    else if (!ns && !strcmp(tag, "math")) ns = 2;
    if (ns && (!strcmp(cur(t), "foreignObject") || !strcmp(cur(t), "desc") || !strcmp(cur(t), "title")) && cur_ns(t) == 1) ns = 0;
    if (!ns) for (size_t i = 0; i < tl; i++) tag[i] = (char)tolower((unsigned char)tag[i]);
    if (ns) {
        ensure_body(t);
        push(t, tag, tl, a, al, na, ns);
        if (selfclose) pop(t);
        return;
    }
    if (!t->frag) {
        if (!strcmp(tag, "html")) { if (!t->have_html) { t->have_html = 1; push(t, "html", 4, a, al, na, 0); } return; }
        if (!strcmp(tag, "head")) {
            ensure_html(t);
            if (!t->have_head && !t->have_body) { t->have_head = 1; t->head_open = 1; push(t, "head", 4, a, al, na, 0); }
            return;
        }
        if (!strcmp(tag, "body")) {
            if (t->have_body) return;
            ensure_html(t);
            if (t->head_open) { pop_to(t, in_stack(t, "head", NULL)); t->head_open = 0; }
            if (!t->have_head) { t->have_head = 1; push(t, "head", 4, NULL, NULL, 0, 0); pop(t); }
            t->have_body = 1;
            push(t, "body", 4, a, al, na, 0);
            return;
        }
        if (!t->have_body && is_in(tag, HEADY)) {
            ensure_html(t);
            if (!t->have_head) { t->have_head = 1; t->head_open = 1; push(t, "head", 4, NULL, NULL, 0, 0); }
        } else ensure_body(t);
    }
    /* implied end tags */
    if (is_in(tag, PCLOSE)) { int i = in_stack(t, "p", SCOPE); if (i >= 0) pop_to(t, i); }
    if (tag[0] == 'h' && tag[1] >= '1' && tag[1] <= '6' && !tag[2]) {
        const char *c = cur(t);
        if (c[0] == 'h' && c[1] >= '1' && c[1] <= '6' && !c[2]) pop(t);
    }
    if (!strcmp(tag, "li")) { static const char *const st[] = {"ul", "ol", "menu", "table", "body", NULL}; int i = in_stack(t, "li", st); if (i >= 0) pop_to(t, i); }
    if (!strcmp(tag, "dd") || !strcmp(tag, "dt")) {
        static const char *const st[] = {"dl", "table", "body", NULL};
        int i = in_stack(t, "dd", st), j = in_stack(t, "dt", st);
        if (j > i) i = j;
        if (i >= 0) pop_to(t, i);
    }
    if (!strcmp(tag, "option") && !strcmp(cur(t), "option")) pop(t);
    if (!strcmp(tag, "optgroup")) { if (!strcmp(cur(t), "option")) pop(t); if (!strcmp(cur(t), "optgroup")) pop(t); }
    if (!strcmp(tag, "select")) { int i = in_stack(t, "select", NULL); if (i >= 0) { pop_to(t, i); return; } }
    if (!strcmp(tag, "a")) { static const char *const st[] = {"table", "td", "th", "body", NULL}; int i = in_stack(t, "a", st); if (i >= 0) pop_to(t, i); }
    if (!strcmp(tag, "button")) { int i = in_stack(t, "button", NULL); if (i >= 0) pop_to(t, i); }
    if (!strcmp(tag, "form") && in_stack(t, "form", NULL) >= 0) return;
    static const char *const TST[] = {"table", "template", "html", NULL};
    if (!strcmp(tag, "tr") || !strcmp(tag, "tbody") || !strcmp(tag, "thead") || !strcmp(tag, "tfoot") || !strcmp(tag, "td") || !strcmp(tag, "th") || !strcmp(tag, "caption") || !strcmp(tag, "colgroup")) {
        if (in_stack(t, "table", NULL) >= 0 || t->frag) {
            int is_cell = !strcmp(tag, "td") || !strcmp(tag, "th");
            int is_row = !strcmp(tag, "tr");
            int is_sect = !is_cell && !is_row;
            if (is_sect || is_row || is_cell) {
                /* close open cells / rows as needed */
                int c1 = in_stack(t, "td", TST), c2 = in_stack(t, "th", TST);
                int ci = c1 > c2 ? c1 : c2;
                if (ci >= 0) pop_to(t, ci);
                if (!is_cell) { int r = in_stack(t, "tr", TST); if (r >= 0) pop_to(t, r); }
                if (is_sect) {
                    int s1 = in_stack(t, "tbody", TST), s2 = in_stack(t, "thead", TST), s3 = in_stack(t, "tfoot", TST);
                    int si = s1 > s2 ? s1 : s2; if (s3 > si) si = s3;
                    if (si >= 0) pop_to(t, si);
                }
            }
            if ((is_row || is_cell) && !strcmp(cur(t), "table")) push(t, "tbody", 5, NULL, NULL, 0, 0);
            if (is_cell && strcmp(cur(t), "tr")) push(t, "tr", 2, NULL, NULL, 0, 0);
        }
    }
    push(t, tag, tl, a, al, na, 0);
    if (is_in(tag, VOID)) pop(t);
}

static void end_tag(tb *t, char *tag, size_t tl) {
    int ns = cur_ns(t);
    if (!ns) for (size_t i = 0; i < tl; i++) tag[i] = (char)tolower((unsigned char)tag[i]);
    if (!t->frag) {
        if (!strcmp(tag, "head")) { if (t->head_open) { pop_to(t, in_stack(t, "head", NULL)); t->head_open = 0; } return; }
        if (!strcmp(tag, "body") || !strcmp(tag, "html")) return;
    }
    if (!strcmp(tag, "br")) { start_tag(t, tag, tl, NULL, NULL, 0, 0); return; }
    for (int i = t->depth - 1; i >= 0 && i < MAXD; i--) {
        if (ns ? !strcasecmp(t->stk[i], tag) : !strcmp(t->stk[i], tag)) { pop_to(t, i); return; }
        if (!ns && (!strcmp(t->stk[i], "body") || !strcmp(t->stk[i], "html") || !strcmp(t->stk[i], "table") || !strcmp(t->stk[i], "template")) && strcmp(tag, t->stk[i])) {
            /* do not cross table/template/body boundaries for unmatched end tags */
            if (!strcmp(tag, "table") || !strcmp(tag, "template")) continue;
            return;
        }
    }
}

void html_parse(const char *s, size_t n, const char *fragment_ctx, html_sink *k) {
    tb t; memset(&t, 0, sizeof t);
    t.k = k;
    t.frag = fragment_ctx != NULL;
    if (t.frag && (!strcmp(fragment_ctx, "svg"))) { t.stk[0] = xstrdup("svg"); t.ns_[0] = 1; t.depth = 0; }
    sbuf tmp = {0}, names = {0};
    size_t i = 0;
    const char *raw_end_for = NULL; int rcdata = 0;
    if (t.frag && fragment_ctx && (is_in(fragment_ctx, RAW) || is_in(fragment_ctx, RCDATA))) {
        sb_reset(&tmp);
        if (is_in(fragment_ctx, RCDATA)) decode(&tmp, s, n, 0); else sb_add(&tmp, s, n);
        text(&t, tmp.p ? tmp.p : "", tmp.n);
        sb_free(&tmp);
        return;
    }
    while (i < n) {
        if (raw_end_for) {
            size_t rl = strlen(raw_end_for), j = i;
            const char *end = NULL;
            while (j + 2 + rl <= n) {
                const char *lt = memchr(s + j, '<', n - j);
                if (!lt || (size_t)(lt - s) + 2 + rl > n) break;
                if (lt[1] == '/' && !strncasecmp(lt + 2, raw_end_for, rl)) {
                    char c = (size_t)(lt - s) + 2 + rl < n ? lt[2 + rl] : '>';
                    if (c == '>' || c == '/' || isspace((unsigned char)c)) { end = lt; break; }
                }
                j = (size_t)(lt - s) + 1;
            }
            size_t tl = end ? (size_t)(end - s) - i : n - i;
            if (rcdata) { sb_reset(&tmp); decode(&tmp, s + i, tl, 0); t.k->text(t.k->ud, tmp.p ? tmp.p : "", tmp.n); }
            else if (tl) t.k->text(t.k->ud, s + i, tl);
            i += tl;
            if (end) {
                const char *gt = memchr(end, '>', n - (size_t)(end - s));
                i = gt ? (size_t)(gt - s) + 1 : n;
                pop(&t);
            }
            raw_end_for = NULL; rcdata = 0;
            continue;
        }
        const char *lt = memchr(s + i, '<', n - i);
        size_t tl = lt ? (size_t)(lt - s) - i : n - i;
        if (tl) {
            sb_reset(&tmp);
            decode(&tmp, s + i, tl, 0);
            /* drop NULs */
            text(&t, tmp.p ? tmp.p : "", tmp.n);
            i += tl;
            continue;
        }
        /* at '<' */
        const char *p = s + i + 1, *e = s + n;
        if (p < e && *p == '!') {
            if (p + 2 < e && p[1] == '-' && p[2] == '-') {
                const char *c = p + 3, *end = NULL;
                for (const char *q = c; q + 2 < e; q++) if (q[0] == '-' && q[1] == '-' && q[2] == '>') { end = q; break; }
                size_t cl = end ? (size_t)(end - c) : (size_t)(e - c);
                if (t.frag || t.have_html || 1) t.k->comment(t.k->ud, c, cl);
                i = end ? (size_t)(end - s) + 3 : n;
                continue;
            }
            if (p + 7 < e && !strncasecmp(p + 1, "[CDATA[", 7)) {
                const char *c = p + 8, *end = NULL;
                for (const char *q = c; q + 2 < e; q++) if (q[0] == ']' && q[1] == ']' && q[2] == '>') { end = q; break; }
                size_t cl = end ? (size_t)(end - c) : (size_t)(e - c);
                text(&t, c, cl);
                i = end ? (size_t)(end - s) + 3 : n;
                continue;
            }
            const char *gt = memchr(p, '>', (size_t)(e - p));
            size_t dl = gt ? (size_t)(gt - p - 1) : (size_t)(e - p - 1);
            if (dl >= 7 && !strncasecmp(p + 1, "doctype", 7)) {
                const char *dn = p + 8; while (dn < p + 1 + dl && isspace((unsigned char)*dn)) dn++;
                size_t nl = 0; while (dn + nl < p + 1 + dl && !isspace((unsigned char)dn[nl])) nl++;
                t.k->doctype(t.k->ud, dn, nl);
            } else t.k->comment(t.k->ud, p + 1, dl);
            i = gt ? (size_t)(gt - s) + 1 : n;
            continue;
        }
        if (p < e && *p == '?') {
            const char *gt = memchr(p, '>', (size_t)(e - p));
            t.k->comment(t.k->ud, p, gt ? (size_t)(gt - p) : (size_t)(e - p));
            i = gt ? (size_t)(gt - s) + 1 : n;
            continue;
        }
        int endt = p < e && *p == '/';
        if (endt) p++;
        if (p >= e || !isalpha((unsigned char)*p)) {
            if (endt && p < e && *p == '>') { i = (size_t)(p - s) + 1; continue; }
            text(&t, "<", 1);
            i++;
            continue;
        }
        const char *nm = p;
        while (p < e && !isspace((unsigned char)*p) && *p != '/' && *p != '>') p++;
        size_t nml = (size_t)(p - nm);
        char *tag = xstrndup(nm, nml);
        /* attributes */
        const char *an[128]; size_t anl[128]; int na = 0;
        size_t aoff[128], alen[128];
        sb_reset(&names);
        int selfclose = 0;
        while (p < e && *p != '>') {
            if (isspace((unsigned char)*p)) { p++; continue; }
            if (*p == '/') { if (p + 1 < e && p[1] == '>') selfclose = 1; p++; continue; }
            const char *a = p;
            while (p < e && !isspace((unsigned char)*p) && *p != '/' && *p != '>' && (*p != '=' || p == a)) p++;
            size_t al = (size_t)(p - a);
            while (p < e && isspace((unsigned char)*p)) p++;
            const char *v = NULL; size_t vl = 0;
            if (p < e && *p == '=') {
                p++;
                while (p < e && isspace((unsigned char)*p)) p++;
                if (p < e && (*p == '"' || *p == '\'')) {
                    char q = *p++;
                    v = p;
                    const char *qe = memchr(p, q, (size_t)(e - p));
                    vl = qe ? (size_t)(qe - p) : (size_t)(e - p);
                    p = qe ? qe + 1 : e;
                } else {
                    v = p;
                    while (p < e && !isspace((unsigned char)*p) && *p != '>') p++;
                    vl = (size_t)(p - v);
                }
            }
            if (endt || na >= 63) continue;
            /* duplicate attribute: first wins */
            int dup = 0;
            for (int q = 0; q < na; q++) if (alen[2 * q] == al && !strncasecmp(names.p + aoff[2 * q], a, al)) dup = 1;
            if (dup) continue;
            aoff[2 * na] = names.n; alen[2 * na] = al;
            int foreign = cur_ns(&t) || !strcasecmp(tag, "svg") || !strcasecmp(tag, "math");
            for (size_t q = 0; q < al; q++) sb_putc(&names, foreign ? a[q] : (char)tolower((unsigned char)a[q]));
            aoff[2 * na + 1] = names.n;
            if (v) decode(&names, v, vl, 1);
            alen[2 * na + 1] = names.n - aoff[2 * na + 1];
            na++;
        }
        i = p < e ? (size_t)(p - s) + 1 : n;
        for (int q = 0; q < 2 * na; q++) { an[q] = names.p + aoff[q]; anl[q] = alen[q]; }
        if (endt) end_tag(&t, tag, nml);
        else {
            start_tag(&t, tag, nml, an, anl, na, selfclose);
            if (!cur_ns(&t) && !strcmp(cur(&t), tag)) {
                if (is_in(tag, RAW)) raw_end_for = t.stk[t.depth - 1];
                else if (is_in(tag, RCDATA)) { raw_end_for = t.stk[t.depth - 1]; rcdata = 1; }
                else if (!strcmp(tag, "plaintext")) { text(&t, s + i, n - i); i = n; }
            }
        }
        free(tag);
    }
    if (!t.frag) ensure_body(&t);
    while (t.depth) pop(&t);
    sb_free(&tmp); sb_free(&names);
}
