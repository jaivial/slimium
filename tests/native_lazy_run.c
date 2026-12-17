/* Differential runner for the QuickJS-ng lazy-compilation patch (tests/native_lazy.sh).
   Usage: native_lazy_run LAZY_MIN [-m] file.js
   Evaluates file.js (as a module with -m) with js_lazy_min = LAZY_MIN (-1 = eager, 0 = every
   eligible function lazy), runs pending jobs and prints what the script print()s, followed by
   any uncaught exception and its stack. The shell test compares eager and lazy output.
   Env LAZY_SPILL=1: keep the script text in an unlinked temp file (the engine's setting);
   FN_SOURCE=N: js_fn_source_max; LAZY_STATS=1: print stub counters on stderr at the end. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "quickjs.h"
#include <unistd.h>

extern int js_lazy_min;
extern int js_lazy_spill_fd;
extern int js_fn_source_max;
extern long js_lazy_stats[4];

static JSValue js_print(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    for (int i = 0; i < argc; i++) {
        const char *s = JS_ToCString(ctx, argv[i]);
        fputs(i ? " " : "", stdout);
        fputs(s ? s : "<?>", stdout);
        JS_FreeCString(ctx, s);
    }
    fputc('\n', stdout);
    return JS_UNDEFINED;
}

/* $gc() forces a collection so stubs and compiled code are exercised by the cycle collector */
static JSValue js_gc(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val; (void)argc; (void)argv;
    JS_RunGC(JS_GetRuntime(ctx));
    return JS_UNDEFINED;
}

/* $eval(src) evaluates a new global script (its own lazy source) */
static JSValue js_evalscript(JSContext *ctx, JSValueConst this_val, int argc, JSValueConst *argv) {
    (void)this_val;
    size_t n;
    const char *s = argc ? JS_ToCStringLen(ctx, &n, argv[0]) : NULL;
    if (!s) return JS_EXCEPTION;
    JSValue r = JS_Eval(ctx, s, n, "evalscript.js", JS_EVAL_TYPE_GLOBAL);
    JS_FreeCString(ctx, s);
    return r;
}

static void dump_exc(JSContext *ctx) {
    JSValue e = JS_GetException(ctx);
    const char *s = JS_ToCString(ctx, e);
    printf("uncaught: %s\n", s ? s : "?");
    JS_FreeCString(ctx, s);
    if (JS_IsObject(e)) {
        JSValue st = JS_GetPropertyStr(ctx, e, "stack");
        if (JS_IsString(st)) { s = JS_ToCString(ctx, st); printf("%s", s ? s : ""); JS_FreeCString(ctx, s); }
        JS_FreeValue(ctx, st);
    }
    JS_FreeValue(ctx, e);
}

int main(int argc, char **argv) {
    if (argc < 3) { fprintf(stderr, "usage: %s LAZY_MIN [-m] file.js\n", argv[0]); return 2; }
    js_lazy_min = atoi(argv[1]);
    js_fn_source_max = getenv("FN_SOURCE") ? atoi(getenv("FN_SOURCE")) : -1;
    if (getenv("LAZY_SPILL")) {
        char tmpl[] = "/tmp/native-lazy-spill.XXXXXX";
        js_lazy_spill_fd = mkstemp(tmpl);
        if (js_lazy_spill_fd >= 0) unlink(tmpl);
    }
    int module = argc > 3 && !strcmp(argv[2], "-m");
    const char *path = argv[argc - 1];
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return 2; }
    fseek(f, 0, SEEK_END); long n = ftell(f); fseek(f, 0, SEEK_SET);
    char *buf = malloc((size_t)n + 1);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); return 2; }
    buf[n] = 0; fclose(f);

    JSRuntime *rt = JS_NewRuntime();
    JSContext *ctx = JS_NewContext(rt);
    JSValue g = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, g, "print", JS_NewCFunction(ctx, js_print, "print", 1));
    JS_SetPropertyStr(ctx, g, "$gc", JS_NewCFunction(ctx, js_gc, "$gc", 0));
    JS_SetPropertyStr(ctx, g, "$eval", JS_NewCFunction(ctx, js_evalscript, "$eval", 1));
    JS_FreeValue(ctx, g);
    JSValue r = JS_Eval(ctx, buf, (size_t)n, path, module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    int rc = 0;
    if (JS_IsException(r)) { dump_exc(ctx); rc = 1; }
    JS_FreeValue(ctx, r);
    for (;;) {
        JSContext *c1;
        int k = JS_ExecutePendingJob(rt, &c1);
        if (k <= 0) { if (k < 0) { dump_exc(c1); rc = 1; } break; }
    }
    if (getenv("LAZY_STATS"))
        fprintf(stderr, "stubs %ld compiled %ld\n", js_lazy_stats[0], js_lazy_stats[1]);
    free(buf);
    JS_FreeContext(ctx);
    JS_FreeRuntime(rt);
    return rc;
}
