# Vendored QuickJS-ng

- Upstream: https://github.com/quickjs-ng/quickjs
- Version: v0.18.0, commit d7215b0ad3fc2c562e8317fd9bca058fd4863804 (tag v0.18.0, 2026-11-01)
- License: MIT (see LICENSE in this directory; Copyright Fabrice Bellard, Charlie Gordon, Ben Noordhuis and contributors)
- Files: the engine core only (quickjs.c/h, libregexp, libunicode, dtoa, cutils.h, list.h, builtin-*.h,
  quickjs-atom.h, quickjs-opcode.h, quickjs-c-atomics.h). Not vendored: quickjs-libc, qjs/qjsc, tests.
- Unmodified except the two slimium-native patches below. Compiled only into build/slimium-native (never into the slimium launcher), with
  warnings silenced (`-w`) because it is third-party code; our own sources keep `-Werror`.

Why: slimium-native must execute real page JavaScript. Writing an ES2023 engine is out of scope;
QuickJS-ng is the smallest maintained C engine with modern syntax (classes, async/await, optional
chaining, BigInt, Proxy, modules). Alternatives considered: Bellard's QuickJS 2025-04 (similar size,
fewer web-compat fixes), mquickjs (ES5 subset: cannot parse modern bundles), Duktape/Elk/mjs (ES5
or smaller subsets). See docs/NATIVE.md.

## Local patch 1: function source limit

`quickjs.c` keeps a copy of every function's source text for `Function.prototype.toString`;
nested functions duplicate their parents' text, so a multi-megabyte bundle costs several times
its size. `int js_fn_source_max` (added near the includes, default `-1` = upstream behaviour)
skips storing the text of functions longer than N bytes; their `toString()` returns the
`function name() { [native code] }` form. slimium-native sets it from `SLIM_NATIVE_FN_SOURCE`
(default 256 here; see ne_page.c). Search for `slimium-native` in quickjs.c to see the three guarded sites.

## Local patch 2: lazy function compilation

Search for `slimium-native` / `js_lazy` in quickjs.c. `int js_lazy_min` (default `-1` = upstream
behaviour) enables it; slimium-native sets it from `SLIM_NATIVE_LAZY` (default 64, ne_page.c).

- Parsing is unchanged: the whole script is parsed and every function's variables are resolved
  (`resolve_variables`) as upstream. `js_parse_function_decl2` records where each function starts
  (token offset/line/column, the `func_kind` argument) when the script text can be retained.
- `js_create_function`: after `resolve_variables`, an eligible nested function
  (`js_lazy_eligible`: has a parent, is a function declaration/expression, arrow, method, getter
  or setter, text >= `js_lazy_min` bytes, no direct eval, no `with`/eval variable object in its
  closure, not `(function(){})()`-style) becomes a stub (`js_create_lazy_stub`):
  a `JSFunctionBytecode` with `is_lazy`, the same header fields and closure variables, no code,
  followed by a `JSLazyFunc` (text offsets, cached compiled bytecode). Its children are freed.
- First call: `JS_CallInternal` and `async_func_init` call `js_lazy_materialize`, which compiles
  the stub once (`js_lazy_compile`: parse the function text inside a `JS_EVAL_TYPE_DIRECT`-style top
  level whose closure variables are a copy of the stub's, with `lazy_wrapper` suppressing the
  binding a declaration would create; the result's closure variables are all `JS_CLOSURE_REF` into
  the stub's list) and switches the object to the compiled bytecode, remapping its `var_refs`.
- Script text: `JSLazySrc`, refcounted by the stubs, stored after parsing only if a stub exists,
  either in memory or appended to `js_lazy_spill_fd` (set by the embedder; read with `pread`,
  freed ranges punched out with `fallocate`).
- Also: `Function.prototype.toString` of a stub reads its text (honouring `js_fn_source_max`);
  `JS_WriteObject` refuses stubs (slimium-native compiles its serialized bundles with
  `js_lazy_min = -1`); GC marks/frees the cached compiled bytecode; `js_lazy_stats` counters.
- Two small fixes needed for re-resolution to see the same bindings: an assignment to an outer
  `const` (compiled to a throw) still records the closure variable, and a private name captured
  from an outer class keeps its `var_kind` (private method/accessor).
- Verified with `tests/native_lazy.sh` and a differential test262 run (eager vs lazy, 0 differences).
