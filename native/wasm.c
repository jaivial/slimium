/* slimium-native WebAssembly runtime (see wasm.h). Three parts: module decoder + validator,
 * function compiler (type-checks a body and emits word code with resolved branch targets and
 * stack heights), and the interpreter loop. */
#include "wasm.h"
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "wasm.c assumes a little-endian host"
#endif

int (*wa_host_call)(wa_func *f, uint64_t *args);
int (*wa_interrupt)(void);

/* ======================= module representation ======================= */
typedef struct { uint8_t type, mut; uint32_t init, initlen; } wa_globdef;    /* init: offset of the const expr */
typedef struct { uint8_t type; uint32_t min, max; } wa_tabdef;
typedef struct { uint32_t min, max; } wa_memdef;
typedef struct { uint8_t mode, type; uint32_t table, off, offlen, n; uint32_t *f; } wa_elem;   /* f[i] = funcidx or NONE */
typedef struct { uint8_t mode; uint32_t off, offlen, data, len; } wa_data;
typedef struct { uint32_t name, nl, data, dl; } wa_custom;
typedef struct wa_code { uint32_t nlocals, maxh, len; uint32_t *code; } wa_code;
enum { SEG_ACTIVE, SEG_PASSIVE, SEG_DECLARATIVE };
#define NONE UINT32_MAX

struct wa_module {
    int refs;
    uint8_t *b; size_t n;
    uint32_t ntypes; wa_functype *types;
    uint32_t nimports; wa_import *imports;
    uint32_t nfuncs, nimpfuncs; uint32_t *ftype;          /* type index per function */
    uint32_t *body, *bodylen;                             /* per defined function: offset of locals decl */
    wa_code **code;                                       /* lazily compiled */
    uint32_t ntables, nimptables; wa_tabdef *tables;
    uint32_t nmems, nimpmems; wa_memdef *mems;
    uint32_t nglobals, nimpglobals; wa_globdef *globals;
    uint32_t nexports; wa_export *exports;
    uint32_t start;
    uint32_t nelems; wa_elem *elems;
    uint32_t ndatas, datacount; int has_datacount; wa_data *datas;
    uint32_t ncustom; wa_custom *custom;
};

static size_t code_bytes;
size_t wa_code_bytes(void) { return code_bytes; }

/* ======================= reader ======================= */
typedef struct { const uint8_t *b, *p, *e; char *err; size_t errlen; int bad; } rd;
static int fail(rd *r, const char *fmt, ...) {
    if (!r->bad) {
        r->bad = 1;
        if (r->err && r->errlen) {
            va_list ap; va_start(ap, fmt);
            int k = snprintf(r->err, r->errlen, "@+%ld: ", (long)(r->p - r->b));
            if (k > 0 && (size_t)k < r->errlen) vsnprintf(r->err + k, r->errlen - (size_t)k, fmt, ap);
            va_end(ap);
        }
    }
    r->p = r->e;
    return 0;
}
static uint8_t u8(rd *r) { if (r->p >= r->e) { fail(r, "unexpected end"); return 0; } return *r->p++; }
static uint64_t leb_u(rd *r, int bits) {
    uint64_t v = 0; int s = 0;
    for (;;) {
        if (r->p >= r->e) { fail(r, "unexpected end"); return 0; }
        uint8_t c = *r->p++;
        if (s + 7 > bits && (c & 0x7f) >> (bits - s)) { fail(r, "integer too large"); return 0; }
        v |= (uint64_t)(c & 0x7f) << s; s += 7;
        if (!(c & 0x80)) return v;
        if (s >= bits) { fail(r, "integer representation too long"); return 0; }
    }
}
static int64_t leb_s(rd *r, int bits) {
    uint64_t v = 0; int s = 0; uint8_t c;
    for (;;) {
        if (r->p >= r->e) { fail(r, "unexpected end"); return 0; }
        c = *r->p++;
        v |= (uint64_t)(c & 0x7f) << s;
        s += 7;
        if (s >= bits) {   /* last byte allowed: the unused high bits must repeat the sign bit */
            if (c & 0x80) { fail(r, "integer representation too long"); return 0; }
            int used = bits - (s - 7);
            if (used < 7) {
                uint8_t hi = (uint8_t)((c & 0x7f) >> (used - 1)), all = (uint8_t)((1u << (8 - used)) - 1);
                if (hi != 0 && hi != all) { fail(r, "integer too large"); return 0; }
            }
            break;
        }
        if (!(c & 0x80)) break;
    }
    if (s < 64 && (c & 0x40)) v |= ~(uint64_t)0 << s;
    return (int64_t)v;
}
static uint32_t u32(rd *r) { return (uint32_t)leb_u(r, 32); }
static int utf8_ok(const uint8_t *s, uint32_t n) {
    for (uint32_t i = 0; i < n;) {
        uint8_t c = s[i];
        if (c < 0x80) { i++; continue; }
        uint32_t k, cp;
        if ((c & 0xe0) == 0xc0) { k = 1; cp = c & 0x1f; } else if ((c & 0xf0) == 0xe0) { k = 2; cp = c & 0x0f; } else if ((c & 0xf8) == 0xf0) { k = 3; cp = c & 7; } else return 0;
        if (i + k >= n) return 0;
        for (uint32_t j = 1; j <= k; j++) { if ((s[i + j] & 0xc0) != 0x80) return 0; cp = cp << 6 | (s[i + j] & 0x3f); }
        if ((k == 1 && cp < 0x80) || (k == 2 && cp < 0x800) || (k == 3 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp < 0xe000)) return 0;
        i += k + 1;
    }
    return 1;
}
static const char *name(rd *r, uint32_t *len) {
    uint32_t n = u32(r);
    if (r->bad) return "";
    if ((size_t)(r->e - r->p) < n) { fail(r, "unexpected end (name)"); return ""; }
    const char *s = (const char *)r->p;
    if (!utf8_ok(r->p, n)) { fail(r, "malformed UTF-8 encoding"); return ""; }
    r->p += n; *len = n;
    return s;
}
static int valtype_ok(uint8_t t) { return t == WA_I32 || t == WA_I64 || t == WA_F32 || t == WA_F64 || t == WA_FUNCREF; }
static uint8_t valtype(rd *r) {
    uint8_t t = u8(r);
    if (t == WA_EXTERNREF) { fail(r, "externref is not supported by slimium-native"); return 0; }
    if (t == 0x7b) { fail(r, "SIMD (v128) is not supported by slimium-native"); return 0; }
    if (!valtype_ok(t)) fail(r, "invalid value type 0x%x", t);
    return t;
}
static void limits(rd *r, uint32_t *min, uint32_t *max, uint32_t cap, const char *what) {
    uint8_t f = u8(r);
    if (f > 1) { if (f == 3 || f == 2) fail(r, "shared/threads %s is not supported", what); else if (f >= 4) fail(r, "memory64 / unknown limits flag 0x%x", f); else fail(r, "malformed limits flags"); return; }
    *min = u32(r); *max = f ? u32(r) : WA_NOMAX;
    if (r->bad) return;
    if (*min > cap) { fail(r, "%s size must be at most %u", what, cap); return; }
    if (f && *max > cap) { fail(r, "%s size must be at most %u", what, cap); return; }
    if (f && *max < *min) fail(r, "size minimum must not be greater than maximum");
}

void wa_module_unref(wa_module *m) {
    if (!m || --m->refs > 0) return;
    for (uint32_t i = 0; i + m->nimpfuncs < m->nfuncs; i++) if (m->code && m->code[i]) { code_bytes -= m->code[i]->len * 4; free(m->code[i]->code); free(m->code[i]); }
    for (uint32_t i = 0; i < m->nelems; i++) free(m->elems[i].f);
    free(m->code); free(m->types); free(m->imports); free(m->ftype); free(m->body); free(m->bodylen);
    free(m->tables); free(m->mems); free(m->globals); free(m->exports); free(m->elems); free(m->datas); free(m->custom);
    free(m->b); free(m);
}
uint32_t wa_nimports(const wa_module *m) { return m->nimports; }
const wa_import *wa_import_at(const wa_module *m, uint32_t i) { return &m->imports[i]; }
uint32_t wa_nexports(const wa_module *m) { return m->nexports; }
const wa_export *wa_export_at(const wa_module *m, uint32_t i) { return &m->exports[i]; }
const wa_functype *wa_type_at(const wa_module *m, uint32_t t) { return &m->types[t]; }
const wa_functype *wa_functype_of(const wa_module *m, uint32_t f) { return &m->types[m->ftype[f]]; }
void wa_table_type(const wa_module *m, uint32_t i, uint8_t *t, uint32_t *mn, uint32_t *mx) { *t = m->tables[i].type; *mn = m->tables[i].min; *mx = m->tables[i].max; }
void wa_memory_type(const wa_module *m, uint32_t i, uint32_t *mn, uint32_t *mx) { *mn = m->mems[i].min; *mx = m->mems[i].max; }
void wa_global_type(const wa_module *m, uint32_t i, uint8_t *t, uint8_t *mut) { *t = m->globals[i].type; *mut = m->globals[i].mut; }
uint32_t wa_ncustom(const wa_module *m) { return m->ncustom; }
void wa_custom_at(const wa_module *m, uint32_t i, const char **nm, uint32_t *nl, const uint8_t **d, uint32_t *dl) {
    *nm = (const char *)m->b + m->custom[i].name; *nl = m->custom[i].nl; *d = m->b + m->custom[i].data; *dl = m->custom[i].dl;
}
int wa_type_eq(const wa_functype *a, const wa_functype *b) {
    return a == b || (a->np == b->np && a->nr == b->nr && !memcmp(a->p, b->p, a->np) && !memcmp(a->r, b->r, a->nr));
}

static void *grow(void *p, uint32_t n, size_t sz) { return realloc(p, (n ? n : 1) * sz); }

/* constant expression: validates and returns its type (0 on error). Allowed: *.const, ref.null,
 * ref.func, global.get of an immutable global (imported, or defined earlier), i32/i64 add/sub/mul. */
static uint8_t const_expr(rd *r, wa_module *m, uint32_t nglob_visible, uint32_t *off, uint32_t *len) {
    uint8_t st[64]; int h = 0;
    *off = (uint32_t)(r->p - r->b);
    for (;;) {
        uint8_t op = u8(r);
        if (r->bad) return 0;
        if (op == 0x0b) break;
        if (h >= 63) { fail(r, "constant expression too complex"); return 0; }
        switch (op) {
        case 0x41: leb_s(r, 32); st[h++] = WA_I32; break;
        case 0x42: leb_s(r, 64); st[h++] = WA_I64; break;
        case 0x43: if (r->e - r->p < 4) return fail(r, "unexpected end"); r->p += 4; st[h++] = WA_F32; break;
        case 0x44: if (r->e - r->p < 8) return fail(r, "unexpected end"); r->p += 8; st[h++] = WA_F64; break;
        case 0xd0: { uint8_t t = u8(r); if (t != WA_FUNCREF) return fail(r, t == WA_EXTERNREF ? "externref is not supported by slimium-native" : "malformed reference type"); st[h++] = t; break; }
        case 0xd2: { uint32_t f = u32(r); if (f >= m->nfuncs) return fail(r, "unknown function %u", f); st[h++] = WA_FUNCREF; break; }
        case 0x23: {
            uint32_t g = u32(r);
            if (g >= nglob_visible) return fail(r, "unknown global %u", g);
            if (m->globals[g].mut) return fail(r, "constant expression required");
            st[h++] = m->globals[g].type; break;
        }
        case 0x6a: case 0x6b: case 0x6c: case 0x7c: case 0x7d: case 0x7e: {
            uint8_t t = op < 0x70 ? WA_I32 : WA_I64;
            if (h < 2 || st[h - 1] != t || st[h - 2] != t) return fail(r, "type mismatch");
            h--; break;
        }
        default: return fail(r, "constant expression required");
        }
    }
    if (h != 1) return fail(r, "type mismatch");
    *len = (uint32_t)(r->p - r->b) - *off;
    return st[0];
}

