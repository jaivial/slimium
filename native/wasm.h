/* slimium-native WebAssembly runtime: a small in-process interpreter (C11, libc only).
 * Decodes and validates a module (type-checked like the spec), compiles each function body
 * lazily on its first call into a compact word code with resolved branches, and runs it on one
 * shared value stack (re-entrant: host imports may call back into wasm).
 * Supported: MVP + mutable-globals, sign-extension, non-trapping float-to-int, multi-value,
 * bulk memory, reference types (funcref; externref is not supported), extended-const.
 * Not supported: SIMD, threads/atomics, exceptions, tail calls, GC, memory64, multi-memory.
 * The QuickJS binding (the WebAssembly JS API) lives in ne_wasm.c; nothing here knows JS. */
#ifndef NE_WASM_H
#define NE_WASM_H
#include <stddef.h>
#include <stdint.h>

enum { WA_I32 = 0x7f, WA_I64 = 0x7e, WA_F32 = 0x7d, WA_F64 = 0x7c, WA_FUNCREF = 0x70, WA_EXTERNREF = 0x6f };
enum { WA_EXT_FUNC = 0, WA_EXT_TABLE = 1, WA_EXT_MEMORY = 2, WA_EXT_GLOBAL = 3 };
enum {
    WA_OK = 0, WA_TRAP_UNREACHABLE, WA_TRAP_MEM, WA_TRAP_DIV0, WA_TRAP_OVERFLOW, WA_TRAP_CONV,
    WA_TRAP_TABLE, WA_TRAP_NULL, WA_TRAP_SIG, WA_TRAP_STACK, WA_TRAP_HOST, WA_TRAP_INTERRUPT, WA_TRAP_OOM,
};
#define WA_PAGE 65536u
#define WA_NOMAX UINT32_MAX

typedef struct { uint32_t np, nr; const uint8_t *p, *r; } wa_functype;
typedef struct { const char *mod, *name; uint32_t modlen, namelen; uint8_t kind, type, mut; uint32_t idx, min, max; } wa_import;
typedef struct { const char *name; uint32_t namelen; uint8_t kind; uint32_t idx; } wa_export;

typedef struct wa_module wa_module;
typedef struct wa_instance wa_instance;

typedef struct wa_func {
    const wa_functype *type;
    wa_instance *inst;      /* owner (also for host functions) */
    uint32_t idx;           /* function index in inst->mod */
    void *host;             /* non-NULL: host (JS) function, called through wa_host_call */
} wa_func;
typedef struct wa_table { wa_func **e; uint32_t size, max; uint8_t type; void *host; } wa_table;
typedef struct wa_memory {
    uint8_t *base;          /* fixed for the memory's lifetime (address space reserved up front) */
    uint64_t size, reserved;
    uint32_t max;           /* pages, WA_NOMAX if none */
    uint32_t gen;           /* bumped on every grow */
    int refs;               /* owners: the JS handle + every ArrayBuffer over it */
    void *host;
} wa_memory;
typedef struct wa_global { uint64_t v; uint8_t type, mut; void *host; } wa_global;

struct wa_instance {
    wa_module *mod;
    uint32_t nfuncs, ntables, nmems, nglobals;
    wa_func **funcs;        /* imported wasm functions point into their own instance */
    wa_func *own;           /* one per module function index (host imports + defined) */
    wa_table **tables;
    wa_memory **mems;
    wa_global **globals;
    uint8_t *edrop, *ddrop;
    void *host;
};

/* import value for wa_instance_new: FUNC with func (a wasm function) or host (a JS function) */
typedef struct { uint8_t kind; wa_func *func; void *host; wa_table *table; wa_memory *mem; wa_global *glob; } wa_extern;

/* module: decode + validate (copies the bytes). NULL with a message in err on CompileError. */
wa_module *wa_compile(const uint8_t *b, size_t n, char *err, size_t errlen);
void wa_module_unref(wa_module *m);
uint32_t wa_nimports(const wa_module *m);
const wa_import *wa_import_at(const wa_module *m, uint32_t i);
uint32_t wa_nexports(const wa_module *m);
const wa_export *wa_export_at(const wa_module *m, uint32_t i);
const wa_functype *wa_functype_of(const wa_module *m, uint32_t funcidx);
const wa_functype *wa_type_at(const wa_module *m, uint32_t typeidx);
void wa_table_type(const wa_module *m, uint32_t idx, uint8_t *type, uint32_t *min, uint32_t *max);
void wa_memory_type(const wa_module *m, uint32_t idx, uint32_t *min, uint32_t *max);
void wa_global_type(const wa_module *m, uint32_t idx, uint8_t *type, uint8_t *mut);
uint32_t wa_ncustom(const wa_module *m);
void wa_custom_at(const wa_module *m, uint32_t i, const char **name, uint32_t *nl, const uint8_t **data, uint32_t *dl);
int wa_type_eq(const wa_functype *a, const wa_functype *b);

/* instance: link (NULL + err on LinkError), then the caller wraps the defined memories/tables/
 * globals (x->host == NULL), then wa_instance_init runs active segments + start (trap code). */
wa_instance *wa_instance_new(wa_module *m, const wa_extern *imports, char *err, size_t errlen);
int wa_instance_init(wa_instance *in);
void wa_instance_free(wa_instance *in);   /* not the memories/tables/globals: they have own owners */

wa_memory *wa_memory_new(uint32_t min, uint32_t max);
int64_t wa_memory_grow(wa_memory *m, uint32_t delta);   /* old size in pages or -1 */
void wa_memory_unref(wa_memory *m);
wa_table *wa_table_new(uint8_t type, uint32_t min, uint32_t max);
int64_t wa_table_grow(wa_table *t, uint32_t delta, wa_func *init);
void wa_table_free(wa_table *t);
wa_global *wa_global_new(uint8_t type, uint8_t mut, uint64_t v);

/* call: args holds the parameters on entry and the results on return (max(np, nr) slots).
 * i32 in the low 32 bits, f32 as bits, funcref as a wa_func pointer (0 = null). */
int wa_invoke(wa_func *f, uint64_t *args);
const char *wa_trap_str(int code);
extern int (*wa_host_call)(wa_func *f, uint64_t *args);   /* 0 or WA_TRAP_HOST */
extern int (*wa_interrupt)(void);                         /* non-zero: stop (budget) */
size_t wa_code_bytes(void);                               /* compiled code held, for stats */

#endif
