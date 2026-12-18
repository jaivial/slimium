/* slimium-native: the WebAssembly JS API on QuickJS, backed by the interpreter in wasm.c.
 * Cost when a page never touches WebAssembly: one accessor on the global object. The first
 * access compiles the API layer (js/wasm_api.js, bytecode cached per process) and hands it the
 * host functions below; the interpreter's stack is mapped on the first call into wasm.
 *
 * Object model: every native object (module, instance, memory, table, global) is owned by one
 * JS handle object of its own class; links between them are strong JS references that the
 * handles report in gc_mark, so cycles (instance <-> table <-> exported function) are collected.
 * Exported functions are callable objects of class "Function" (JSClassDef.call), cached per
 * instance so the same wasm function is always the same JS object. */
#include "ne.h"
#include "wasm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const char ne_wasm_js[];
extern const unsigned int ne_wasm_js_len;

typedef struct { JSValue ce, le, re; } wctx;   /* CompileError, LinkError, RuntimeError of a context */
typedef struct { JSValue *v; uint32_t n, cap; } vlist;
typedef struct inst_h { wa_instance *in; JSContext *ctx; JSValue obj; JSValue *hostfn, *fnobj; vlist refs; } inst_h;
typedef struct mem_h { wa_memory *m; JSValue obj, buf; uint32_t gen; uint64_t size; } mem_h;
typedef struct tab_h { wa_table *t; JSValue obj; vlist owners; } tab_h;
typedef struct glob_h { wa_global *g; JSValue obj; vlist owners; } glob_h;
typedef struct fn_h { wa_func *f; JSValue inst; } fn_h;

static JSClassID cls_mod, cls_inst, cls_mem, cls_tab, cls_glob, cls_fn;
static uint8_t *api_bc; static size_t api_bc_len;

static void vl_add(JSContext *ctx, vlist *l, JSValueConst v) {
    for (uint32_t i = 0; i < l->n; i++) if (JS_VALUE_GET_PTR(l->v[i]) == JS_VALUE_GET_PTR(v)) return;
    if (l->n == l->cap) { uint32_t c = l->cap ? l->cap * 2 : 4; JSValue *n = realloc(l->v, c * sizeof *n); if (!n) return; l->v = n; l->cap = c; }
    l->v[l->n++] = JS_DupValue(ctx, v);
}
static void vl_free(JSRuntime *rt, vlist *l) { for (uint32_t i = 0; i < l->n; i++) JS_FreeValueRT(rt, l->v[i]); free(l->v); l->v = NULL; l->n = l->cap = 0; }
static void vl_mark(JSRuntime *rt, vlist *l, JS_MarkFunc *mf) { for (uint32_t i = 0; i < l->n; i++) JS_MarkValue(rt, l->v[i], mf); }

/* ---------------- classes ---------------- */
static void mod_fin(JSRuntime *rt, JSValueConst v) { (void)rt; wa_module_unref(JS_GetOpaque(v, cls_mod)); }
static void inst_fin(JSRuntime *rt, JSValueConst v) {
    inst_h *h = JS_GetOpaque(v, cls_inst);
    if (!h) return;
    uint32_t n = h->in ? h->in->nfuncs : 0;
    for (uint32_t i = 0; i < n; i++) { JS_FreeValueRT(rt, h->hostfn[i]); JS_FreeValueRT(rt, h->fnobj[i]); }
    vl_free(rt, &h->refs);
    free(h->hostfn); free(h->fnobj);
    wa_instance_free(h->in);
    free(h);
}
static void inst_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mf) {
    inst_h *h = JS_GetOpaque(v, cls_inst);
    if (!h) return;
    uint32_t n = h->in ? h->in->nfuncs : 0;
    for (uint32_t i = 0; i < n; i++) { JS_MarkValue(rt, h->hostfn[i], mf); JS_MarkValue(rt, h->fnobj[i], mf); }
    vl_mark(rt, &h->refs, mf);
}
static void mem_fin(JSRuntime *rt, JSValueConst v) {
    mem_h *h = JS_GetOpaque(v, cls_mem);
    if (!h) return;
    JS_FreeValueRT(rt, h->buf);
    h->m->host = NULL;
    wa_memory_unref(h->m);
    free(h);
}
static void mem_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mf) { mem_h *h = JS_GetOpaque(v, cls_mem); if (h) JS_MarkValue(rt, h->buf, mf); }
static void tab_fin(JSRuntime *rt, JSValueConst v) { tab_h *h = JS_GetOpaque(v, cls_tab); if (h) { vl_free(rt, &h->owners); wa_table_free(h->t); free(h); } }
static void tab_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mf) { tab_h *h = JS_GetOpaque(v, cls_tab); if (h) vl_mark(rt, &h->owners, mf); }
static void glob_fin(JSRuntime *rt, JSValueConst v) { glob_h *h = JS_GetOpaque(v, cls_glob); if (h) { vl_free(rt, &h->owners); free(h->g); free(h); } }
static void glob_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mf) { glob_h *h = JS_GetOpaque(v, cls_glob); if (h) vl_mark(rt, &h->owners, mf); }
static void fn_fin(JSRuntime *rt, JSValueConst v) { fn_h *h = JS_GetOpaque(v, cls_fn); if (h) { JS_FreeValueRT(rt, h->inst); free(h); } }
static void fn_mark(JSRuntime *rt, JSValueConst v, JS_MarkFunc *mf) { fn_h *h = JS_GetOpaque(v, cls_fn); if (h) JS_MarkValue(rt, h->inst, mf); }
static JSValue fn_call(JSContext *ctx, JSValueConst fobj, JSValueConst this_val, int argc, JSValueConst *argv, int flags);
static void sync_mems(JSContext *ctx, wa_instance *in);