static int compile_body(wa_module *m, uint32_t fi, wa_code *out, char *err, size_t errlen);

wa_module *wa_compile(const uint8_t *src, size_t n, char *err, size_t errlen) {
    if (err && errlen) err[0] = 0;
    wa_module *m = calloc(1, sizeof *m);
    if (!m) return NULL;
    m->refs = 1; m->start = NONE;
    m->b = malloc(n ? n : 1);
    if (!m->b) { free(m); return NULL; }
    memcpy(m->b, src, n); m->n = n;
    rd R = {m->b, m->b, m->b + n, err, errlen, 0}, *r = &R;
    static const uint8_t order[14] = {0, 1, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13, 11, 6}; /* section id -> rank */
    int last = 0;
    uint32_t ncode = NONE;
    if (n < 8 || memcmp(m->b, "\0asm", 4)) { fail(r, "magic header not detected"); goto bad; }
    if (memcmp(m->b + 4, "\1\0\0\0", 4)) { fail(r, "unknown binary version"); goto bad; }
    r->p += 8;
    while (r->p < r->e && !r->bad) {
        uint8_t id = u8(r);
        uint32_t len = u32(r);
        if (r->bad) break;
        if ((size_t)(r->e - r->p) < len) { fail(r, "section size mismatch (unexpected end)"); break; }
        const uint8_t *end = r->p + len;
        rd S = {m->b, r->p, end, err, errlen, 0}, *s = &S;
        if (id > 13) { fail(r, "malformed section id %u", id); break; }
        if (id == 13) { fail(r, "exception handling (tag section) is not supported by slimium-native"); break; }
        if (id != 0) {
            if (order[id] <= last) { fail(r, "unexpected content after last section / junk after last section (section %u out of order)", id); break; }
            last = order[id];
        }
        switch (id) {
        case 0: {
            uint32_t nl; const char *nm = name(s, &nl);
            if (s->bad) break;
            m->custom = grow(m->custom, m->ncustom + 1, sizeof *m->custom);
            m->custom[m->ncustom++] = (wa_custom){(uint32_t)((const uint8_t *)nm - m->b), nl, (uint32_t)(s->p - m->b), (uint32_t)(end - s->p)};
            s->p = end;
            break;
        }
        case 1: {
            uint32_t c = u32(s);
            if (c > 1000000) { fail(s, "too many types"); break; }
            m->types = calloc(c ? c : 1, sizeof *m->types); m->ntypes = c;
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                uint8_t form = u8(s);
                if (form != 0x60) { fail(s, form == 0x4e || form == 0x50 || form == 0x4f || form == 0x5f || form == 0x5e ? "GC types are not supported by slimium-native" : "integer representation too long / malformed function type 0x%x", form); break; }
                wa_functype *t = &m->types[i];
                t->np = u32(s); t->p = s->p;
                for (uint32_t k = 0; k < t->np && !s->bad; k++) valtype(s);
                t->nr = u32(s); t->r = s->p;
                for (uint32_t k = 0; k < t->nr && !s->bad; k++) valtype(s);
            }
            break;
        }
        case 2: {
            uint32_t c = u32(s);
            if (c > 100000) { fail(s, "too many imports"); break; }
            m->imports = calloc(c ? c : 1, sizeof *m->imports); m->nimports = c;
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_import *im = &m->imports[i];
                im->mod = name(s, &im->modlen); im->name = name(s, &im->namelen);
                im->kind = u8(s);
                if (s->bad) break;
                switch (im->kind) {
                case WA_EXT_FUNC:
                    im->idx = u32(s);
                    if (!s->bad && im->idx >= m->ntypes) { fail(s, "unknown type %u", im->idx); break; }
                    m->ftype = grow(m->ftype, m->nfuncs + 1, sizeof *m->ftype);
                    m->ftype[m->nfuncs++] = im->idx; m->nimpfuncs++;
                    break;
                case WA_EXT_TABLE:
                    im->type = u8(s);
                    if (im->type == WA_EXTERNREF) { fail(s, "externref is not supported by slimium-native"); break; }
                    if (im->type != WA_FUNCREF) { fail(s, "malformed reference type"); break; }
                    limits(s, &im->min, &im->max, 10000000, "table");
                    im->idx = m->ntables;
                    m->tables = grow(m->tables, m->ntables + 1, sizeof *m->tables);
                    m->tables[m->ntables++] = (wa_tabdef){im->type, im->min, im->max}; m->nimptables++;
                    break;
                case WA_EXT_MEMORY:
                    limits(s, &im->min, &im->max, 65536, "memory");
                    if (m->nmems) { fail(s, "multiple memories are not supported"); break; }
                    im->idx = m->nmems;
                    m->mems = grow(m->mems, m->nmems + 1, sizeof *m->mems);
                    m->mems[m->nmems++] = (wa_memdef){im->min, im->max}; m->nimpmems++;
                    break;
                case WA_EXT_GLOBAL:
                    im->type = valtype(s); im->mut = u8(s);
                    if (!s->bad && im->mut > 1) { fail(s, "malformed mutability"); break; }
                    im->idx = m->nglobals;
                    m->globals = grow(m->globals, m->nglobals + 1, sizeof *m->globals);
                    m->globals[m->nglobals++] = (wa_globdef){im->type, im->mut, 0, 0}; m->nimpglobals++;
                    break;
                default: fail(s, im->kind == 4 ? "exception handling (tag import) is not supported" : "malformed import kind");
                }
            }
            break;
        }
        case 3: {
            uint32_t c = u32(s);
            if (c > 1000000) { fail(s, "too many functions"); break; }
            m->ftype = grow(m->ftype, m->nfuncs + c, sizeof *m->ftype);
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                uint32_t t = u32(s);
                if (!s->bad && t >= m->ntypes) { fail(s, "unknown type %u", t); break; }
                m->ftype[m->nfuncs++] = t;
            }
            break;
        }
        case 4: {
            uint32_t c = u32(s);
            if (c > 100000) { fail(s, "too many tables"); break; }
            m->tables = grow(m->tables, m->ntables + c, sizeof *m->tables);
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_tabdef *t = &m->tables[m->ntables];
                t->type = u8(s);
                if (t->type == 0x40) { fail(s, "table initializer expressions are not supported"); break; }
                if (t->type == WA_EXTERNREF) { fail(s, "externref is not supported by slimium-native"); break; }
                if (t->type != WA_FUNCREF) { fail(s, "malformed reference type"); break; }
                limits(s, &t->min, &t->max, 10000000, "table");
                m->ntables++;
            }
            break;
        }
        case 5: {
            uint32_t c = u32(s);
            if (!s->bad && c + m->nmems > 1) { fail(s, "multiple memories are not supported"); break; }
            m->mems = grow(m->mems, m->nmems + c, sizeof *m->mems);
            for (uint32_t i = 0; i < c && !s->bad; i++) { limits(s, &m->mems[m->nmems].min, &m->mems[m->nmems].max, 65536, "memory"); m->nmems++; }
            break;
        }
        case 6: {
            uint32_t c = u32(s);
            if (c > 1000000) { fail(s, "too many globals"); break; }
            m->globals = grow(m->globals, m->nglobals + c, sizeof *m->globals);
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_globdef *g = &m->globals[m->nglobals];
                g->type = valtype(s); g->mut = u8(s);
                if (s->bad) break;
                if (g->mut > 1) { fail(s, "malformed mutability"); break; }
                uint8_t t = const_expr(s, m, m->nglobals, &g->init, &g->initlen);
                if (!s->bad && t != g->type) { fail(s, "type mismatch (global initializer)"); break; }
                m->nglobals++;
            }
            break;
        }
        case 7: {
            uint32_t c = u32(s);
            if (c > 1000000) { fail(s, "too many exports"); break; }
            m->exports = calloc(c ? c : 1, sizeof *m->exports); m->nexports = c;
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_export *x = &m->exports[i];
                x->name = name(s, &x->namelen); x->kind = u8(s); x->idx = u32(s);
                if (s->bad) break;
                uint32_t lim = x->kind == 0 ? m->nfuncs : x->kind == 1 ? m->ntables : x->kind == 2 ? m->nmems : x->kind == 3 ? m->nglobals : 0;
                if (x->kind > 3) { fail(s, "malformed export kind"); break; }
                if (x->idx >= lim) { fail(s, "unknown %s %u", x->kind == 0 ? "function" : x->kind == 1 ? "table" : x->kind == 2 ? "memory" : "global", x->idx); break; }
                for (uint32_t k = 0; k < i; k++)
                    if (m->exports[k].namelen == x->namelen && !memcmp(m->exports[k].name, x->name, x->namelen)) { fail(s, "duplicate export name"); break; }
            }
            break;
        }
        case 8: {
            m->start = u32(s);
            if (s->bad) break;
            if (m->start >= m->nfuncs) { fail(s, "unknown function %u", m->start); break; }
            const wa_functype *t = &m->types[m->ftype[m->start]];
            if (t->np || t->nr) fail(s, "start function must have type [] -> []");
            break;
        }
        case 9: {
            uint32_t c = u32(s);
            if (c > 1000000) { fail(s, "too many element segments"); break; }
            m->elems = calloc(c ? c : 1, sizeof *m->elems); m->nelems = c;
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_elem *e = &m->elems[i];
                uint32_t fl = u32(s);
                if (s->bad) break;
                if (fl > 7) { fail(s, "malformed elements segment kind"); break; }
                e->type = WA_FUNCREF;
                e->mode = (fl & 1) ? ((fl & 2) ? SEG_DECLARATIVE : SEG_PASSIVE) : SEG_ACTIVE;
                if (e->mode == SEG_ACTIVE) {
                    e->table = (fl & 2) ? u32(s) : 0;
                    if (!s->bad && e->table >= m->ntables) { fail(s, "unknown table %u", e->table); break; }
                    uint8_t t = const_expr(s, m, m->nimpglobals, &e->off, &e->offlen);
                    if (!s->bad && t != WA_I32) { fail(s, "type mismatch (element offset)"); break; }
                }
                if (fl & 3) {   /* elemkind or reftype */
                    uint8_t k = u8(s);
                    if (s->bad) break;
                    if (fl & 4) { if (k != WA_FUNCREF) { fail(s, k == WA_EXTERNREF ? "externref is not supported by slimium-native" : "malformed reference type"); break; } }
                    else if (k != 0) { fail(s, "malformed element kind"); break; }
                }
                e->n = u32(s);
                if (s->bad) break;
                if (e->n > (uint32_t)(end - s->p)) { fail(s, "unexpected end (element segment)"); break; }
                e->f = malloc((e->n ? e->n : 1) * sizeof *e->f);
                for (uint32_t k = 0; k < e->n && !s->bad; k++) {
                    if (!(fl & 4)) {
                        e->f[k] = u32(s);
                        if (!s->bad && e->f[k] >= m->nfuncs) fail(s, "unknown function %u", e->f[k]);
                        continue;
                    }
                    uint8_t op = u8(s);
                    if (op == 0xd2) { e->f[k] = u32(s); if (!s->bad && e->f[k] >= m->nfuncs) { fail(s, "unknown function %u", e->f[k]); break; } }
                    else if (op == 0xd0) { if (u8(s) != WA_FUNCREF && !s->bad) { fail(s, "type mismatch"); break; } e->f[k] = NONE; }
                    else { fail(s, op == 0x23 ? "global.get in element expressions is not supported" : "constant expression required"); break; }
                    if (u8(s) != 0x0b && !s->bad) fail(s, "constant expression required");
                }
                if (!s->bad && e->mode == SEG_ACTIVE && m->tables[e->table].type != e->type) fail(s, "type mismatch (element segment)");
            }
            break;
        }
        case 12:
            m->datacount = u32(s); m->has_datacount = 1;
            break;
        case 10: {
            ncode = u32(s);
            if (s->bad) break;
            if (ncode != m->nfuncs - m->nimpfuncs) { fail(s, "function and code section have inconsistent lengths"); break; }
            m->body = calloc(ncode ? ncode : 1, sizeof *m->body);
            m->bodylen = calloc(ncode ? ncode : 1, sizeof *m->bodylen);
            m->code = calloc(ncode ? ncode : 1, sizeof *m->code);
            for (uint32_t i = 0; i < ncode && !s->bad; i++) {
                uint32_t sz = u32(s);
                if (s->bad) break;
                if ((size_t)(end - s->p) < sz) { fail(s, "unexpected end (function body)"); break; }
                m->body[i] = (uint32_t)(s->p - m->b); m->bodylen[i] = sz;
                s->p += sz;
            }
            break;
        }
        case 11: {
            uint32_t c = u32(s);
            if (s->bad) break;
            if (m->has_datacount && c != m->datacount) { fail(s, "data count and data section have inconsistent lengths"); break; }
            if (c > 1000000) { fail(s, "too many data segments"); break; }
            m->datas = calloc(c ? c : 1, sizeof *m->datas); m->ndatas = c;
            for (uint32_t i = 0; i < c && !s->bad; i++) {
                wa_data *d = &m->datas[i];
                uint32_t fl = u32(s);
                if (s->bad) break;
                if (fl > 2) { fail(s, "malformed data segment kind"); break; }
                d->mode = fl == 1 ? SEG_PASSIVE : SEG_ACTIVE;
                if (d->mode == SEG_ACTIVE) {
                    uint32_t mi = fl == 2 ? u32(s) : 0;
                    if (!s->bad && mi >= m->nmems) { fail(s, "unknown memory %u", mi); break; }
                    uint8_t t = const_expr(s, m, m->nimpglobals, &d->off, &d->offlen);
                    if (!s->bad && t != WA_I32) { fail(s, "type mismatch (data offset)"); break; }
                }
                d->len = u32(s);
                if (s->bad) break;
                if ((size_t)(end - s->p) < d->len) { fail(s, "unexpected end of section or function"); break; }
                d->data = (uint32_t)(s->p - m->b); s->p += d->len;
            }
            break;
        }
        }
        if (s->bad) { R.bad = 1; goto bad; }
        if (s->p != end) { r->p = s->p; fail(r, "section size mismatch"); goto bad; }
        r->p = end;
    }
    if (r->bad) goto bad;
    if (ncode == NONE && m->nfuncs > m->nimpfuncs) { fail(r, "function and code section have inconsistent lengths"); goto bad; }
    if (m->has_datacount && !m->datas && m->datacount) { fail(r, "data count and data section have inconsistent lengths"); goto bad; }
    if (!m->code) m->code = calloc(1, sizeof *m->code);
    /* type-check every body now (CompileError is synchronous); code is emitted on first call */
    for (uint32_t i = 0; i + m->nimpfuncs < m->nfuncs; i++)
        if (compile_body(m, i, NULL, err, errlen)) goto bad2;
    return m;
