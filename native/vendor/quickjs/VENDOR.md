# Vendored QuickJS-ng

- Upstream: https://github.com/quickjs-ng/quickjs
- Version: v0.18.0, commit d7215b0ad3fc2c562e8317fd9bca058fd4863804 (tag v0.18.0, 2026-11-01)
- License: MIT (see LICENSE in this directory; Copyright Fabrice Bellard, Charlie Gordon, Ben Noordhuis and contributors)
- Files: the engine core only (quickjs.c/h, libregexp, libunicode, dtoa, cutils.h, list.h, builtin-*.h,
  quickjs-atom.h, quickjs-opcode.h, quickjs-c-atomics.h). Not vendored: quickjs-libc, qjs/qjsc, tests.
- Unmodified. Compiled only into build/slimium-native (never into the slimium launcher), with
  warnings silenced (`-w`) because it is third-party code; our own sources keep `-Werror`.

Why: slimium-native must execute real page JavaScript. Writing an ES2023 engine is out of scope;
QuickJS-ng is the smallest maintained C engine with modern syntax (classes, async/await, optional
chaining, BigInt, Proxy, modules). Alternatives considered: Bellard's QuickJS 2025-04 (similar size,
fewer web-compat fixes), mquickjs (ES5 subset: cannot parse modern bundles), Duktape/Elk/mjs (ES5
or smaller subsets). See docs/NATIVE.md.

## Local patch (the only one)

`quickjs.c` keeps a copy of every function's source text for `Function.prototype.toString`;
nested functions duplicate their parents' text, so a multi-megabyte bundle costs several times
its size. `int js_fn_source_max` (added near the includes, default `-1` = upstream behaviour)
skips storing the text of functions longer than N bytes; their `toString()` returns the
`function name() { [native code] }` form. slimium-native sets it from `SLIM_NATIVE_FN_SOURCE`
(default 256 here; see ne_page.c). Search for `slimium-native` in quickjs.c to see the three guarded sites.