static wctx *W(JSContext *ctx) { void **s = ne_js_slot(ctx); return s ? *s : NULL; }
static JSValue throw_err(JSContext *ctx, int kind, const char *msg) {   /* 0 compile, 1 link, 2 runtime */
    wctx *w = W(ctx);
    if (!w) return JS_ThrowTypeError(ctx, "%s", msg);
    JSValue m = JS_NewString(ctx, msg);
    JSValue e = JS_CallConstructor(ctx, kind == 0 ? w->ce : kind == 1 ? w->le : w->re, 1, (JSValueConst *)&m);
    JS_FreeValue(ctx, m);
    if (JS_IsException(e)) return e;
    return JS_Throw(ctx, e);
}
static JSValue throw_trap(JSContext *ctx, int rc) {
    if (rc == WA_TRAP_HOST) return JS_EXCEPTION;   /* the JS exception of the import is pending */
    if (rc == WA_TRAP_STACK) return JS_ThrowRangeError(ctx, "Maximum call stack size exceeded");
    return throw_err(ctx, 2, wa_trap_str(rc));
}

/* ---------------- value conversion ---------------- */
static JSValue fn_wrap(JSContext *ctx, wa_func *f);
static JSValue to_js(JSContext *ctx, uint64_t v, uint8_t t) {
    switch (t) {
    case WA_I32: return JS_NewInt32(ctx, (int32_t)(uint32_t)v);
    case WA_I64: return JS_NewBigInt64(ctx, (int64_t)v);
    case WA_F32: { float f; uint32_t u = (uint32_t)v; memcpy(&f, &u, 4); return JS_NewFloat64(ctx, f); }
    case WA_F64: { double d; memcpy(&d, &v, 8); return JS_NewFloat64(ctx, d); }
    default: return v ? fn_wrap(ctx, (wa_func *)(uintptr_t)v) : JS_NULL;
    }
}
static int to_wasm(JSContext *ctx, JSValueConst val, uint8_t t, uint64_t *out) {
    switch (t) {
    case WA_I32: { int32_t i; if (JS_ToInt32(ctx, &i, val)) return -1; *out = (uint32_t)i; return 0; }
    case WA_I64: { int64_t i; if (JS_ToBigInt64(ctx, &i, val)) return -1; *out = (uint64_t)i; return 0; }
    case WA_F32: { double d; if (JS_ToFloat64(ctx, &d, val)) return -1; float f = (float)d; uint32_t u; memcpy(&u, &f, 4); *out = u; return 0; }
    case WA_F64: { double d; if (JS_ToFloat64(ctx, &d, val)) return -1; memcpy(out, &d, 8); return 0; }
    default: {
        if (JS_IsNull(val)) { *out = 0; return 0; }
        fn_h *h = JS_GetOpaque(val, cls_fn);
        if (!h) { JS_ThrowTypeError(ctx, "type incompatibility when transforming from/to JS"); return -1; }
        *out = (uint64_t)(uintptr_t)h->f;
        return 0;
    }
    }
}

/* exported function object for f (cached per owning instance) */
static JSValue fn_wrap(JSContext *ctx, wa_func *f) {
    inst_h *ih = f->inst->host;
    if (!JS_IsUndefined(ih->fnobj[f->idx])) return JS_DupValue(ctx, ih->fnobj[f->idx]);
    JSValue proto = JS_GetFunctionProto(ctx);
    JSValue o = JS_NewObjectProtoClass(ctx, proto, cls_fn);
    JS_FreeValue(ctx, proto);
    if (JS_IsException(o)) return o;
    fn_h *h = calloc(1, sizeof *h);
    if (!h) { JS_FreeValue(ctx, o); return JS_ThrowOutOfMemory(ctx); }
    h->f = f; h->inst = JS_DupValue(ctx, ih->obj);
    JS_SetOpaque(o, h);
    char nm[16]; snprintf(nm, sizeof nm, "%u", f->idx);
    JS_DefinePropertyValueStr(ctx, o, "length", JS_NewInt32(ctx, (int32_t)f->type->np), JS_PROP_CONFIGURABLE);
    JS_DefinePropertyValueStr(ctx, o, "name", JS_NewString(ctx, nm), JS_PROP_CONFIGURABLE);
    ih->fnobj[f->idx] = JS_DupValue(ctx, o);
    return o;
}

#define NARGS 16
static JSValue fn_call(JSContext *ctx, JSValueConst fobj, JSValueConst this_val, int argc, JSValueConst *argv, int flags) {
    (void)this_val;
    if (flags & JS_CALL_FLAG_CONSTRUCTOR) return JS_ThrowTypeError(ctx, "not a constructor");
    fn_h *h = JS_GetOpaque(fobj, cls_fn);
    if (!h) return JS_ThrowTypeError(ctx, "not a function");
    const wa_functype *t = h->f->type;
    uint32_t n = t->np > t->nr ? t->np : t->nr;
    uint64_t abuf[NARGS], *a = n <= NARGS ? abuf : malloc(n * 8);
    if (!a) return JS_ThrowOutOfMemory(ctx);
    for (uint32_t i = 0; i < t->np; i++)
        if (to_wasm(ctx, (int)i < argc ? argv[i] : JS_UNDEFINED, t->p[i], &a[i])) { if (a != abuf) free(a); return JS_EXCEPTION; }
    JSValue keep = JS_DupValue(ctx, fobj);   /* the instance must outlive the call */
    int rc = wa_invoke(h->f, a);
    sync_mems(ctx, h->f->inst);
    JSValue r;
    if (rc) r = throw_trap(ctx, rc);
    else if (t->nr == 0) r = JS_UNDEFINED;
    else if (t->nr == 1) r = to_js(ctx, a[0], t->r[0]);
    else {
        r = JS_NewArray(ctx);
        for (uint32_t i = 0; i < t->nr; i++) JS_SetPropertyUint32(ctx, r, i, to_js(ctx, a[i], t->r[i]));
    }
    JS_FreeValue(ctx, keep);
    if (a != abuf) free(a);
    return r;
}