bad:
    if (err && errlen && !err[0]) snprintf(err, errlen, "invalid module");
bad2:
    wa_module_unref(m);
    return NULL;
}

/* ======================= function compiler ======================= */
/* Internal code: one uint32 per opcode followed by its immediates. Numeric, memory, local,
 * global, table, const and ref opcodes keep their wasm byte value; 0xFC-prefixed ones are
 * 0x100 + sub-opcode; branches are rewritten below with absolute targets. */
enum {
    OP_JMP = 0xe0,      /* target                       (branch that needs no stack move) */
    OP_BRM,             /* target, height, arity        (move 'arity' top values to fp+height) */
    OP_BRIF,            /* target */
    OP_BRIFM,           /* target, height, arity */
    OP_BRUNLESS,        /* target                       (if: jump to else/end when zero) */
    OP_BRTABLE,         /* n, (n+1) x (target, height|NONE, arity) */
    OP_RETURN,          /* nresults */
    OP_FC = 0x100,
};
enum { K_BLOCK, K_LOOP, K_IF, K_ELSE, K_FUNC };
typedef struct { uint8_t kind, unreach, dead; uint32_t height, np, nr; const uint8_t *pt, *rt; uint32_t start, patch, elsep; } ctl;
typedef struct {
    wa_module *m; rd *r;
    uint8_t *ts; uint32_t th, tcap;
    ctl *cs; uint32_t cn, ccap;
    uint32_t *code; uint32_t len, cap; int emit, oom;
    uint32_t nlocals, maxh; uint8_t *lt;
} cc;

static const char *tname(uint8_t t) {
    switch (t) { case WA_I32: return "i32"; case WA_I64: return "i64"; case WA_F32: return "f32"; case WA_F64: return "f64"; case WA_FUNCREF: return "funcref"; default: return "?"; }
}
static void push(cc *c, uint8_t t) {
    if (c->th == c->tcap) { c->tcap = c->tcap ? c->tcap * 2 : 64; uint8_t *n = realloc(c->ts, c->tcap); if (!n) { c->oom = 1; fail(c->r, "out of memory"); return; } c->ts = n; }
    c->ts[c->th++] = t;
    if (c->th > c->maxh) c->maxh = c->th;
}
static uint8_t pop(cc *c, uint8_t want) {
    ctl *f = &c->cs[c->cn - 1];
    if (c->th == f->height) {
        if (f->unreach) return want;
        fail(c->r, "type mismatch: expected %s but nothing on stack", want ? tname(want) : "a value");
        return want;
    }
    uint8_t t = c->ts[--c->th];
    if (want && t && t != want) fail(c->r, "type mismatch: expected %s, got %s", tname(want), tname(t));
    return t ? t : want;
}
static int can_emit(cc *c) { ctl *f = &c->cs[c->cn - 1]; return c->emit && !f->unreach && !f->dead; }
static void emit(cc *c, uint32_t w) {
    if (!can_emit(c) || c->oom) return;
    if (c->len == c->cap) { c->cap = c->cap ? c->cap * 2 : 256; uint32_t *n = realloc(c->code, c->cap * 4); if (!n) { c->oom = 1; fail(c->r, "out of memory"); return; } c->code = n; }
    c->code[c->len++] = w;
}
static void set_unreach(cc *c) { ctl *f = &c->cs[c->cn - 1]; c->th = f->height; f->unreach = 1; }
static void push_ctl(cc *c, uint8_t kind, uint32_t np, uint32_t nr, const uint8_t *pt, const uint8_t *rt) {
    for (uint32_t i = np; i-- > 0;) pop(c, pt[i]);
    ctl *cur = &c->cs[c->cn - 1];
    uint8_t dead = cur->dead || cur->unreach;
    if (c->cn == c->ccap) { c->ccap *= 2; ctl *n = realloc(c->cs, c->ccap * sizeof *n); if (!n) { c->oom = 1; fail(c->r, "out of memory"); return; } c->cs = n; }
    c->cs[c->cn++] = (ctl){kind, 0, dead, c->th, np, nr, pt, rt, c->len, NONE, NONE};
    for (uint32_t i = 0; i < np; i++) push(c, pt[i]);
}
static void blocktype(cc *c, uint32_t *np, uint32_t *nr, const uint8_t **pt, const uint8_t **rt) {
    rd *r = c->r;
    if (r->p >= r->e) { fail(r, "unexpected end"); return; }
    uint8_t b = *r->p;
    *np = 0; *nr = 0; *pt = *rt = r->p;
    if (b == 0x40) { r->p++; return; }
    if (valtype_ok(b)) { *nr = 1; r->p++; return; }
    if (b == WA_EXTERNREF || b == 0x7b) { fail(r, b == 0x7b ? "SIMD (v128) is not supported by slimium-native" : "externref is not supported by slimium-native"); return; }
    int64_t x = leb_s(r, 33);
    if (r->bad) return;
    if (x < 0 || (uint64_t)x >= c->m->ntypes) { fail(r, "unknown type %lld", (long long)x); return; }
    const wa_functype *t = &c->m->types[x];
    *np = t->np; *nr = t->nr; *pt = t->p; *rt = t->r;
}
/* label of br depth d: its type (loop: params, else results) */
static ctl *label(cc *c, uint32_t d, uint32_t *n, const uint8_t **ty) {
    if (d >= c->cn) { fail(c->r, "unknown label %u", d); return NULL; }
    ctl *f = &c->cs[c->cn - 1 - d];
    if (f->kind == K_LOOP) { *n = f->np; *ty = f->pt; } else { *n = f->nr; *ty = f->rt; }
    return f;
}
/* branch target word: loops are backward (known), others go on the frame's patch chain */
static void emit_target(cc *c, ctl *f) {
    if (!can_emit(c)) return;
    if (f->kind == K_LOOP) emit(c, f->start);
    else { emit(c, f->patch); if (!c->oom) f->patch = c->len - 1; }
}
static void emit_branch(cc *c, uint32_t d, int cond) {
    uint32_t n; const uint8_t *ty;
    ctl *f = label(c, d, &n, &ty);
    if (!f) return;
    uint32_t cur = c->nlocals + c->th, h = c->nlocals + f->height;
    if (cur - n == h) { emit(c, cond ? OP_BRIF : OP_JMP); emit_target(c, f); }
    else { emit(c, cond ? OP_BRIFM : OP_BRM); emit_target(c, f); emit(c, h); emit(c, n); }
}
static void patch_chain(cc *c, uint32_t pos, uint32_t to) {
    while (pos != NONE && !c->oom) { uint32_t nx = c->code[pos]; c->code[pos] = to; pos = nx; }
}
static void memarg(cc *c, uint32_t natural) {
    uint32_t a = u32(c->r);
    if (a & 0x40) { fail(c->r, "multiple memories are not supported"); return; }
    if (a > natural) { fail(c->r, "alignment must not be larger than natural"); return; }
    uint32_t off = u32(c->r);
    if (!c->m->nmems) { fail(c->r, "unknown memory 0"); return; }
    emit(c, off);
}
/* numeric opcode signature: in1, in2 (0 = none), out */
static int num_sig(uint32_t op, uint8_t *a, uint8_t *b, uint8_t *o) {
    const uint8_t I = WA_I32, L = WA_I64, F = WA_F32, D = WA_F64;
    *b = 0;
#define S(x, y, z) do { *a = x; *b = y; *o = z; return 1; } while (0)
    if (op == 0x45) S(I, 0, I);
    if (op >= 0x46 && op <= 0x4f) S(I, I, I);
    if (op == 0x50) S(L, 0, I);
    if (op >= 0x51 && op <= 0x5a) S(L, L, I);
    if (op >= 0x5b && op <= 0x60) S(F, F, I);
    if (op >= 0x61 && op <= 0x66) S(D, D, I);
    if (op >= 0x67 && op <= 0x69) S(I, 0, I);
    if (op >= 0x6a && op <= 0x78) S(I, I, I);
    if (op >= 0x79 && op <= 0x7b) S(L, 0, L);
    if (op >= 0x7c && op <= 0x8a) S(L, L, L);
    if (op >= 0x8b && op <= 0x91) S(F, 0, F);
    if (op >= 0x92 && op <= 0x98) S(F, F, F);
    if (op >= 0x99 && op <= 0x9f) S(D, 0, D);
    if (op >= 0xa0 && op <= 0xa6) S(D, D, D);
    switch (op) {
    case 0xa7: S(L, 0, I); case 0xa8: case 0xa9: S(F, 0, I); case 0xaa: case 0xab: S(D, 0, I);
    case 0xac: case 0xad: S(I, 0, L); case 0xae: case 0xaf: S(F, 0, L); case 0xb0: case 0xb1: S(D, 0, L);
    case 0xb2: case 0xb3: S(I, 0, F); case 0xb4: case 0xb5: S(L, 0, F); case 0xb6: S(D, 0, F);
    case 0xb7: case 0xb8: S(I, 0, D); case 0xb9: case 0xba: S(L, 0, D); case 0xbb: S(F, 0, D);
    case 0xbc: S(F, 0, I); case 0xbd: S(D, 0, L); case 0xbe: S(I, 0, F); case 0xbf: S(L, 0, D);
    case 0xc0: case 0xc1: S(I, 0, I); case 0xc2: case 0xc3: case 0xc4: S(L, 0, L);
    /* 0xFC 0..7: saturating truncation */
    case OP_FC + 0: case OP_FC + 1: S(F, 0, I); case OP_FC + 2: case OP_FC + 3: S(D, 0, I);
    case OP_FC + 4: case OP_FC + 5: S(F, 0, L); case OP_FC + 6: case OP_FC + 7: S(D, 0, L);
    }
#undef S
    return 0;
}
static const uint8_t mem_natural[23] = {2, 3, 2, 3, 0, 0, 1, 1, 0, 0, 1, 1, 2, 2, 2, 3, 2, 3, 0, 1, 0, 1, 2};
static const uint8_t mem_type[23] = {WA_I32, WA_I64, WA_F32, WA_F64, WA_I32, WA_I32, WA_I32, WA_I32, WA_I64, WA_I64, WA_I64, WA_I64, WA_I64, WA_I64,
                                     WA_I32, WA_I64, WA_F32, WA_F64, WA_I32, WA_I32, WA_I64, WA_I64, WA_I64};