/* wasm -> JS import call */
static int host_call(wa_func *f, uint64_t *a) {
    inst_h *ih = f->inst->host;
    JSContext *ctx = ih->ctx;
    const wa_functype *t = f->type;
    JSValue sv[NARGS], *argv = t->np <= NARGS ? sv : malloc(t->np * sizeof *argv);
    if (!argv) { JS_ThrowOutOfMemory(ctx); return WA_TRAP_HOST; }
    for (uint32_t i = 0; i < t->np; i++) argv[i] = to_js(ctx, a[i], t->p[i]);
    sync_mems(ctx, f->inst);
    JSValue fn = JS_DupValue(ctx, ih->hostfn[f->idx]);
    JSValue r = JS_Call(ctx, fn, JS_UNDEFINED, (int)t->np, (JSValueConst *)argv);
    JS_FreeValue(ctx, fn);
    for (uint32_t i = 0; i < t->np; i++) JS_FreeValue(ctx, argv[i]);
    if (argv != sv) free(argv);
    if (JS_IsException(r)) return WA_TRAP_HOST;
    int bad = 0;
    if (t->nr == 1) bad = to_wasm(ctx, r, t->r[0], &a[0]);
    else if (t->nr > 1) {
        int64_t len = 0;
        if (JS_GetLength(ctx, r, &len)) bad = -1;
        else if (len != (int64_t)t->nr) { JS_ThrowTypeError(ctx, "multi-return length mismatch"); bad = -1; }
        for (uint32_t i = 0; i < t->nr && !bad; i++) {
            JSValue x = JS_GetPropertyUint32(ctx, r, i);
            bad = to_wasm(ctx, x, t->r[i], &a[i]);
            JS_FreeValue(ctx, x);
        }
    }
    JS_FreeValue(ctx, r);
    return bad ? WA_TRAP_HOST : 0;
}

/* ---------------- handles ---------------- */
static JSValue new_handle(JSContext *ctx, JSClassID cls, void *opaque) {
    JSValue o = JS_NewObjectClass(ctx, (int)cls);
    if (JS_IsException(o)) return o;
    JS_SetOpaque(o, opaque);
    return o;
}
static JSValue mem_wrap(JSContext *ctx, wa_memory *m) {
    if (m->host) return JS_DupValue(ctx, ((mem_h *)m->host)->obj);
    mem_h *h = calloc(1, sizeof *h);
    if (!h) return JS_ThrowOutOfMemory(ctx);
    h->m = m; h->buf = JS_UNDEFINED;
    JSValue o = new_handle(ctx, cls_mem, h);
    if (JS_IsException(o)) { free(h); return o; }
    h->obj = o; m->host = h;
    return o;
}
static JSValue tab_wrap(JSContext *ctx, wa_table *t) {
    if (t->host) return JS_DupValue(ctx, ((tab_h *)t->host)->obj);
    tab_h *h = calloc(1, sizeof *h);
    if (!h) return JS_ThrowOutOfMemory(ctx);
    h->t = t;
    JSValue o = new_handle(ctx, cls_tab, h);
    if (JS_IsException(o)) { free(h); return o; }
    h->obj = o; t->host = h;
    return o;
}
static JSValue glob_wrap(JSContext *ctx, wa_global *g) {
    if (g->host) return JS_DupValue(ctx, ((glob_h *)g->host)->obj);
    glob_h *h = calloc(1, sizeof *h);
    if (!h) return JS_ThrowOutOfMemory(ctx);
    h->g = g;
    JSValue o = new_handle(ctx, cls_glob, h);
    if (JS_IsException(o)) { free(h); return o; }
    h->obj = o; g->host = h;
    return o;
}
static void *buf_realloc(JSRuntime *rt, void *opaque, void *ptr, size_t size) {
    (void)rt; (void)ptr;
    if (!size) wa_memory_unref(opaque);
    return NULL;   /* wasm memory buffers cannot be resized from JS */
}
/* the memory's current ArrayBuffer; a grow (from JS or from wasm) detaches the old one */
static JSValue mem_buffer(JSContext *ctx, mem_h *h, int force) {
    wa_memory *m = h->m;
    if (!force && !JS_IsUndefined(h->buf) && h->gen == m->gen && h->size == m->size) return JS_DupValue(ctx, h->buf);
    if (!JS_IsUndefined(h->buf)) { JS_DetachArrayBuffer(ctx, h->buf); JS_FreeValue(ctx, h->buf); h->buf = JS_UNDEFINED; }
    JSValue b = JS_NewArrayBuffer(ctx, m->base, (size_t)m->size, 0, buf_realloc, m, false);
    if (JS_IsException(b)) return b;
    m->refs++;
    h->buf = JS_DupValue(ctx, b); h->gen = m->gen; h->size = m->size;
    return b;
}

/* a memory.grow executed by wasm detaches the old buffer as soon as JS can observe it: when
 * the call returns to JS or before wasm calls a JS import */
static void sync_mems(JSContext *ctx, wa_instance *in) {
    for (uint32_t i = 0; i < in->nmems; i++) {
        mem_h *h = in->mems[i]->host;
        if (h && !JS_IsUndefined(h->buf) && (h->gen != h->m->gen || h->size != h->m->size)) {
            JS_DetachArrayBuffer(ctx, h->buf); JS_FreeValue(ctx, h->buf); h->buf = JS_UNDEFINED;
        }
    }
}

/* ---------------- host functions for js/wasm_api.js ---------------- */
static const uint8_t *argbytes(JSContext *ctx, JSValueConst v, size_t *n) {
    uint8_t *p = JS_GetUint8Array(ctx, n, v);
    return p;
}
static JSValue nw_init(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    if (argc < 3) return JS_UNDEFINED;
    void **slot = ne_js_slot(ctx);
    if (!slot) return JS_UNDEFINED;
    wctx *w = *slot;
    if (!w) { w = calloc(1, sizeof *w); if (!w) return JS_ThrowOutOfMemory(ctx); *slot = w; }
    else { JS_FreeValue(ctx, w->ce); JS_FreeValue(ctx, w->le); JS_FreeValue(ctx, w->re); }
    w->ce = JS_DupValue(ctx, argv[0]); w->le = JS_DupValue(ctx, argv[1]); w->re = JS_DupValue(ctx, argv[2]);
    return JS_UNDEFINED;
}
static JSValue nw_compile(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    size_t n; const uint8_t *b = argbytes(ctx, argv[0], &n);
    if (!b) return JS_EXCEPTION;
    char err[320];
    wa_module *m = wa_compile(b, n, err, sizeof err);
    if (!m) { char msg[360]; snprintf(msg, sizeof msg, "WebAssembly.Module(): %s", err); return throw_err(ctx, 0, msg); }
    JSValue o = new_handle(ctx, cls_mod, m);
    if (JS_IsException(o)) wa_module_unref(m);
    return o;
}
static JSValue nw_validate(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    size_t n; const uint8_t *b = argbytes(ctx, argv[0], &n);
    if (!b) return JS_EXCEPTION;
    wa_module *m = wa_compile(b, n, NULL, 0);
    wa_module_unref(m);
    return JS_NewBool(ctx, m != NULL);
}
static JSValue nw_imports(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    wa_module *m = JS_GetOpaque(argv[0], cls_mod);
    if (!m) return JS_ThrowTypeError(ctx, "not a module");
    JSValue a = JS_NewArray(ctx);
    for (uint32_t i = 0; i < wa_nimports(m); i++) {
        const wa_import *im = wa_import_at(m, i);
        JSValue e = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, e, 0, JS_NewStringLen(ctx, im->mod, im->modlen));
        JS_SetPropertyUint32(ctx, e, 1, JS_NewStringLen(ctx, im->name, im->namelen));
        JS_SetPropertyUint32(ctx, e, 2, JS_NewInt32(ctx, im->kind));
        JS_SetPropertyUint32(ctx, a, i, e);
    }
    return a;
}
static JSValue nw_exports(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    wa_module *m = JS_GetOpaque(argv[0], cls_mod);
    if (!m) return JS_ThrowTypeError(ctx, "not a module");
    JSValue a = JS_NewArray(ctx);
    for (uint32_t i = 0; i < wa_nexports(m); i++) {
        const wa_export *x = wa_export_at(m, i);
        JSValue e = JS_NewArray(ctx);
        JS_SetPropertyUint32(ctx, e, 0, JS_NewStringLen(ctx, x->name, x->namelen));
        JS_SetPropertyUint32(ctx, e, 1, JS_NewInt32(ctx, x->kind));
        JS_SetPropertyUint32(ctx, a, i, e);
    }
    return a;
}
static JSValue nw_custom(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    wa_module *m = JS_GetOpaque(argv[0], cls_mod);
    if (!m) return JS_ThrowTypeError(ctx, "not a module");
    size_t wl; const char *want = JS_ToCStringLen(ctx, &wl, argv[1]);
    if (!want) return JS_EXCEPTION;
    JSValue a = JS_NewArray(ctx);
    uint32_t k = 0;
    for (uint32_t i = 0; i < wa_ncustom(m); i++) {
        const char *nm; uint32_t nl, dl; const uint8_t *d;
        wa_custom_at(m, i, &nm, &nl, &d, &dl);
        if (nl == wl && !memcmp(nm, want, wl)) JS_SetPropertyUint32(ctx, a, k++, JS_NewArrayBufferCopy(ctx, d, dl));
    }
    JS_FreeCString(ctx, want);
    return a;
}
/* instantiate(module, values[]) -> [instanceHandle, [name, kind, value, ...]] */
static JSValue nw_instantiate(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    wa_module *m = JS_GetOpaque(argv[0], cls_mod);
    if (!m) return JS_ThrowTypeError(ctx, "not a module");
    uint32_t ni = wa_nimports(m);
    wa_extern *ex = calloc(ni + 1, sizeof *ex);
    JSValue *tmpglob = calloc(ni + 1, sizeof *tmpglob);   /* globals made from plain numbers */
    if (!ex || !tmpglob) { free(ex); free(tmpglob); return JS_ThrowOutOfMemory(ctx); }
    for (uint32_t i = 0; i < ni; i++) tmpglob[i] = JS_UNDEFINED;
    JSValue ret = JS_EXCEPTION, vals = argv[1];
    char err[400];
    wa_instance *in = NULL;
    for (uint32_t i = 0; i < ni; i++) {
        const wa_import *im = wa_import_at(m, i);
        JSValue v = JS_GetPropertyUint32(ctx, vals, i);
        ex[i].kind = im->kind;
        int ok = 1;
        switch (im->kind) {
        case WA_EXT_FUNC: {
            fn_h *fh = JS_GetOpaque(v, cls_fn);
            if (fh) ex[i].func = fh->f;
            else if (JS_IsFunction(ctx, v)) ex[i].host = (void *)1;
            else ok = 0;
            break;
        }
        case WA_EXT_TABLE: { tab_h *th = JS_GetOpaque(v, cls_tab); if (th) ex[i].table = th->t; else ok = 0; break; }
        case WA_EXT_MEMORY: { mem_h *mh = JS_GetOpaque(v, cls_mem); if (mh) ex[i].mem = mh->m; else ok = 0; break; }
        case WA_EXT_GLOBAL: {
            glob_h *gh = JS_GetOpaque(v, cls_glob);
            if (gh) { ex[i].glob = gh->g; break; }
            int num = JS_IsNumber(v), big = JS_IsBigInt(v);
            if (im->mut || (!num && !big) || (im->type == WA_I64) != big || im->type == WA_FUNCREF) {
                JS_FreeValue(ctx, v);
                snprintf(err, sizeof err, "WebAssembly.Instance(): Import #%u \"%.*s\" \"%.*s\": global import must be a %s", i, (int)im->modlen, im->mod, (int)im->namelen, im->name,
                         im->mut ? "WebAssembly.Global object (mutable)" : im->type == WA_I64 ? "BigInt or WebAssembly.Global" : "number or WebAssembly.Global");
                throw_err(ctx, 1, err);
                goto out;
            }
            uint64_t x;
            if (to_wasm(ctx, v, im->type, &x)) { JS_FreeValue(ctx, v); goto out; }
            wa_global *g = wa_global_new(im->type, 0, x);
            if (!g) { JS_FreeValue(ctx, v); JS_ThrowOutOfMemory(ctx); goto out; }
            tmpglob[i] = glob_wrap(ctx, g);
            if (JS_IsException(tmpglob[i])) { free(g); tmpglob[i] = JS_UNDEFINED; JS_FreeValue(ctx, v); goto out; }
            ex[i].glob = g;
            break;
        }
        }
        JS_FreeValue(ctx, v);
        if (!ok) {
            snprintf(err, sizeof err, "WebAssembly.Instance(): Import #%u \"%.*s\" \"%.*s\": %s", i, (int)im->modlen, im->mod, (int)im->namelen, im->name,
                     im->kind == WA_EXT_FUNC ? "function import requires a callable" : im->kind == WA_EXT_TABLE ? "table import requires a WebAssembly.Table" : "memory import must be a WebAssembly.Memory object");
            throw_err(ctx, 1, err);
            goto out;
        }
    }
    char lerr[300];
    in = wa_instance_new(m, ex, lerr, sizeof lerr);
    if (!in) {
        snprintf(err, sizeof err, "WebAssembly.Instance(): %s", lerr);
        if (!strncmp(lerr, "could not allocate", 18) || !strcmp(lerr, "out of memory")) JS_ThrowRangeError(ctx, "%s", err);
        else throw_err(ctx, 1, err);
        goto out;
    }
    inst_h *ih = calloc(1, sizeof *ih);
    if (ih) { ih->hostfn = malloc((in->nfuncs + 1) * sizeof(JSValue)); ih->fnobj = malloc((in->nfuncs + 1) * sizeof(JSValue)); }
    JSValue io = JS_EXCEPTION;
    if (ih && ih->hostfn && ih->fnobj) {
        for (uint32_t i = 0; i < in->nfuncs; i++) { ih->hostfn[i] = JS_UNDEFINED; ih->fnobj[i] = JS_UNDEFINED; }
        io = new_handle(ctx, cls_inst, ih);
    }
    if (JS_IsException(io)) {
        if (ih) { free(ih->hostfn); free(ih->fnobj); free(ih); }
        /* defined objects are not wrapped yet and an instance never frees them: do it here */
        for (uint32_t i = 0; i < in->ntables; i++) if (!in->tables[i]->host) wa_table_free(in->tables[i]);
        for (uint32_t i = 0; i < in->nmems; i++) if (!in->mems[i]->host) wa_memory_unref(in->mems[i]);
        for (uint32_t i = 0; i < in->nglobals; i++) if (!in->globals[i]->host) free(in->globals[i]);
        wa_instance_free(in);
        JS_ThrowOutOfMemory(ctx); goto out;
    }
    ih->in = in; ih->ctx = ctx; in->host = ih;
    ih->obj = io;
    /* own every object the instance uses (wraps the ones it defined) */
    for (uint32_t i = 0, fi = 0; i < ni; i++) {
        const wa_import *im = wa_import_at(m, i);
        if (im->kind != WA_EXT_FUNC) continue;
        if (ex[i].host) {
            JSValue v = JS_GetPropertyUint32(ctx, vals, i);
            ih->hostfn[fi] = v;
            in->own[fi].host = &ih->hostfn[fi];
        } else vl_add(ctx, &ih->refs, ((inst_h *)ex[i].func->inst->host)->obj);
        fi++;
    }
    for (uint32_t i = 0; i < in->nmems; i++) { JSValue h = mem_wrap(ctx, in->mems[i]); if (!JS_IsException(h)) { vl_add(ctx, &ih->refs, h); JS_FreeValue(ctx, h); } }
    for (uint32_t i = 0; i < in->ntables; i++) {
        JSValue h = tab_wrap(ctx, in->tables[i]);
        if (JS_IsException(h)) continue;
        vl_add(ctx, &ih->refs, h);
        vl_add(ctx, &((tab_h *)in->tables[i]->host)->owners, io);
        JS_FreeValue(ctx, h);
    }
    for (uint32_t i = 0; i < in->nglobals; i++) {
        JSValue h = glob_wrap(ctx, in->globals[i]);
        if (JS_IsException(h)) continue;
        vl_add(ctx, &ih->refs, h);
        if (in->globals[i]->type == WA_FUNCREF) vl_add(ctx, &((glob_h *)in->globals[i]->host)->owners, io);
        JS_FreeValue(ctx, h);
    }
    int rc = wa_instance_init(in);
    if (rc) { JS_FreeValue(ctx, io); throw_trap(ctx, rc); goto out; }
    JSValue xs = JS_NewArray(ctx);
    uint32_t k = 0;
    for (uint32_t i = 0; i < wa_nexports(m); i++) {
        const wa_export *x = wa_export_at(m, i);
        JSValue v;
        switch (x->kind) {
        case WA_EXT_FUNC: v = fn_wrap(ctx, in->funcs[x->idx]); break;
        case WA_EXT_TABLE: v = tab_wrap(ctx, in->tables[x->idx]); break;
        case WA_EXT_MEMORY: v = mem_wrap(ctx, in->mems[x->idx]); break;
        default: v = glob_wrap(ctx, in->globals[x->idx]); break;
        }
        JS_SetPropertyUint32(ctx, xs, k++, JS_NewStringLen(ctx, x->name, x->namelen));
        JS_SetPropertyUint32(ctx, xs, k++, JS_NewInt32(ctx, x->kind));
        JS_SetPropertyUint32(ctx, xs, k++, v);
    }
    ret = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, ret, 0, io);
    JS_SetPropertyUint32(ctx, ret, 1, xs);