/* type-check body fi (defined-function index); with out != NULL also emit its code */
static int compile_body(wa_module *m, uint32_t fi, wa_code *out, char *err, size_t errlen) {
    const uint8_t *body = m->b + m->body[fi];
    rd R = {m->b, body, body + m->bodylen[fi], err, errlen, 0}, *r = &R;
    const wa_functype *ft = &m->types[m->ftype[fi + m->nimpfuncs]];
    cc C = {0}, *c = &C;
    c->m = m; c->r = r; c->emit = out != NULL;
    c->ccap = 16; c->cs = malloc(c->ccap * sizeof *c->cs);
    if (!c->cs) return 1;
    /* locals */
    uint64_t nl = ft->np;
    uint32_t groups = u32(r);
    const uint8_t *lstart = r->p;
    for (uint32_t g = 0; g < groups && !r->bad; g++) {
        uint32_t k = u32(r); valtype(r);
        nl += k;
        if (nl > 50000) { fail(r, "too many locals"); break; }
    }
    if (!r->bad) {
        c->nlocals = (uint32_t)nl;
        c->lt = malloc(nl ? nl : 1);
        if (!c->lt) { fail(r, "out of memory"); }
        else {
            memcpy(c->lt, ft->p, ft->np);
            rd L = {m->b, lstart, r->e, NULL, 0, 0};
            uint32_t at = ft->np;
            for (uint32_t g = 0; g < groups; g++) { uint32_t k = u32(&L); uint8_t t = u8(&L); memset(c->lt + at, t, k); at += k; }
        }
    }
    c->cs[c->cn++] = (ctl){K_FUNC, 0, 0, 0, 0, ft->nr, NULL, ft->r, 0, NONE, NONE};
    while (!r->bad && c->cn) {
        if (r->p >= r->e) { fail(r, "unexpected end of section or function (END opcode expected)"); break; }
        uint32_t op = *r->p++;
        uint8_t a, b, o;
        if (op == 0xfc) {
            uint32_t sub = u32(r);
            if (r->bad) break;
            if (sub > 17) { fail(r, "illegal opcode 0xfc %u", sub); break; }
            op = OP_FC + sub;
        }
        if (num_sig(op, &a, &b, &o)) {
            if (b) pop(c, b);
            pop(c, a); push(c, o);
            emit(c, op);
            continue;
        }
        if (op >= 0x28 && op <= 0x3e) {
            uint32_t k = op - 0x28;
            emit(c, op);
            memarg(c, mem_natural[k]);
            if (op <= 0x35) { pop(c, WA_I32); push(c, mem_type[k]); }
            else { pop(c, mem_type[k]); pop(c, WA_I32); }
            continue;
        }
        switch (op) {
        case 0x00: emit(c, 0x00); set_unreach(c); break;
        case 0x01: break;
        case 0x02: case 0x03: {
            uint32_t np, nr; const uint8_t *pt, *rt;
            blocktype(c, &np, &nr, &pt, &rt);
            if (!r->bad) push_ctl(c, op == 0x02 ? K_BLOCK : K_LOOP, np, nr, pt, rt);
            break;
        }
        case 0x04: {
            uint32_t np, nr; const uint8_t *pt, *rt;
            blocktype(c, &np, &nr, &pt, &rt);
            pop(c, WA_I32);
            if (r->bad) break;
            push_ctl(c, K_IF, np, nr, pt, rt);
            if (can_emit(c)) { emit(c, OP_BRUNLESS); emit(c, NONE); if (!c->oom) c->cs[c->cn - 1].elsep = c->len - 1; }
            break;
        }
        case 0x05: {
            ctl *f = &c->cs[c->cn - 1];
            if (f->kind != K_IF) { fail(r, "else without matching if"); break; }
            for (uint32_t i = f->nr; i-- > 0;) pop(c, f->rt[i]);
            if (c->th != f->height) { fail(r, "type mismatch: values remaining on stack at end of block"); break; }
            if (can_emit(c)) { emit(c, OP_JMP); emit_target(c, f); }
            f = &c->cs[c->cn - 1];
            if (f->elsep != NONE && c->emit && !c->oom) c->code[f->elsep] = c->len;
            f->elsep = NONE; f->kind = K_ELSE; f->unreach = 0;
            for (uint32_t i = 0; i < f->np; i++) push(c, f->pt[i]);
            break;
        }
        case 0x0b: {
            ctl *f = &c->cs[c->cn - 1];
            if (f->kind == K_IF && (f->np != f->nr || memcmp(f->pt, f->rt, f->np))) { fail(r, "type mismatch: if without else must not change the stack type"); break; }
            for (uint32_t i = f->nr; i-- > 0;) pop(c, f->rt[i]);
            if (c->th != f->height) { fail(r, "type mismatch: values remaining on stack at end of block"); break; }
            if (c->emit && !c->oom) {
                if (f->elsep != NONE) c->code[f->elsep] = c->len;
                patch_chain(c, f->patch, c->len);
            }
            if (f->kind == K_FUNC) {
                if (c->emit && !c->oom) {
                    f->unreach = 0; f->dead = 0;
                    emit(c, OP_RETURN); emit(c, ft->nr);
                }
                c->cn--;
                break;
            }
            uint32_t nr = f->nr; const uint8_t *rt = f->rt;
            c->cn--;
            for (uint32_t i = 0; i < nr; i++) push(c, rt[i]);
            break;
        }
        case 0x0c: case 0x0d: {
            uint32_t d = u32(r), n; const uint8_t *ty;
            if (r->bad) break;
            if (op == 0x0d) pop(c, WA_I32);
            if (!label(c, d, &n, &ty)) break;
            for (uint32_t i = n; i-- > 0;) pop(c, ty[i]);
            for (uint32_t i = 0; i < n; i++) push(c, ty[i]);
            emit_branch(c, d, op == 0x0d);
            if (op == 0x0c) set_unreach(c);
            break;
        }
        case 0x0e: {
            uint32_t cnt = u32(r);
            if (r->bad) break;
            if (cnt > (uint32_t)(r->e - r->p)) { fail(r, "unexpected end (br_table)"); break; }
            pop(c, WA_I32);
            uint32_t *ls = malloc(((size_t)cnt + 1) * sizeof *ls);
            if (!ls) { fail(r, "out of memory"); break; }
            for (uint32_t i = 0; i <= cnt && !r->bad; i++) ls[i] = u32(r);
            uint32_t dn; const uint8_t *dty;
            if (r->bad || !label(c, ls[cnt], &dn, &dty)) { free(ls); break; }
            ctl *cur = &c->cs[c->cn - 1];
            for (uint32_t i = 0; i < cnt && !r->bad; i++) {
                uint32_t n; const uint8_t *ty;
                if (!label(c, ls[i], &n, &ty)) break;
                if (n != dn) { fail(r, "type mismatch: br_table targets have inconsistent arity"); break; }
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t pos = c->th - n + k;
                    if (c->th >= n && pos >= cur->height) { uint8_t t = c->ts[pos]; if (t && t != ty[k]) { fail(r, "type mismatch in br_table target"); break; } }
                    else if (!cur->unreach) { fail(r, "type mismatch: br_table operand missing"); break; }
                }
            }
            if (r->bad) { free(ls); break; }
            for (uint32_t i = dn; i-- > 0;) pop(c, dty[i]);
            for (uint32_t i = 0; i < dn; i++) push(c, dty[i]);
            if (can_emit(c)) {
                emit(c, OP_BRTABLE); emit(c, cnt);
                for (uint32_t i = 0; i <= cnt; i++) {
                    uint32_t n; const uint8_t *ty;
                    ctl *f = label(c, ls[i], &n, &ty);
                    uint32_t cur_h = c->nlocals + c->th, h = c->nlocals + f->height;
                    emit_target(c, f);
                    emit(c, cur_h - n == h ? NONE : h); emit(c, n);
                }
            }
            free(ls);
            set_unreach(c);
            break;
        }
        case 0x0f:
            for (uint32_t i = ft->nr; i-- > 0;) pop(c, ft->r[i]);
            emit(c, OP_RETURN); emit(c, ft->nr);
            set_unreach(c);
            break;
        case 0x10: case 0x11: {
            const wa_functype *t;
            if (op == 0x10) {
                uint32_t f = u32(r);
                if (r->bad) break;
                if (f >= m->nfuncs) { fail(r, "unknown function %u", f); break; }
                t = &m->types[m->ftype[f]];
                emit(c, 0x10); emit(c, f);
            } else {
                uint32_t ti = u32(r), tb = u32(r);
                if (r->bad) break;
                if (ti >= m->ntypes) { fail(r, "unknown type %u", ti); break; }
                if (tb >= m->ntables) { fail(r, "unknown table %u", tb); break; }
                if (m->tables[tb].type != WA_FUNCREF) { fail(r, "type mismatch: call_indirect on a non-funcref table"); break; }
                t = &m->types[ti];
                pop(c, WA_I32);
                emit(c, 0x11); emit(c, ti); emit(c, tb);
            }
            for (uint32_t i = t->np; i-- > 0;) pop(c, t->p[i]);
            for (uint32_t i = 0; i < t->nr; i++) push(c, t->r[i]);
            break;
        }
        case 0x12: case 0x13: fail(r, "tail calls are not supported by slimium-native"); break;
        case 0x06: case 0x07: case 0x08: case 0x09: case 0x0a: case 0x18: case 0x19: case 0x1f:
            fail(r, "exception handling is not supported by slimium-native"); break;
        case 0x1a: pop(c, 0); emit(c, 0x1a); break;
        case 0x1b: case 0x1c: {
            uint8_t want = 0;
            if (op == 0x1c) {
                uint32_t n = u32(r);
                if (!r->bad && n != 1) { fail(r, "invalid result arity for select"); break; }
                want = valtype(r);
                if (r->bad) break;
            }
            pop(c, WA_I32);
            uint8_t t1 = pop(c, want), t2 = pop(c, want ? want : t1);
            if (t1 && t2 && t1 != t2) { fail(r, "type mismatch in select"); break; }
            uint8_t t = t1 ? t1 : t2;
            if (op == 0x1b && t == WA_FUNCREF) { fail(r, "type mismatch: untyped select needs numeric operands"); break; }
            push(c, t);
            emit(c, 0x1b);
            break;
        }
        case 0x20: case 0x21: case 0x22: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= c->nlocals) { fail(r, "unknown local %u", x); break; }
            if (op == 0x20) push(c, c->lt[x]);
            else { pop(c, c->lt[x]); if (op == 0x22) push(c, c->lt[x]); }
            emit(c, op); emit(c, x);
            break;
        }
        case 0x23: case 0x24: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= m->nglobals) { fail(r, "unknown global %u", x); break; }
            if (op == 0x23) push(c, m->globals[x].type);
            else { if (!m->globals[x].mut) { fail(r, "global is immutable"); break; } pop(c, m->globals[x].type); }
            emit(c, op); emit(c, x);
            break;
        }
        case 0x25: case 0x26: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= m->ntables) { fail(r, "unknown table %u", x); break; }
            if (op == 0x25) { pop(c, WA_I32); push(c, m->tables[x].type); }
            else { pop(c, m->tables[x].type); pop(c, WA_I32); }
            emit(c, op); emit(c, x);
            break;
        }
        case 0x3f: case 0x40:
            if (u8(r) != 0 && !r->bad) { fail(r, "zero byte expected"); break; }
            if (!m->nmems) { fail(r, "unknown memory 0"); break; }
            if (op == 0x40) pop(c, WA_I32);
            push(c, WA_I32);
            emit(c, op);
            break;
        case 0x41: { int32_t v = (int32_t)leb_s(r, 32); push(c, WA_I32); emit(c, op); emit(c, (uint32_t)v); break; }
        case 0x42: { uint64_t v = (uint64_t)leb_s(r, 64); push(c, WA_I64); emit(c, op); emit(c, (uint32_t)v); emit(c, (uint32_t)(v >> 32)); break; }
        case 0x43: case 0x44: {
            uint32_t n = op == 0x43 ? 4 : 8, w[2] = {0, 0};
            if ((uint32_t)(r->e - r->p) < n) { fail(r, "unexpected end"); break; }
            memcpy(w, r->p, n); r->p += n;
            push(c, op == 0x43 ? WA_F32 : WA_F64);
            emit(c, op); emit(c, w[0]); if (n == 8) emit(c, w[1]);
            break;
        }
        case 0xd0: {
            uint8_t t = u8(r);
            if (r->bad) break;
            if (t != WA_FUNCREF) { fail(r, t == WA_EXTERNREF ? "externref is not supported by slimium-native" : "malformed reference type"); break; }
            push(c, t); emit(c, 0xd0);
            break;
        }
        case 0xd1: { uint8_t t = pop(c, 0); if (t && t != WA_FUNCREF) { fail(r, "type mismatch: ref.is_null needs a reference"); break; } push(c, WA_I32); emit(c, 0xd1); break; }
        case 0xd2: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= m->nfuncs) { fail(r, "unknown function %u", x); break; }
            push(c, WA_FUNCREF); emit(c, 0xd2); emit(c, x);
            break;
        }
        case OP_FC + 8: case OP_FC + 9: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (!m->has_datacount) { fail(r, "data count section required"); break; }
            if (x >= m->datacount) { fail(r, "unknown data segment %u", x); break; }
            if (op == OP_FC + 8) {
                if (u8(r) != 0 && !r->bad) { fail(r, "zero byte expected"); break; }
                if (!m->nmems) { fail(r, "unknown memory 0"); break; }
                pop(c, WA_I32); pop(c, WA_I32); pop(c, WA_I32);
            }
            emit(c, op); emit(c, x);
            break;
        }
        case OP_FC + 10: case OP_FC + 11:
            if (u8(r) != 0 && !r->bad) { fail(r, "zero byte expected"); break; }
            if (op == OP_FC + 10 && u8(r) != 0 && !r->bad) { fail(r, "zero byte expected"); break; }
            if (!m->nmems) { fail(r, "unknown memory 0"); break; }
            pop(c, WA_I32); pop(c, op == OP_FC + 11 ? WA_I32 : WA_I32); pop(c, WA_I32);
            emit(c, op);
            break;
        case OP_FC + 12: {
            uint32_t x = u32(r), t = u32(r);
            if (r->bad) break;
            if (x >= m->nelems) { fail(r, "unknown elem segment %u", x); break; }
            if (t >= m->ntables) { fail(r, "unknown table %u", t); break; }
            if (m->tables[t].type != m->elems[x].type) { fail(r, "type mismatch (table.init)"); break; }
            pop(c, WA_I32); pop(c, WA_I32); pop(c, WA_I32);
            emit(c, op); emit(c, x); emit(c, t);
            break;
        }
        case OP_FC + 13: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= m->nelems) { fail(r, "unknown elem segment %u", x); break; }
            emit(c, op); emit(c, x);
            break;
        }
        case OP_FC + 14: {
            uint32_t d = u32(r), s = u32(r);
            if (r->bad) break;
            if (d >= m->ntables || s >= m->ntables) { fail(r, "unknown table"); break; }
            if (m->tables[d].type != m->tables[s].type) { fail(r, "type mismatch (table.copy)"); break; }
            pop(c, WA_I32); pop(c, WA_I32); pop(c, WA_I32);
            emit(c, op); emit(c, d); emit(c, s);
            break;
        }
        case OP_FC + 15: case OP_FC + 16: case OP_FC + 17: {
            uint32_t x = u32(r);
            if (r->bad) break;
            if (x >= m->ntables) { fail(r, "unknown table %u", x); break; }
            uint8_t t = m->tables[x].type;
            if (op == OP_FC + 15) { pop(c, WA_I32); pop(c, t); push(c, WA_I32); }
            else if (op == OP_FC + 16) push(c, WA_I32);
            else { pop(c, WA_I32); pop(c, t); pop(c, WA_I32); }
            emit(c, op); emit(c, x);
            break;
        }
        default:
            if (op == 0xfd) fail(r, "SIMD is not supported by slimium-native");
            else if (op == 0xfe) fail(r, "threads/atomics are not supported by slimium-native");
            else fail(r, "illegal opcode 0x%x", op);
        }
    }
    if (!r->bad && r->p != r->e) fail(r, "operators remaining after end of function");
    if (!r->bad && c->cn) fail(r, "unexpected end (END opcode expected)");
    int bad = r->bad;
    if (!bad && out) {
        out->nlocals = c->nlocals; out->maxh = c->nlocals + c->maxh + 1; out->len = c->len;
        out->code = realloc(c->code, (c->len ? c->len : 1) * 4);
        if (!out->code) { out->code = c->code; }
        c->code = NULL;
    }
    if (bad && err && errlen) {   /* prefix with the function index like engines do */
        char tmp[300]; snprintf(tmp, sizeof tmp, "%s", err);
        snprintf(err, errlen, "Compiling function #%u failed: %s", fi + m->nimpfuncs, tmp);
    }
    free(c->code); free(c->ts); free(c->cs); free(c->lt);
    return bad;
}