out:
    for (uint32_t i = 0; i < ni; i++) JS_FreeValue(ctx, tmpglob[i]);
    free(tmpglob); free(ex);
    return ret;
}
static JSValue nw_memNew(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    double mn, mx;
    if (JS_ToFloat64(ctx, &mn, argv[0]) || JS_ToFloat64(ctx, &mx, argv[1])) return JS_EXCEPTION;
    wa_memory *m = wa_memory_new((uint32_t)mn, mx < 0 ? WA_NOMAX : (uint32_t)mx);
    if (!m) return JS_ThrowRangeError(ctx, "WebAssembly.Memory(): could not allocate memory");
    JSValue o = mem_wrap(ctx, m);
    if (JS_IsException(o)) wa_memory_unref(m);
    return o;
}
static JSValue nw_memBuffer(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    mem_h *h = JS_GetOpaque(argv[0], cls_mem);
    if (!h) return JS_ThrowTypeError(ctx, "not a memory");
    return mem_buffer(ctx, h, 0);
}
static JSValue nw_memGrow(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    mem_h *h = JS_GetOpaque(argv[0], cls_mem);
    double d;
    if (!h) return JS_ThrowTypeError(ctx, "not a memory");
    if (JS_ToFloat64(ctx, &d, argv[1])) return JS_EXCEPTION;
    int64_t r = d > 65536 ? -1 : wa_memory_grow(h->m, (uint32_t)d);
    if (r < 0) return JS_ThrowRangeError(ctx, "WebAssembly.Memory.grow(): Maximum memory size exceeded");
    if (!JS_IsUndefined(h->buf)) { JSValue b = mem_buffer(ctx, h, 1); JS_FreeValue(ctx, b); }
    return JS_NewInt64(ctx, r);
}
static JSValue nw_memInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    mem_h *h = JS_GetOpaque(argv[0], cls_mem);
    if (!h) return JS_ThrowTypeError(ctx, "not a memory");
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt64(ctx, (int64_t)(h->m->size / WA_PAGE)));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewInt64(ctx, h->m->max == WA_NOMAX ? -1 : (int64_t)h->m->max));
    return a;
}
static int fn_arg(JSContext *ctx, JSValueConst v, wa_func **f) {
    if (JS_IsNull(v) || JS_IsUndefined(v)) { *f = NULL; return 0; }
    fn_h *h = JS_GetOpaque(v, cls_fn);
    if (!h) { JS_ThrowTypeError(ctx, "WebAssembly.Table: Argument must be null or a WebAssembly exported function"); return -1; }
    *f = h->f;
    return 0;
}
static void tab_own(JSContext *ctx, tab_h *th, wa_func *f) { if (f) vl_add(ctx, &th->owners, ((inst_h *)f->inst->host)->obj); }
static JSValue nw_tabNew(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    double mn, mx; wa_func *init;
    if (JS_ToFloat64(ctx, &mn, argv[0]) || JS_ToFloat64(ctx, &mx, argv[1]) || fn_arg(ctx, argv[2], &init)) return JS_EXCEPTION;
    wa_table *t = wa_table_new(WA_FUNCREF, (uint32_t)mn, mx < 0 ? WA_NOMAX : (uint32_t)mx);
    if (!t) return JS_ThrowRangeError(ctx, "WebAssembly.Table(): could not allocate table");
    for (uint32_t i = 0; i < t->size; i++) t->e[i] = init;
    JSValue o = tab_wrap(ctx, t);
    if (JS_IsException(o)) { wa_table_free(t); return o; }
    tab_own(ctx, t->host, init);
    return o;
}
static JSValue nw_tabLength(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    tab_h *h = JS_GetOpaque(argv[0], cls_tab);
    if (!h) return JS_ThrowTypeError(ctx, "not a table");
    return JS_NewInt64(ctx, h->t->size);
}
static JSValue nw_tabGet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    tab_h *h = JS_GetOpaque(argv[0], cls_tab);
    double i;
    if (!h) return JS_ThrowTypeError(ctx, "not a table");
    if (JS_ToFloat64(ctx, &i, argv[1])) return JS_EXCEPTION;
    if (i < 0 || i >= h->t->size) return JS_ThrowRangeError(ctx, "WebAssembly.Table.get(): invalid address %.0f in funcref table of size %u", i, h->t->size);
    wa_func *f = h->t->e[(uint32_t)i];
    return f ? fn_wrap(ctx, f) : JS_NULL;
}
static JSValue nw_tabSet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    tab_h *h = JS_GetOpaque(argv[0], cls_tab);
    double i; wa_func *f;
    if (!h) return JS_ThrowTypeError(ctx, "not a table");
    if (JS_ToFloat64(ctx, &i, argv[1]) || fn_arg(ctx, argv[2], &f)) return JS_EXCEPTION;
    if (i < 0 || i >= h->t->size) return JS_ThrowRangeError(ctx, "WebAssembly.Table.set(): invalid address %.0f in funcref table of size %u", i, h->t->size);
    h->t->e[(uint32_t)i] = f;
    tab_own(ctx, h, f);
    return JS_UNDEFINED;
}
static JSValue nw_tabGrow(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    tab_h *h = JS_GetOpaque(argv[0], cls_tab);
    double d; wa_func *f;
    if (!h) return JS_ThrowTypeError(ctx, "not a table");
    if (JS_ToFloat64(ctx, &d, argv[1]) || fn_arg(ctx, argv[2], &f)) return JS_EXCEPTION;
    int64_t r = d > 10000000 ? -1 : wa_table_grow(h->t, (uint32_t)d, f);
    if (r < 0) return JS_ThrowRangeError(ctx, "WebAssembly.Table.grow(): failed to grow table by %.0f", d);
    tab_own(ctx, h, f);
    return JS_NewInt64(ctx, r);
}
static JSValue nw_globNew(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    int32_t t; uint64_t v;
    if (JS_ToInt32(ctx, &t, argv[0])) return JS_EXCEPTION;
    if (to_wasm(ctx, argv[2], (uint8_t)t, &v)) return JS_EXCEPTION;
    wa_global *g = wa_global_new((uint8_t)t, (uint8_t)JS_ToBool(ctx, argv[1]), v);
    if (!g) return JS_ThrowOutOfMemory(ctx);
    JSValue o = glob_wrap(ctx, g);
    if (JS_IsException(o)) { free(g); return o; }
    if (t == WA_FUNCREF && v) vl_add(ctx, &((glob_h *)g->host)->owners, ((inst_h *)((wa_func *)(uintptr_t)v)->inst->host)->obj);
    return o;
}
static JSValue nw_globGet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    glob_h *h = JS_GetOpaque(argv[0], cls_glob);
    if (!h) return JS_ThrowTypeError(ctx, "not a global");
    return to_js(ctx, h->g->v, h->g->type);
}
static JSValue nw_globSet(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    glob_h *h = JS_GetOpaque(argv[0], cls_glob);
    uint64_t v;
    if (!h) return JS_ThrowTypeError(ctx, "not a global");
    if (to_wasm(ctx, argv[1], h->g->type, &v)) return JS_EXCEPTION;
    h->g->v = v;
    if (h->g->type == WA_FUNCREF && v) vl_add(ctx, &h->owners, ((inst_h *)((wa_func *)(uintptr_t)v)->inst->host)->obj);
    return JS_UNDEFINED;
}
static JSValue nw_globInfo(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc;
    glob_h *h = JS_GetOpaque(argv[0], cls_glob);
    if (!h) return JS_ThrowTypeError(ctx, "not a global");
    JSValue a = JS_NewArray(ctx);
    JS_SetPropertyUint32(ctx, a, 0, JS_NewInt32(ctx, h->g->type));
    JS_SetPropertyUint32(ctx, a, 1, JS_NewBool(ctx, h->g->mut));
    return a;
}
static JSValue nw_stats(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    return JS_NewInt64(ctx, (int64_t)wa_code_bytes());
}

static const JSCFunctionListEntry nw_funcs[] = {
    JS_CFUNC_DEF("init", 3, nw_init), JS_CFUNC_DEF("compile", 1, nw_compile), JS_CFUNC_DEF("validate", 1, nw_validate),
    JS_CFUNC_DEF("imports", 1, nw_imports), JS_CFUNC_DEF("exports", 1, nw_exports), JS_CFUNC_DEF("customSections", 2, nw_custom),
    JS_CFUNC_DEF("instantiate", 2, nw_instantiate),
    JS_CFUNC_DEF("memNew", 2, nw_memNew), JS_CFUNC_DEF("memBuffer", 1, nw_memBuffer), JS_CFUNC_DEF("memGrow", 2, nw_memGrow), JS_CFUNC_DEF("memInfo", 1, nw_memInfo),
    JS_CFUNC_DEF("tabNew", 3, nw_tabNew), JS_CFUNC_DEF("tabLength", 1, nw_tabLength), JS_CFUNC_DEF("tabGet", 2, nw_tabGet), JS_CFUNC_DEF("tabSet", 3, nw_tabSet), JS_CFUNC_DEF("tabGrow", 3, nw_tabGrow),
    JS_CFUNC_DEF("globNew", 3, nw_globNew), JS_CFUNC_DEF("globGet", 1, nw_globGet), JS_CFUNC_DEF("globSet", 2, nw_globSet), JS_CFUNC_DEF("globInfo", 1, nw_globInfo),
    JS_CFUNC_DEF("codeBytes", 0, nw_stats),
};