/* ======================= memories, tables, globals ======================= */
/* Linear memory reserves its whole address range once (PROT_NONE, no RAM) and commits pages
 * on grow, so its base never moves: views made before a grow stay valid. Pages cost RAM only
 * when touched. The largest memory is 32767 pages: a JS ArrayBuffer here is < 2 GiB. */
#define MEM_MAX_PAGES 32767u
wa_memory *wa_memory_new(uint32_t min, uint32_t max) {
    if (min > MEM_MAX_PAGES) return NULL;
    uint64_t lim = max == WA_NOMAX || max > MEM_MAX_PAGES ? MEM_MAX_PAGES : max;
    if (lim < min) lim = min;
    uint64_t res = lim * WA_PAGE;
    if (!res) res = WA_PAGE;
    void *p = mmap(NULL, res, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) {   /* small address space: reserve just the minimum (grow then fails) */
        res = min ? (uint64_t)min * WA_PAGE : WA_PAGE;
        p = mmap(NULL, res, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
        if (p == MAP_FAILED) return NULL;
    }
    if (min && mprotect(p, (uint64_t)min * WA_PAGE, PROT_READ | PROT_WRITE)) { munmap(p, res); return NULL; }
    wa_memory *m = calloc(1, sizeof *m);
    if (!m) { munmap(p, res); return NULL; }
    m->base = p; m->size = (uint64_t)min * WA_PAGE; m->reserved = res; m->max = max; m->refs = 1;
    return m;
}
int64_t wa_memory_grow(wa_memory *m, uint32_t delta) {
    uint64_t old = m->size / WA_PAGE, n = old + delta;
    if (!delta) return (int64_t)old;
    if (n > MEM_MAX_PAGES || (m->max != WA_NOMAX && n > m->max) || n * WA_PAGE > m->reserved) return -1;
    if (mprotect(m->base + m->size, (uint64_t)delta * WA_PAGE, PROT_READ | PROT_WRITE)) return -1;
    m->size = n * WA_PAGE; m->gen++;
    return (int64_t)old;
}
void wa_memory_unref(wa_memory *m) {
    if (!m || --m->refs > 0) return;
    munmap(m->base, m->reserved);
    free(m);
}
wa_table *wa_table_new(uint8_t type, uint32_t min, uint32_t max) {
    if (min > 10000000) return NULL;
    wa_table *t = calloc(1, sizeof *t);
    if (!t) return NULL;
    t->e = calloc(min ? min : 1, sizeof *t->e);
    if (!t->e) { free(t); return NULL; }
    t->size = min; t->max = max; t->type = type;
    return t;
}
int64_t wa_table_grow(wa_table *t, uint32_t delta, wa_func *init) {
    uint64_t old = t->size, n = old + delta;
    if (n > 10000000 || (t->max != WA_NOMAX && n > t->max)) return -1;
    if (!delta) return (int64_t)old;
    wa_func **e = realloc(t->e, n * sizeof *e);
    if (!e) return -1;
    for (uint64_t i = old; i < n; i++) e[i] = init;
    t->e = e; t->size = (uint32_t)n;
    return (int64_t)old;
}
void wa_table_free(wa_table *t) { if (t) { free(t->e); free(t); } }
wa_global *wa_global_new(uint8_t type, uint8_t mut, uint64_t v) {
    wa_global *g = calloc(1, sizeof *g);
    if (g) { g->type = type; g->mut = mut; g->v = v; }
    return g;
}

/* ======================= interpreter ======================= */
#define STACK_SLOTS (1u << 20)     /* 8 MiB of address space, committed only as used */
#define MAX_FRAMES 20000u
typedef struct { const uint32_t *pc, *cb; uint64_t *fp; wa_instance *in; } frame;
static uint64_t *stk, *stk_end, *g_sp;
static frame *frames;
static uint32_t g_fd;
static int stack_init(void) {
    void *p = mmap(NULL, (size_t)STACK_SLOTS * 8, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (p == MAP_FAILED) return -1;
    void *f = mmap(NULL, (size_t)MAX_FRAMES * sizeof(frame), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (f == MAP_FAILED) { munmap(p, (size_t)STACK_SLOTS * 8); return -1; }
    stk = g_sp = p; stk_end = stk + STACK_SLOTS; frames = f;
    return 0;
}
const char *wa_trap_str(int c) {
    switch (c) {
    case WA_TRAP_UNREACHABLE: return "unreachable";
    case WA_TRAP_MEM: return "memory access out of bounds";
    case WA_TRAP_DIV0: return "divide by zero";
    case WA_TRAP_OVERFLOW: return "integer overflow";
    case WA_TRAP_CONV: return "invalid conversion to integer";
    case WA_TRAP_TABLE: return "table index is out of bounds";
    case WA_TRAP_NULL: return "null function or function signature mismatch";
    case WA_TRAP_SIG: return "null function or function signature mismatch";
    case WA_TRAP_STACK: return "Maximum call stack size exceeded";
    case WA_TRAP_HOST: return "host exception";
    case WA_TRAP_INTERRUPT: return "interrupted (SLIM_NATIVE_JS_BUDGET_MS)";
    case WA_TRAP_OOM: return "out of memory";
    }
    return "trap";
}
static inline float F32(uint64_t v) { float f; uint32_t u = (uint32_t)v; memcpy(&f, &u, 4); return f; }
static inline double F64(uint64_t v) { double d; memcpy(&d, &v, 8); return d; }
static inline uint64_t PF32(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static inline uint64_t PF64(double d) { uint64_t u; memcpy(&u, &d, 8); return u; }
static float fmin32(float a, float b) { if (a != a || b != b) return a + b; if (a == b) return signbit(a) ? a : b; return a < b ? a : b; }
static float fmax32(float a, float b) { if (a != a || b != b) return a + b; if (a == b) return signbit(a) ? b : a; return a > b ? a : b; }
static double fmin64(double a, double b) { if (a != a || b != b) return a + b; if (a == b) return signbit(a) ? a : b; return a < b ? a : b; }
static double fmax64(double a, double b) { if (a != a || b != b) return a + b; if (a == b) return signbit(a) ? b : a; return a > b ? a : b; }
static wa_code *get_code(wa_module *m, uint32_t i) {
    if (m->code[i]) return m->code[i];
    wa_code *c = calloc(1, sizeof *c);
    if (!c) return NULL;
    if (compile_body(m, i, c, NULL, 0)) { free(c->code); free(c); return NULL; }
    code_bytes += c->len * 4;
    return m->code[i] = c;
}
static uint64_t const_eval(wa_instance *in, uint32_t off, uint32_t len) {
    const uint8_t *p = in->mod->b + off;
    rd R = {in->mod->b, p, p + len, NULL, 0, 0}, *r = &R;
    uint64_t st[64]; int h = 0;
    for (;;) {
        uint8_t op = u8(r);
        if (op == 0x0b || r->bad || h >= 63) break;
        switch (op) {
        case 0x41: st[h++] = (uint32_t)(int32_t)leb_s(r, 32); break;
        case 0x42: st[h++] = (uint64_t)leb_s(r, 64); break;
        case 0x43: { uint32_t u; memcpy(&u, r->p, 4); r->p += 4; st[h++] = u; break; }
        case 0x44: { uint64_t u; memcpy(&u, r->p, 8); r->p += 8; st[h++] = u; break; }
        case 0xd0: u8(r); st[h++] = 0; break;
        case 0xd2: st[h++] = (uint64_t)(uintptr_t)in->funcs[u32(r)]; break;
        case 0x23: st[h++] = in->globals[u32(r)]->v; break;
        case 0x6a: h--; st[h - 1] = (uint32_t)((uint32_t)st[h - 1] + (uint32_t)st[h]); break;
        case 0x6b: h--; st[h - 1] = (uint32_t)((uint32_t)st[h - 1] - (uint32_t)st[h]); break;
        case 0x6c: h--; st[h - 1] = (uint32_t)((uint32_t)st[h - 1] * (uint32_t)st[h]); break;
        case 0x7c: h--; st[h - 1] = st[h - 1] + st[h]; break;
        case 0x7d: h--; st[h - 1] = st[h - 1] - st[h]; break;
        case 0x7e: h--; st[h - 1] = st[h - 1] * st[h]; break;
        }
    }
    return h ? st[0] : 0;
}

#define TRAP(x) do { rc = (x); goto trap; } while (0)
#define POLL() do { if (--budget <= 0) { budget = 1 << 16; if (wa_interrupt && wa_interrupt()) TRAP(WA_TRAP_INTERRUPT); } } while (0)
#define U32(v) ((uint32_t)(v))
#define S32(v) ((int32_t)(uint32_t)(v))
#define BIN_I32(e) { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); (void)a; (void)b; sp--; sp[-1] = (uint32_t)(e); break; }
#define BIN_I64(e) { uint64_t b = sp[-1], a = sp[-2]; (void)a; (void)b; sp--; sp[-1] = (uint64_t)(e); break; }
#define CMP_I64(e) { uint64_t b = sp[-1], a = sp[-2]; sp--; sp[-1] = (e) ? 1 : 0; break; }
#define BIN_F32(e) { float b = F32(sp[-1]), a = F32(sp[-2]); sp--; sp[-1] = PF32(e); break; }
#define BIN_F64(e) { double b = F64(sp[-1]), a = F64(sp[-2]); sp--; sp[-1] = PF64(e); break; }
#define CMP_F32(e) { float b = F32(sp[-1]), a = F32(sp[-2]); sp--; sp[-1] = (e) ? 1 : 0; break; }
#define CMP_F64(e) { double b = F64(sp[-1]), a = F64(sp[-2]); sp--; sp[-1] = (e) ? 1 : 0; break; }
#define UN_F32(e) { float a = F32(sp[-1]); sp[-1] = PF32(e); break; }
#define UN_F64(e) { double a = F64(sp[-1]); sp[-1] = PF64(e); break; }
#define EA(n) uint64_t ea = (uint64_t)U32(sp[-1]) + *pc++; if (ea + (n) > M->size) TRAP(WA_TRAP_MEM); uint8_t *ap = M->base + ea
#define LOAD(T, n, conv) { EA(n); T v; memcpy(&v, ap, n); sp[-1] = conv; break; }
#define STORE(T, n) { uint64_t val = sp[-1]; sp--; EA(n); T v = (T)val; memcpy(ap, &v, n); sp--; break; }
#define TRUNC(T, x, lo_ok, hi_ok, conv) { if ((x) != (x)) TRAP(WA_TRAP_CONV); if (!((lo_ok) && (hi_ok))) TRAP(WA_TRAP_OVERFLOW); sp[-1] = conv; break; }
#define SAT(x, lo, hi, minv, maxv, conv) { if ((x) != (x)) sp[-1] = 0; else if ((x) <= (lo)) sp[-1] = minv; else if ((x) >= (hi)) sp[-1] = maxv; else sp[-1] = conv; break; }

static int run(wa_func *f, uint64_t *sp) {
    const uint32_t *pc = NULL, *cb = NULL;    /* cb: code base of the running function */
    uint64_t *fp = NULL;
    wa_instance *in = NULL;
    wa_memory *M = NULL;
    uint32_t fd0 = g_fd;
    int rc = WA_OK, budget = 1 << 16;
    goto do_call;
    for (;;) {
        uint32_t op = *pc++;
        switch (op) {
        case 0x00: TRAP(WA_TRAP_UNREACHABLE);
        case OP_JMP: { uint32_t to = *pc; if (cb + to < pc) POLL(); pc = cb + to; break; }
        case OP_BRM: {
            uint32_t to = pc[0], h = pc[1], n = pc[2];
            memmove(fp + h, sp - n, (size_t)n * 8); sp = fp + h + n;
            if (cb + to < pc) POLL();
            pc = cb + to; break;
        }
        case OP_BRIF: { uint32_t to = *pc++; if (U32(*--sp)) { if (cb + to < pc) POLL(); pc = cb + to; } break; }
        case OP_BRIFM: {
            if (U32(*--sp)) {
                uint32_t to = pc[0], h = pc[1], n = pc[2];
                memmove(fp + h, sp - n, (size_t)n * 8); sp = fp + h + n;
                if (cb + to < pc) POLL();
                pc = cb + to;
            } else pc += 3;
            break;
        }
        case OP_BRUNLESS: { uint32_t to = *pc++; if (!U32(*--sp)) pc = cb + to; break; }
        case OP_BRTABLE: {
            uint32_t n = *pc++, i = U32(*--sp);
            if (i > n) i = n;
            const uint32_t *e = pc + 3 * i;
            uint32_t to = e[0], h = e[1], k = e[2];
            if (h != NONE) { memmove(fp + h, sp - k, (size_t)k * 8); sp = fp + h + k; }
            if (cb + to < pc) POLL();
            pc = cb + to; break;
        }
        case OP_RETURN: {
            uint32_t n = *pc;
            memmove(fp, sp - n, (size_t)n * 8); sp = fp + n;
            frame *fr = &frames[--g_fd];
            if (g_fd == fd0) return WA_OK;
            pc = fr->pc; cb = fr->cb; fp = fr->fp; in = fr->in;
            M = in->nmems ? in->mems[0] : NULL;
            break;
        }
        case 0x10: f = in->funcs[*pc++]; goto do_call;
        case 0x11: {
            uint32_t ti = pc[0], tb = pc[1]; pc += 2;
            wa_table *T = in->tables[tb];
            uint32_t i = U32(*--sp);
            if (i >= T->size) TRAP(WA_TRAP_TABLE);
            f = T->e[i];
            if (!f) TRAP(WA_TRAP_NULL);
            if (!wa_type_eq(f->type, &in->mod->types[ti])) TRAP(WA_TRAP_SIG);
            goto do_call;
        }
        case 0x1a: sp--; break;
        case 0x1b: { uint32_t c = U32(sp[-1]); sp -= 2; if (!c) sp[-1] = sp[0]; break; }
        case 0x20: *sp++ = fp[*pc++]; break;
        case 0x21: fp[*pc++] = *--sp; break;
        case 0x22: fp[*pc++] = sp[-1]; break;
        case 0x23: *sp++ = in->globals[*pc++]->v; break;
        case 0x24: in->globals[*pc++]->v = *--sp; break;
        case 0x25: {
            wa_table *T = in->tables[*pc++]; uint32_t i = U32(sp[-1]);
            if (i >= T->size) TRAP(WA_TRAP_TABLE);
            sp[-1] = (uint64_t)(uintptr_t)T->e[i]; break;
        }
        case 0x26: {
            wa_table *T = in->tables[*pc++]; uint64_t v = sp[-1]; uint32_t i = U32(sp[-2]); sp -= 2;
            if (i >= T->size) TRAP(WA_TRAP_TABLE);
            T->e[i] = (wa_func *)(uintptr_t)v; break;
        }
        case 0x28: LOAD(uint32_t, 4, v)
        case 0x29: LOAD(uint64_t, 8, v)
        case 0x2a: LOAD(uint32_t, 4, v)
        case 0x2b: LOAD(uint64_t, 8, v)
        case 0x2c: LOAD(int8_t, 1, (uint32_t)(int32_t)v)
        case 0x2d: LOAD(uint8_t, 1, v)
        case 0x2e: LOAD(int16_t, 2, (uint32_t)(int32_t)v)
        case 0x2f: LOAD(uint16_t, 2, v)
        case 0x30: LOAD(int8_t, 1, (uint64_t)(int64_t)v)
        case 0x31: LOAD(uint8_t, 1, v)
        case 0x32: LOAD(int16_t, 2, (uint64_t)(int64_t)v)
        case 0x33: LOAD(uint16_t, 2, v)
        case 0x34: LOAD(int32_t, 4, (uint64_t)(int64_t)v)
        case 0x35: LOAD(uint32_t, 4, v)
        case 0x36: STORE(uint32_t, 4)
        case 0x37: STORE(uint64_t, 8)
        case 0x38: STORE(uint32_t, 4)
        case 0x39: STORE(uint64_t, 8)
        case 0x3a: STORE(uint8_t, 1)
        case 0x3b: STORE(uint16_t, 2)
        case 0x3c: STORE(uint8_t, 1)
        case 0x3d: STORE(uint16_t, 2)
        case 0x3e: STORE(uint32_t, 4)
        case 0x3f: *sp++ = M->size / WA_PAGE; break;
        case 0x40: { int64_t r = wa_memory_grow(M, U32(sp[-1])); sp[-1] = (uint32_t)(int32_t)r; break; }
        case 0x41: *sp++ = *pc++; break;
        case 0x42: case 0x44: *sp++ = (uint64_t)pc[0] | (uint64_t)pc[1] << 32; pc += 2; break;
        case 0x43: *sp++ = *pc++; break;
        case 0x45: sp[-1] = U32(sp[-1]) == 0; break;
        case 0x46: BIN_I32(a == b)
        case 0x47: BIN_I32(a != b)
        case 0x48: BIN_I32((int32_t)a < (int32_t)b)
        case 0x49: BIN_I32(a < b)
        case 0x4a: BIN_I32((int32_t)a > (int32_t)b)
        case 0x4b: BIN_I32(a > b)
        case 0x4c: BIN_I32((int32_t)a <= (int32_t)b)
        case 0x4d: BIN_I32(a <= b)
        case 0x4e: BIN_I32((int32_t)a >= (int32_t)b)
        case 0x4f: BIN_I32(a >= b)
        case 0x50: sp[-1] = sp[-1] == 0; break;
        case 0x51: CMP_I64(a == b)
        case 0x52: CMP_I64(a != b)
        case 0x53: CMP_I64((int64_t)a < (int64_t)b)
        case 0x54: CMP_I64(a < b)
        case 0x55: CMP_I64((int64_t)a > (int64_t)b)
        case 0x56: CMP_I64(a > b)
        case 0x57: CMP_I64((int64_t)a <= (int64_t)b)
        case 0x58: CMP_I64(a <= b)
        case 0x59: CMP_I64((int64_t)a >= (int64_t)b)
        case 0x5a: CMP_I64(a >= b)
        case 0x5b: CMP_F32(a == b)
        case 0x5c: CMP_F32(a != b)
        case 0x5d: CMP_F32(a < b)
        case 0x5e: CMP_F32(a > b)
        case 0x5f: CMP_F32(a <= b)
        case 0x60: CMP_F32(a >= b)
        case 0x61: CMP_F64(a == b)
        case 0x62: CMP_F64(a != b)
        case 0x63: CMP_F64(a < b)
        case 0x64: CMP_F64(a > b)
        case 0x65: CMP_F64(a <= b)
        case 0x66: CMP_F64(a >= b)
        case 0x67: { uint32_t a = U32(sp[-1]); sp[-1] = a ? (uint32_t)__builtin_clz(a) : 32; break; }
        case 0x68: { uint32_t a = U32(sp[-1]); sp[-1] = a ? (uint32_t)__builtin_ctz(a) : 32; break; }
        case 0x69: sp[-1] = (uint32_t)__builtin_popcount(U32(sp[-1])); break;
        case 0x6a: BIN_I32(a + b)
        case 0x6b: BIN_I32(a - b)
        case 0x6c: BIN_I32(a * b)
        case 0x6d: { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); if (!b) TRAP(WA_TRAP_DIV0); if (a == 0x80000000u && b == 0xffffffffu) TRAP(WA_TRAP_OVERFLOW); sp--; sp[-1] = (uint32_t)((int32_t)a / (int32_t)b); break; }
        case 0x6e: { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = a / b; break; }
        case 0x6f: { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = b == 0xffffffffu ? 0 : (uint32_t)((int32_t)a % (int32_t)b); break; }
        case 0x70: { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = a % b; break; }
        case 0x71: BIN_I32(a & b)
        case 0x72: BIN_I32(a | b)
        case 0x73: BIN_I32(a ^ b)
        case 0x74: BIN_I32(a << (b & 31))
        case 0x75: BIN_I32((uint32_t)((int32_t)a >> (b & 31)))
        case 0x76: BIN_I32(a >> (b & 31))
        case 0x77: BIN_I32((a << (b & 31)) | (a >> ((32 - (b & 31)) & 31)))
        case 0x78: BIN_I32((a >> (b & 31)) | (a << ((32 - (b & 31)) & 31)))
        case 0x79: { uint64_t a = sp[-1]; sp[-1] = a ? (uint64_t)__builtin_clzll(a) : 64; break; }
        case 0x7a: { uint64_t a = sp[-1]; sp[-1] = a ? (uint64_t)__builtin_ctzll(a) : 64; break; }
        case 0x7b: sp[-1] = (uint64_t)__builtin_popcountll(sp[-1]); break;
        case 0x7c: BIN_I64(a + b)
        case 0x7d: BIN_I64(a - b)
        case 0x7e: BIN_I64(a * b)
        case 0x7f: { uint64_t b = sp[-1], a = sp[-2]; if (!b) TRAP(WA_TRAP_DIV0); if (a == 0x8000000000000000ull && b == ~0ull) TRAP(WA_TRAP_OVERFLOW); sp--; sp[-1] = (uint64_t)((int64_t)a / (int64_t)b); break; }
        case 0x80: { uint64_t b = sp[-1], a = sp[-2]; if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = a / b; break; }
        case 0x81: { uint64_t b = sp[-1], a = sp[-2]; if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = b == ~0ull ? 0 : (uint64_t)((int64_t)a % (int64_t)b); break; }
        case 0x82: { uint64_t b = sp[-1], a = sp[-2]; if (!b) TRAP(WA_TRAP_DIV0); sp--; sp[-1] = a % b; break; }
        case 0x83: BIN_I64(a & b)
        case 0x84: BIN_I64(a | b)
        case 0x85: BIN_I64(a ^ b)
        case 0x86: BIN_I64(a << (b & 63))
        case 0x87: BIN_I64((uint64_t)((int64_t)a >> (b & 63)))
        case 0x88: BIN_I64(a >> (b & 63))
        case 0x89: BIN_I64((a << (b & 63)) | (a >> ((64 - (b & 63)) & 63)))
        case 0x8a: BIN_I64((a >> (b & 63)) | (a << ((64 - (b & 63)) & 63)))
        case 0x8b: sp[-1] = U32(sp[-1]) & 0x7fffffffu; break;
        case 0x8c: sp[-1] = U32(sp[-1]) ^ 0x80000000u; break;
        case 0x8d: UN_F32(ceilf(a))
        case 0x8e: UN_F32(floorf(a))
        case 0x8f: UN_F32(truncf(a))
        case 0x90: UN_F32(nearbyintf(a))
        case 0x91: UN_F32(sqrtf(a))
        case 0x92: BIN_F32(a + b)
        case 0x93: BIN_F32(a - b)
        case 0x94: BIN_F32(a * b)
        case 0x95: BIN_F32(a / b)
        case 0x96: BIN_F32(fmin32(a, b))
        case 0x97: BIN_F32(fmax32(a, b))
        case 0x98: { uint32_t b = U32(sp[-1]), a = U32(sp[-2]); sp--; sp[-1] = (a & 0x7fffffffu) | (b & 0x80000000u); break; }
        case 0x99: sp[-1] &= 0x7fffffffffffffffull; break;
        case 0x9a: sp[-1] ^= 0x8000000000000000ull; break;
        case 0x9b: UN_F64(ceil(a))
        case 0x9c: UN_F64(floor(a))
        case 0x9d: UN_F64(trunc(a))
        case 0x9e: UN_F64(nearbyint(a))
        case 0x9f: UN_F64(sqrt(a))
        case 0xa0: BIN_F64(a + b)
        case 0xa1: BIN_F64(a - b)
        case 0xa2: BIN_F64(a * b)
        case 0xa3: BIN_F64(a / b)
        case 0xa4: BIN_F64(fmin64(a, b))
        case 0xa5: BIN_F64(fmax64(a, b))
        case 0xa6: { uint64_t b = sp[-1], a = sp[-2]; sp--; sp[-1] = (a & 0x7fffffffffffffffull) | (b & 0x8000000000000000ull); break; }
        case 0xa7: sp[-1] = U32(sp[-1]); break;
        case 0xa8: { float x = F32(sp[-1]); TRUNC(int32_t, x, x >= -2147483648.0f, x < 2147483648.0f, (uint32_t)(int32_t)x) }
        case 0xa9: { float x = F32(sp[-1]); TRUNC(uint32_t, x, x > -1.0f, x < 4294967296.0f, (uint32_t)x) }
        case 0xaa: { double x = F64(sp[-1]); TRUNC(int32_t, x, x > -2147483649.0, x < 2147483648.0, (uint32_t)(int32_t)x) }
        case 0xab: { double x = F64(sp[-1]); TRUNC(uint32_t, x, x > -1.0, x < 4294967296.0, (uint32_t)x) }
        case 0xac: sp[-1] = (uint64_t)(int64_t)S32(sp[-1]); break;
        case 0xad: sp[-1] = U32(sp[-1]); break;
        case 0xae: { float x = F32(sp[-1]); TRUNC(int64_t, x, x >= -9223372036854775808.0f, x < 9223372036854775808.0f, (uint64_t)(int64_t)x) }
        case 0xaf: { float x = F32(sp[-1]); TRUNC(uint64_t, x, x > -1.0f, x < 18446744073709551616.0f, (uint64_t)x) }
        case 0xb0: { double x = F64(sp[-1]); TRUNC(int64_t, x, x >= -9223372036854775808.0, x < 9223372036854775808.0, (uint64_t)(int64_t)x) }
        case 0xb1: { double x = F64(sp[-1]); TRUNC(uint64_t, x, x > -1.0, x < 18446744073709551616.0, (uint64_t)x) }
        case 0xb2: sp[-1] = PF32((float)S32(sp[-1])); break;
        case 0xb3: sp[-1] = PF32((float)U32(sp[-1])); break;
        case 0xb4: sp[-1] = PF32((float)(int64_t)sp[-1]); break;
        case 0xb5: sp[-1] = PF32((float)sp[-1]); break;
        case 0xb6: sp[-1] = PF32((float)F64(sp[-1])); break;
        case 0xb7: sp[-1] = PF64((double)S32(sp[-1])); break;
        case 0xb8: sp[-1] = PF64((double)U32(sp[-1])); break;
        case 0xb9: sp[-1] = PF64((double)(int64_t)sp[-1]); break;
        case 0xba: sp[-1] = PF64((double)sp[-1]); break;
        case 0xbb: sp[-1] = PF64((double)F32(sp[-1])); break;
        case 0xbc: case 0xbe: sp[-1] = U32(sp[-1]); break;
        case 0xbd: case 0xbf: break;
        case 0xc0: sp[-1] = (uint32_t)(int32_t)(int8_t)sp[-1]; break;
        case 0xc1: sp[-1] = (uint32_t)(int32_t)(int16_t)sp[-1]; break;
        case 0xc2: sp[-1] = (uint64_t)(int64_t)(int8_t)sp[-1]; break;
        case 0xc3: sp[-1] = (uint64_t)(int64_t)(int16_t)sp[-1]; break;
        case 0xc4: sp[-1] = (uint64_t)(int64_t)(int32_t)sp[-1]; break;
        case 0xd0: *sp++ = 0; break;
        case 0xd1: sp[-1] = sp[-1] == 0; break;
        case 0xd2: *sp++ = (uint64_t)(uintptr_t)in->funcs[*pc++]; break;
        case OP_FC + 0: { float x = F32(sp[-1]); SAT(x, -2147483649.0f, 2147483648.0f, 0x80000000u, 0x7fffffffu, (uint32_t)(int32_t)x) }
        case OP_FC + 1: { float x = F32(sp[-1]); SAT(x, -1.0f, 4294967296.0f, 0, 0xffffffffu, (uint32_t)x) }
        case OP_FC + 2: { double x = F64(sp[-1]); SAT(x, -2147483649.0, 2147483648.0, 0x80000000u, 0x7fffffffu, (uint32_t)(int32_t)x) }
        case OP_FC + 3: { double x = F64(sp[-1]); SAT(x, -1.0, 4294967296.0, 0, 0xffffffffu, (uint32_t)x) }
        case OP_FC + 4: { float x = F32(sp[-1]); SAT(x, -9223372036854775808.0f, 9223372036854775808.0f, 0x8000000000000000ull, 0x7fffffffffffffffull, (uint64_t)(int64_t)x) }
        case OP_FC + 5: { float x = F32(sp[-1]); SAT(x, -1.0f, 18446744073709551616.0f, 0, ~0ull, (uint64_t)x) }
        case OP_FC + 6: { double x = F64(sp[-1]); SAT(x, -9223372036854775808.0, 9223372036854775808.0, 0x8000000000000000ull, 0x7fffffffffffffffull, (uint64_t)(int64_t)x) }
        case OP_FC + 7: { double x = F64(sp[-1]); SAT(x, -1.0, 18446744073709551616.0, 0, ~0ull, (uint64_t)x) }
        case OP_FC + 8: {
            uint32_t x = *pc++;
            uint64_t n = U32(sp[-1]), s = U32(sp[-2]), d = U32(sp[-3]); sp -= 3;
            wa_data *ds = &in->mod->datas[x];
            uint64_t len = in->ddrop[x] ? 0 : ds->len;
            if (s + n > len || d + n > M->size) TRAP(WA_TRAP_MEM);
            if (n) memcpy(M->base + d, in->mod->b + ds->data + s, n);
            break;
        }
        case OP_FC + 9: in->ddrop[*pc++] = 1; break;
        case OP_FC + 10: {
            uint64_t n = U32(sp[-1]), s = U32(sp[-2]), d = U32(sp[-3]); sp -= 3;
            if (s + n > M->size || d + n > M->size) TRAP(WA_TRAP_MEM);
            if (n) memmove(M->base + d, M->base + s, n);
            break;
        }
        case OP_FC + 11: {
            uint64_t n = U32(sp[-1]), d = U32(sp[-3]); uint8_t v = (uint8_t)sp[-2]; sp -= 3;
            if (d + n > M->size) TRAP(WA_TRAP_MEM);
            if (n) memset(M->base + d, v, n);
            break;
        }
        case OP_FC + 12: {
            uint32_t x = pc[0]; wa_table *T = in->tables[pc[1]]; pc += 2;
            uint64_t n = U32(sp[-1]), s = U32(sp[-2]), d = U32(sp[-3]); sp -= 3;
            wa_elem *e = &in->mod->elems[x];
            uint64_t len = in->edrop[x] ? 0 : e->n;
            if (s + n > len || d + n > T->size) TRAP(WA_TRAP_TABLE);
            for (uint64_t i = 0; i < n; i++) { uint32_t fi = e->f[s + i]; T->e[d + i] = fi == NONE ? NULL : in->funcs[fi]; }
            break;
        }
        case OP_FC + 13: in->edrop[*pc++] = 1; break;
        case OP_FC + 14: {
            wa_table *D = in->tables[pc[0]], *S = in->tables[pc[1]]; pc += 2;
            uint64_t n = U32(sp[-1]), s = U32(sp[-2]), d = U32(sp[-3]); sp -= 3;
            if (s + n > S->size || d + n > D->size) TRAP(WA_TRAP_TABLE);
            if (n) memmove(D->e + d, S->e + s, n * sizeof *D->e);
            break;
        }
        case OP_FC + 15: {
            wa_table *T = in->tables[*pc++];
            uint32_t n = U32(sp[-1]); wa_func *init = (wa_func *)(uintptr_t)sp[-2]; sp--;
            sp[-1] = (uint32_t)(int32_t)wa_table_grow(T, n, init);
            break;
        }
        case OP_FC + 16: *sp++ = in->tables[*pc++]->size; break;
        case OP_FC + 17: {
            wa_table *T = in->tables[*pc++];
            uint64_t n = U32(sp[-1]), i = U32(sp[-3]); wa_func *v = (wa_func *)(uintptr_t)sp[-2]; sp -= 3;
            if (i + n > T->size) TRAP(WA_TRAP_TABLE);
            for (uint64_t k = 0; k < n; k++) T->e[i + k] = v;
            break;
        }
        default: TRAP(WA_TRAP_UNREACHABLE);
        }
        continue;
    do_call:
        if (f->host) {
            uint32_t np = f->type->np, nr = f->type->nr;
            uint64_t *a = sp - np;
            if (a + nr + 1 > stk_end) TRAP(WA_TRAP_STACK);
            g_sp = sp > a + nr ? sp : a + nr;    /* nested wa_invoke starts above these values */
            int r = wa_host_call ? wa_host_call(f, a) : WA_TRAP_HOST;
            if (r) TRAP(r);
            sp = a + nr;
            POLL();
            continue;
        } else {
            wa_instance *ni = f->inst;
            wa_module *mm = ni->mod;
            wa_code *cd = get_code(mm, f->idx - mm->nimpfuncs);
            if (!cd) TRAP(WA_TRAP_OOM);
            uint32_t np = f->type->np;
            uint64_t *nfp = sp - np;
            if (nfp + cd->maxh + 2 > stk_end || g_fd >= MAX_FRAMES) TRAP(WA_TRAP_STACK);
            frames[g_fd++] = (frame){pc, cb, fp, in};
            fp = nfp;
            if (cd->nlocals > np) memset(fp + np, 0, (size_t)(cd->nlocals - np) * 8);
            sp = fp + cd->nlocals;
            cb = pc = cd->code; in = ni;
            M = in->nmems ? in->mems[0] : NULL;
            POLL();
        }
    }
trap:
    g_fd = fd0;
    return rc;
}

int wa_invoke(wa_func *f, uint64_t *args) {
    if (f->host) return wa_host_call ? wa_host_call(f, args) : WA_TRAP_HOST;
    if (!stk && stack_init()) return WA_TRAP_OOM;
    uint32_t np = f->type->np, nr = f->type->nr;
    uint64_t *sp0 = g_sp;
    if (sp0 + np + nr + 2 > stk_end) return WA_TRAP_STACK;
    memcpy(sp0, args, (size_t)np * 8);
    int rc = run(f, sp0 + np);
    if (rc == WA_OK) memcpy(args, sp0, (size_t)nr * 8);
    g_sp = sp0;
    return rc;
}

/* ======================= instances ======================= */
static int lerr(char *err, size_t n, const char *fmt, ...) {
    if (err && n) { va_list ap; va_start(ap, fmt); vsnprintf(err, n, fmt, ap); va_end(ap); }
    return 0;
}
void wa_instance_free(wa_instance *in) {
    if (!in) return;
    free(in->funcs); free(in->own); free(in->tables); free(in->mems); free(in->globals); free(in->edrop); free(in->ddrop);
    wa_module_unref(in->mod);
    free(in);
}
static void free_defined(wa_instance *in) {
    wa_module *m = in->mod;
    for (uint32_t i = m->nimptables; i < m->ntables; i++) if (in->tables[i] && !in->tables[i]->host) wa_table_free(in->tables[i]);
    for (uint32_t i = m->nimpmems; i < m->nmems; i++) if (in->mems[i] && !in->mems[i]->host) wa_memory_unref(in->mems[i]);
    for (uint32_t i = m->nimpglobals; i < m->nglobals; i++) if (in->globals[i] && !in->globals[i]->host) free(in->globals[i]);
}
wa_instance *wa_instance_new(wa_module *m, const wa_extern *imp, char *err, size_t el) {
    wa_instance *in = calloc(1, sizeof *in);
    if (!in) return NULL;
    in->mod = m; m->refs++;
    in->nfuncs = m->nfuncs; in->ntables = m->ntables; in->nmems = m->nmems; in->nglobals = m->nglobals;
    in->funcs = calloc(m->nfuncs + 1, sizeof *in->funcs);
    in->own = calloc(m->nfuncs + 1, sizeof *in->own);
    in->tables = calloc(m->ntables + 1, sizeof *in->tables);
    in->mems = calloc(m->nmems + 1, sizeof *in->mems);
    in->globals = calloc(m->nglobals + 1, sizeof *in->globals);
    in->edrop = calloc(m->nelems + 1, 1);
    in->ddrop = calloc(m->ndatas + 1, 1);
    if (!in->funcs || !in->own || !in->tables || !in->mems || !in->globals || !in->edrop || !in->ddrop) { lerr(err, el, "out of memory"); goto bad; }
    uint32_t fi = 0;
    for (uint32_t i = 0; i < m->nimports; i++) {
        const wa_import *im = &m->imports[i];
        const wa_extern *x = &imp[i];
        if (x->kind != im->kind) { lerr(err, el, "import #%u \"%.*s\" \"%.*s\": kind mismatch", i, (int)im->modlen, im->mod, (int)im->namelen, im->name); goto bad; }
        switch (im->kind) {
        case WA_EXT_FUNC:
            in->own[fi] = (wa_func){&m->types[im->idx], in, fi, x->host};
            if (x->func) {
                if (!wa_type_eq(x->func->type, &m->types[im->idx])) { lerr(err, el, "import #%u \"%.*s\" \"%.*s\": imported function does not match the expected type", i, (int)im->modlen, im->mod, (int)im->namelen, im->name); goto bad; }
                in->funcs[fi] = x->func;
            } else in->funcs[fi] = &in->own[fi];
            fi++;
            break;
        case WA_EXT_TABLE: {
            wa_table *t = x->table;
            if (t->type != im->type || t->size < im->min || (im->max != WA_NOMAX && (t->max == WA_NOMAX || t->max > im->max))) {
                lerr(err, el, "import #%u \"%.*s\" \"%.*s\": table import has a larger maximum size or smaller initial size than expected (incompatible import type)", i, (int)im->modlen, im->mod, (int)im->namelen, im->name); goto bad;
            }
            in->tables[im->idx] = t;
            break;
        }
        case WA_EXT_MEMORY: {
            wa_memory *mm = x->mem;
            uint64_t pages = mm->size / WA_PAGE;
            if (pages < im->min || (im->max != WA_NOMAX && (mm->max == WA_NOMAX || mm->max > im->max))) {
                lerr(err, el, "import #%u \"%.*s\" \"%.*s\": memory import has %s than expected (incompatible import type)", i, (int)im->modlen, im->mod, (int)im->namelen, im->name, pages < im->min ? "a smaller initial size" : "a larger maximum size"); goto bad;
            }
            in->mems[im->idx] = mm;
            break;
        }
        case WA_EXT_GLOBAL: {
            wa_global *g = x->glob;
            if (g->type != im->type || g->mut != im->mut) { lerr(err, el, "import #%u \"%.*s\" \"%.*s\": imported global does not match the expected %s", i, (int)im->modlen, im->mod, (int)im->namelen, im->name, g->type != im->type ? "type" : "mutability"); goto bad; }
            in->globals[im->idx] = g;
            break;
        }
        }
    }
    for (uint32_t i = m->nimpfuncs; i < m->nfuncs; i++) { in->own[i] = (wa_func){&m->types[m->ftype[i]], in, i, NULL}; in->funcs[i] = &in->own[i]; }
    for (uint32_t i = m->nimptables; i < m->ntables; i++)
        if (!(in->tables[i] = wa_table_new(m->tables[i].type, m->tables[i].min, m->tables[i].max))) { lerr(err, el, "could not allocate table"); goto bad; }
    for (uint32_t i = m->nimpmems; i < m->nmems; i++)
        if (!(in->mems[i] = wa_memory_new(m->mems[i].min, m->mems[i].max))) { lerr(err, el, "could not allocate memory"); goto bad; }
    for (uint32_t i = m->nimpglobals; i < m->nglobals; i++) {
        wa_globdef *g = &m->globals[i];
        in->globals[i] = wa_global_new(g->type, g->mut, 0);
        if (!in->globals[i]) { lerr(err, el, "out of memory"); goto bad; }
        in->globals[i]->v = const_eval(in, g->init, g->initlen);
    }
    return in;
bad:
    free_defined(in);
    wa_instance_free(in);
    return NULL;
}
int wa_instance_init(wa_instance *in) {
    wa_module *m = in->mod;
    for (uint32_t i = 0; i < m->nelems; i++) {
        wa_elem *e = &m->elems[i];
        if (e->mode == SEG_ACTIVE) {
            uint64_t off = U32(const_eval(in, e->off, e->offlen));
            wa_table *T = in->tables[e->table];
            if (off + e->n > T->size) return WA_TRAP_TABLE;
            for (uint32_t k = 0; k < e->n; k++) T->e[off + k] = e->f[k] == NONE ? NULL : in->funcs[e->f[k]];
        }
        if (e->mode != SEG_PASSIVE) in->edrop[i] = 1;
    }
    for (uint32_t i = 0; i < m->ndatas; i++) {
        wa_data *d = &m->datas[i];
        if (d->mode != SEG_ACTIVE) continue;
        uint64_t off = U32(const_eval(in, d->off, d->offlen));
        wa_memory *M = in->mems[0];
        if (off + d->len > M->size) return WA_TRAP_MEM;
        if (d->len) memcpy(M->base + off, m->b + d->data, d->len);
        in->ddrop[i] = 1;
    }
    if (m->start != NONE) {
        uint64_t none[1];
        return wa_invoke(in->funcs[m->start], none);
    }
    return WA_OK;
}