/* ---------------- lazy global ---------------- */
static int classes_ready;
static void classes_init(JSRuntime *rt) {
    if (classes_ready) return;
    static const struct { JSClassID *id; JSClassDef def; } C[] = {
        {&cls_mod, {"WebAssemblyModuleHandle", mod_fin, NULL, NULL, NULL}},
        {&cls_inst, {"WebAssemblyInstanceHandle", inst_fin, inst_mark, NULL, NULL}},
        {&cls_mem, {"WebAssemblyMemoryHandle", mem_fin, mem_mark, NULL, NULL}},
        {&cls_tab, {"WebAssemblyTableHandle", tab_fin, tab_mark, NULL, NULL}},
        {&cls_glob, {"WebAssemblyGlobalHandle", glob_fin, glob_mark, NULL, NULL}},
        {&cls_fn, {"Function", fn_fin, fn_mark, fn_call, NULL}},
    };
    for (size_t i = 0; i < sizeof C / sizeof C[0]; i++) { JS_NewClassID(rt, C[i].id); JS_NewClass(rt, *C[i].id, &C[i].def); }
    wa_host_call = host_call;
    wa_interrupt = ne_js_interrupted;
    classes_ready = 1;
}
static JSValue materialize(JSContext *ctx) {
    classes_init(JS_GetRuntime(ctx));
    JSValue fn;
    if (!api_bc) {
        extern int js_lazy_min;   /* vendored QuickJS-ng patch: serialized below, no lazy stubs */
        int lazy = js_lazy_min; js_lazy_min = -1;
        fn = JS_Eval(ctx, ne_wasm_js, ne_wasm_js_len, "slimium-native:wasm_api.js", JS_EVAL_TYPE_GLOBAL | JS_EVAL_FLAG_COMPILE_ONLY);
        js_lazy_min = lazy;
        if (JS_IsException(fn)) return fn;
        api_bc = JS_WriteObject(ctx, &api_bc_len, fn, JS_WRITE_OBJ_BYTECODE);
    } else fn = JS_ReadObject(ctx, api_bc, api_bc_len, JS_READ_OBJ_BYTECODE);
    if (JS_IsException(fn)) return fn;
    JSValue factory = JS_EvalFunction(ctx, fn);
    if (JS_IsException(factory)) return factory;
    JSValue nw = JS_NewObject(ctx);
    JS_SetPropertyFunctionList(ctx, nw, nw_funcs, (int)(sizeof nw_funcs / sizeof nw_funcs[0]));
    JSValue ns = JS_Call(ctx, factory, JS_UNDEFINED, 1, (JSValueConst *)&nw);
    JS_FreeValue(ctx, nw); JS_FreeValue(ctx, factory);
    return ns;
}
static JSValue wasm_get(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JSValue ns = materialize(ctx);
    if (JS_IsException(ns)) return ns;
    JSValue g = JS_GetGlobalObject(ctx);
    JS_DefinePropertyValueStr(ctx, g, "WebAssembly", JS_DupValue(ctx, ns), JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_FreeValue(ctx, g);
    return ns;
}
static JSValue wasm_set(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    JSValue g = JS_GetGlobalObject(ctx);
    JS_DefinePropertyValueStr(ctx, g, "WebAssembly", argc ? JS_DupValue(ctx, argv[0]) : JS_UNDEFINED, JS_PROP_WRITABLE | JS_PROP_CONFIGURABLE);
    JS_FreeValue(ctx, g);
    return JS_UNDEFINED;
}
void ne_wasm_install(JSContext *ctx) {
    JSValue g = JS_GetGlobalObject(ctx);
    JSAtom a = JS_NewAtom(ctx, "WebAssembly");
    JS_DefinePropertyGetSet(ctx, g, a, JS_NewCFunction(ctx, wasm_get, "get WebAssembly", 0), JS_NewCFunction(ctx, wasm_set, "set WebAssembly", 1), JS_PROP_CONFIGURABLE);
    JS_FreeAtom(ctx, a);
    JS_FreeValue(ctx, g);
}
void ne_wasm_ctx_free(JSContext *ctx) {
    void **slot = ne_js_slot(ctx);
    wctx *w = slot ? *slot : NULL;
    if (!w) return;
    /* runs before JS_FreeContext */
    JS_FreeValue(ctx, w->ce); JS_FreeValue(ctx, w->le); JS_FreeValue(ctx, w->re);
    free(w);
    *slot = NULL;
}
