# slimium-native: a no-render automation engine (`--engine native`)

`slimium start --engine native` runs **slimium-native** instead of Chromium: one small C11 process
that executes real page JavaScript (QuickJS-ng) against its own DOM, and speaks the subset of the
Chrome DevTools Protocol that slimium's commands use. There is no layout, paint, GPU, compositor
or multi-process model, so it has no pixels (no screenshots/PDF), but navigation, `eval`, `text`,
`html`, `snapshot`, `click`/`type`/`fill`/`press`, `wait`, cookies, storage, tabs, console and
network events work through the same CLI and MCP tools.

It is opt-in. The default Chromium path, its profiles, the governor and every existing test are
unchanged.

```sh
make                                   # builds slimium and build/slimium-native (NATIVE=0 to skip)
slimium start --engine native          # or: SLIM_ENGINE=native slimium start ; --engine c is an alias
slimium nav https://example.com
slimium snapshot ; slimium click '@e3' ; slimium text
slimium stop
```

MCP: `browser_start` with `{"engine": "native"}` (all other tools unchanged).

## Architecture

```
slimium (CLI / MCP, unchanged)  --CDP over WebSocket-->  slimium-native (1 process, 1 thread)
                                                         ├─ ne_cdp.c   /json/*, WS server, flatten sessions, Target/Browser/Storage
                                                         ├─ ne_page.c  pages, JS contexts, navigation/history, __ne host API
                                                         ├─ ne_net.c   HTTP/1.1 client, WebSocket client, cookie jar, gzip
                                                         ├─ ne_tls.c   TLS + AES via the system libssl/libcrypto (dlopen)
                                                         ├─ ne_html.c  HTML tokenizer + tree builder
                                                         ├─ ne_loop.c  poll(2) loop + timers
                                                         ├─ ne_wasm.c  WebAssembly JS API (lazy) over wasm.c, our interpreter
                                                         ├─ QuickJS-ng (vendored C, MIT) runs page JS
                                                         └─ dom.js     DOM + Web APIs in JS, compiled into the binary
```

* **C11 core** (`native/*.c`, ~4,000 lines, `-Werror`): event loop, DevTools server, networking,
  HTML parsing, page lifecycle, CDP routing, the `__ne` host functions (fetch, WebSocket, timers,
  cookies, storage, crypto primitives, HTML parse into a builder).
* **JavaScript engine**: QuickJS-ng v0.18.0, vendored unmodified except two RAM patches
  (function source limit and lazy function compilation, `native/vendor/quickjs/VENDOR.md`). It is C and MIT, ~1 MB of code; the only maintained small C
  engine that parses modern bundles (ES2023: classes, async/await, `?.`, BigInt, Proxy, modules).
* **DOM and Web APIs** (`native/js/*.js`, ~4,700 lines) run on QuickJS: Node/Element/Document,
  HTML element classes, forms (values, validation, submission), events (capture/bubble, default
  actions: links, submit, labels, checkboxes, Enter/Tab/Backspace), selectors (`:is/:not/:has/
  :nth-child(of)` ...), `innerHTML`/serialization, MutationObserver, URL, fetch/XHR/WebSocket/
  EventSource, Blob/File/FormData/streams, localStorage/sessionStorage, IndexedDB (persisted, shared with workers),
  Cache API (in memory), WebCrypto (digest SHA-1/256/384/512, HMAC, HKDF, PBKDF2, AES-GCM/CBC/CTR),
  a small Intl, custom elements, timers/rAF, history/location, dialogs. Writing these in JS on
  the embedded engine instead of as C bindings keeps the C side small and the object model in one
  heap. It is compiled once per process to bytecode and instantiated per document.
* **Web Workers** are further contexts on the same runtime and loop (see below).
* **Geometry without layout**: every rendered element (not `display:none`, which honours inline
  styles, `hidden`, and the author style sheets' `display`/`visibility`/`pointer-events`) owns a
  20 px row; its box spans its subtree's rows. `getBoundingClientRect`, `elementFromPoint`,
  scrolling and `Input.dispatchMouseEvent` use the same model, so slimium's "click at the element
  centre" reaches the element (or a descendant) exactly like in Chromium.
* **TLS**: implementing TLS 1.3 + X.509 validation from scratch is out of scope and would be a
  security liability, so https/wss use the system `libssl.so.3` loaded with `dlopen` on first use
  (the binary links only libc/libm/libdl; `http://`/`file://`-only work never maps libssl). AES for
  WebCrypto uses the same `libcrypto`. Certificates are verified (`SLIM_NATIVE_INSECURE=1` opts
  out). This is the one deviation from "libc + POSIX only", and it is a runtime dependency, not a
  build one.

## CDP contract

Implemented (everything slimium's commands send): `Browser.getVersion/close/getWindowForTarget/
setDownloadBehavior/grantPermissions`, `Target.*` (targets, attach with `flatten`, browser
contexts, discovery events), `Page.enable/navigate/reload/getNavigationHistory/
navigateToHistoryEntry/getFrameTree/addScriptToEvaluateOnNewDocument/getLayoutMetrics/
handleJavaScriptDialog/...` and their events (`loadEventFired`, `domContentEventFired`,
`frameNavigated`, `navigatedWithinDocument`, `lifecycleEvent`, dialog events),
`Runtime.evaluate/callFunctionOn/getProperties/awaitPromise/releaseObject(Group)/addBinding/
getHeapUsage` + `consoleAPICalled`/`exceptionThrown`/context events, `Input.dispatchMouseEvent/
dispatchKeyEvent/insertText/dispatchTouchEvent`, `DOM.getDocument/querySelector(All)/
getOuterHTML/resolveNode/describeNode/requestNode/getBoxModel/focus/...`, `Network.enable` events
(`requestWillBeSent`, `responseReceived`, `loadingFinished/Failed`, `webSocketCreated/Closed`),
`Network.setBlockedURLs/emulateNetworkConditions(offline)/*Cookies`, `Storage.*Cookies/
clearDataForOrigin`, `Emulation.setDeviceMetricsOverride/setUserAgentOverride/
setGeolocationOverride/setEmulatedMedia/...`, `HeapProfiler.collectGarbage`,
`Memory.simulatePressureNotification`, `DOMStorage.*`, `/json/version|list|new|close|protocol`.

Unsupported methods answer with a one-line error instead of pretending, e.g.
`Page.captureScreenshot` → `slimium-native: Page.captureScreenshot is not supported (no-render
engine: there are no pixels; use text/html/snapshot)`. Unknown methods: `'X' wasn't found`.

Not available: screenshots/PDF/screencast/recording, iframes' documents (`<iframe>` elements exist,
`contentDocument` is `null`), SharedWorker, WebAssembly SIMD/threads/exceptions (see below), service workers, media playback, WebGL/
canvas pixels (2D context calls are no-ops), `Fetch.*` interception, response bodies
(`Network.getResponseBody`), persistent Cache API (in memory per document). Cookies, localStorage and
IndexedDB persist in the user data dir (`~/.local/share/slimium/<session>-native`).
History entries created with `pushState` are restored by reloading their URL.

## RAM (measured 2026-12-17 on this machine)

Method: `bench/native/workload.py` drives the same CDP workload over one connection against each
engine (fresh process, no profile) and samples PSS of the engine's whole process tree from
`/proc/<pid>/smaps_rollup` every 100 ms. *idle* = 1 s after start; *loaded* = median of the last
1 s of samples at the steady point (fixture: 3 s after the page is ready; WhatsApp: navigation +
35 s for both engines); *peak* = max during load and scripted interaction; *after* = 2 s after the
interaction. Median of 3 runs. Obscura v0.2.9 `obscura-x86_64-linux-no-render` (V8 14.5) from the
release tarball, `serve --allow-private-network`. Raw runs: `bench/native/results/*.jsonl`.

**Local fixture** (`bench/native/www/index.html`: inline/external/dynamic scripts, timers, fetch,
XHR, WebSocket echo, cookies, localStorage, a 400-row list, a form; interaction = type, 2 clicks,
show panel, check, submit):

| engine | idle MB | loaded MB | peak MB | after MB | fixture checks | interaction |
|---|---:|---:|---:|---:|---|---|
| Obscura no-render | 23.9 | 43.6 | 51.7 | 51.7 | 7/8 (WebSocket never opens) | clicks by coordinates do not fire; form not submitted |
| **slimium-native** | **4.5** | **6.6** | **9.3** | **9.3** | 8/8 | all steps work |
| ratio | 5.3x less | 6.6x less | 5.6x less | 5.6x less | | |

**web.whatsapp.com/login** (load the QR page, then click "Log in with phone number"):

| engine | idle MB | loaded MB (t+35 s) | peak MB | after MB | what the page reached |
|---|---:|---:|---:|---:|---|
| Obscura no-render | 23.9 | 86.1 | 91.9 | 86.1 | static "Scan to log in" shell; no QR ref, no "Log in with phone number" link, click impossible |
| **slimium-native** | **4.3** | **72.8** | 97.8 | **74.9** | full login app: Noise handshake over `wss://web.whatsapp.com/ws/chat`, QR `data-ref` (`https://wa.me/settings/linked_devices#...`), phone form ("Enter phone number", country, `+34 600000000` typed) |

slimium-native is 15 % lower at steady state on WhatsApp while running strictly more of the app
(Obscura stops before the app's deferred bundles and never opens the socket). Its peak is 6 %
higher: it is the transient while the phone-login modules load (Obscura never loads them), and the
idle collector returns it within seconds. The slimium CLI process is unchanged by this engine.

Where the WhatsApp RAM goes (QuickJS heap, `__ne_mem()`): ~54 k compiled functions (bytecode
5 MB + function records 12 MB), 100 k atoms (7 MB), objects/properties (11 MB). QuickJS compiles
every function eagerly (V8 pre-parses lazily), so script-heavy apps pay for code they never run.
The RAM work in this engine: function source text kept only for functions <= 256 bytes
(`SLIM_NATIVE_FN_SOURCE`), idle cycle collection + `malloc_trim` when the heap grew by 8 MB
(`SLIM_NATIVE_GC_MB`), mmap for large buffers, bounded console/exception object handles, and a
CSS cascade that keeps only the properties that decide visibility and hit-testing (WhatsApp's
13 k-rule atomic sheet: 20 MB -> 1 MB), and lazy function compilation (below), which removed most
of the function cost.

## Lazy function compilation

QuickJS compiles every function of a script to bytecode when the script is evaluated. WhatsApp's
page and workers hold ~132 k functions, most of which never run. The vendored engine now keeps a
never-called nested function as a **stub** and compiles it on its first call (patch documented in
`native/vendor/quickjs/VENDOR.md`; `SLIM_NATIVE_LAZY`, default 64 bytes, -1 = off):

* The script is still parsed completely and every function's scopes are resolved as before, so
  syntax errors, hoisting, closure capture, TDZ, strict mode, `arguments`, `this`/`new.target`/
  `super` in arrows, private names and module bindings are decided exactly as in an eager compile.
  Then, for an eligible nested function, the bytecode is replaced by a stub with the same header
  (name, length, kind, flags, realm, line/column) and the same closure layout, plus the offset of
  its text. Its child functions are dropped with it.
* First call (`JS_CallInternal`, or the generator/async entry): the function text is parsed again
  inside a direct-eval style top level whose closure variables are the stub's, so every free name
  resolves to the same binding; the function object's `var_refs` are remapped to the new layout.
  The compiled bytecode is cached on the stub for the other closures made from it.
* Always compiled: top-level code, class constructors/static blocks/field initialisers, functions
  with a direct `eval` or under `with`/sloppy-eval variable objects, functions shorter than
  `SLIM_NATIVE_LAZY` bytes, `(function(){...})()` / `!function(){}()` / `(function(){}).call(...)`
  (called right away), direct-eval code, and dom.js/wasm_api.js (their bytecode is serialized).
* The text of a script with stubs is written to an unlinked file next to the profile
  (`SLIM_NATIVE_LAZY_SPILL`: directory, `0` = keep it in memory; skipped on tmpfs) and read back
  with `pread` on a first call, so it lives in the reclaimable page cache instead of the process.
  Freed scripts punch their range out of the file. In memory it would cost its size (32 MB on
  WhatsApp's QR page).
* `Function.prototype.toString` of a stub reads its text back (same 256-byte limit as before).
* `__ne_mem()` reports `lazy_stubs`, `lazy_compiled`, `lazy_src_size`, `lazy_spill_size`.

**RAM (measured 2026-12-17, PSS of the engine process, same machine back to back).** Before =
v0.5.0 (`3bdb95c`), after = this patch:

| workload | before | after | change |
|---|---:|---:|---:|
| fixture (`workload.py --site fixture`, median of 3), loaded / after | 7.0 / 9.6 MB | 7.0 / 9.6 MB | 0 |
| web.whatsapp.com/login (`workload.py --site whatsapp`, median of 3), loaded | 63.4 MB | 34.6 MB | -45 % |
| same, peak / after interaction | 99.9 / 73.5 MB | 67.5 / 47.0 MB | -32 % / -36 % |
| web.whatsapp.com first visit, QR page with its 3 workers, t+45 s (median of 3) | 158.8 MB | 93.6 MB | -41 % |
| same, JS heap used / functions / atoms | 117.4 MB / 131 k / 178 k | 64.2 MB / 41 k / 60 k | |
| same with `SLIM_NATIVE_LAZY_SPILL=0` (script text in memory) | 158.8 MB | 125.6 MB | -21 % |

On the QR page ~110 k functions stay stubs and ~7 k are compiled on first call. **Load time**:
`workload.py` load (navigation to ready) 2.07 s before, 2.08 s after (median); time from start to
the QR code (`[data-ref]`) 8.9 s before, 7.9 s after (median of 3; the first parse does the same
work, the second parse of called functions is offset by allocating far less).

**WebAssembly (measured 2026-12-17, same method, median of 3).** Before = `origin/main` (f7e2ac9),
after = this engine with WebAssembly; same machine, back to back:

| workload | build | idle MB | loaded MB | peak MB | after MB |
|---|---|---:|---:|---:|---:|
| fixture (never reads `WebAssembly`) | before | 4.3 | 6.7 | 9.3 | 9.3 |
| | after | 4.6 | 6.7 | 9.4 | 9.4 |
| web.whatsapp.com/login (QR + phone form) | before | 4.6 | 73.0 | 103.8 | 74.7 |
| | after | 4.3 | 72.7 | 105.0 | 74.8 |

Idle varies 4.3-4.6 run to run in both builds and WhatsApp's peak 101-106 MB, so neither moves
beyond noise. With `--wasm` the WhatsApp run then makes the page run its own wasm users (ML-KEM-1024
key pair, encapsulation and decapsulation through `WAKemModule` and liboqs; the url-spoof module):
+0.1 to +1.5 MB PSS (75.0 -> 76.5, 75.9 -> 76.0). One run got WhatsApp's heavier page variant
(101 MB loaded), where the same step loads further JS bundles and grows by 13 MB; that is JS, not
wasm. Read directly from `/proc/PID/smaps` with both modules live: liboqs' 16 MiB memory has 44 KB
resident, each url-spoof instance 40 KB, the interpreter stack 4 KB. Materialising the API on a
page costs +66 KB PSS, instantiating and calling a small module +15 KB. The RAM after linking and
the first history sync is measured once the phone is linked (see the PR).

Memory accounting: slimium-native is one process (`procs 1` in `slimium mem`/`status`); there is
no governor, keeper or zygote. `slimium mem` reports its PSS/RSS/USS and the JS heap per tab.

## WebAssembly

`WebAssembly` is a lazy global: a page that never reads it costs nothing (one accessor on the
global object). The first read compiles the API layer (`native/js/wasm_api.js`, ~200 lines, its
bytecode cached per process) and hands it the native side (`native/ne_wasm.c`); the interpreter's
value stack (8 MiB of address space) is mapped on the first call into wasm and committed only as
used.

**What WhatsApp Web needs** (measured on its current bundles): two modules, both fetched through
`WebAssembly.compileStreaming(fetch(url))` and instantiated with `WebAssembly.instantiate(module,
imports)`; `new WebAssembly.Instance(module)` and `instanceof WebAssembly.Memory` checks;
typed-array views over `memory.buffer`:

| module | size | used for | imports / features |
|---|---:|---|---|
| liboqs (`WALiboqsWasm`, Emscripten) | 37 KB | ML-KEM-1024 key exchange (`WAKemModule`) | 9 Emscripten imports (fd_*, resize_heap); MVP + sign-ext; memory 256 pages initial (16 MiB), max 32768 |
| url-spoof checks (`WAUrlSpoofChecksWasm`) | 92 KB | homoglyph checks of link hosts in messages | none; MVP + sign-ext + bulk memory (memory.copy/fill) |

Before using them it probes `validate()` for bulk memory and `ref.null func`, and instantiates a
module that passes an i64 as BigInt. No SIMD, threads, exceptions or tail calls. (The calls
feature loads a separate VoIP wasm with pthread workers; not supported.)

**Runtime choice.** Evaluated for RAM, size, coverage and fit:

* *wasm3* (MIT): small and lazy, but unmaintained since 2023; `m3_Call` restarts at the runtime's
  stack base, so a JS import that calls back into an export (Emscripten glue does) overwrites the
  caller's frames; no hook for the JS task budget; linear memory grows by `realloc`, which moves
  the base under live `ArrayBuffer` views.
* *WAMR fast-interp* (Apache-2.0 with LLVM exception): mature and complete, but a large CMake-
  configured tree (loader + interpreter + platform layer) and its fast interpreter pre-compiles
  the whole module at load (2-4x the code size in RAM).
* *own interpreter* (chosen): `native/wasm.c`, ~1,600 lines of C11 (libc only). It decodes and
  fully type-checks a module like the spec (so `validate()` and `CompileError` are real), keeps
  the module bytes, and compiles a function body into word code (resolved branch targets and stack
  heights) on its first call, so unused functions cost nothing. One shared value stack makes calls
  re-entrant (wasm -> JS import -> wasm export -> ...). Linear memory reserves its whole address
  range once (`PROT_NONE`, no RAM) and commits pages on grow: the base never moves and pages cost
  RAM only when touched (WhatsApp's liboqs asks for 16 MiB and touches ~1 MiB). Every 65,536
  backward branches/calls it polls the same deadline as QuickJS's interrupt handler, so
  `SLIM_NATIVE_JS_BUDGET_MS` stops an endless wasm loop with `RuntimeError: interrupted`.
  Binary cost: +64 KB (1,040,336 -> 1,105,992 bytes stripped).

Supported: the MVP, mutable globals, sign extension, non-trapping float-to-int, multi-value, bulk
memory, reference types for `funcref` (tables, `ref.*`, `table.*`), extended constant expressions;
the JS API: `validate/compile/instantiate/compileStreaming/instantiateStreaming`, `Module`
(`imports/exports/customSections`), `Instance`, `Memory` (`buffer` replaced and the old one
detached on grow, from JS or from wasm), `Table`, `Global`, `CompileError/LinkError/RuntimeError`
(traps -> `RuntimeError`, stack exhaustion -> `RangeError`), i64 <-> BigInt, JS exceptions thrown by
imports propagate unchanged through wasm frames. Correctness: results match V8 bit for bit on the
clang-built `numeric.wasm` and on both WhatsApp modules (ML-KEM-1024 key pair from a fixed seed,
60 url-spoof cases).

Not supported: SIMD (`v128`), threads/atomics/shared memory, exception handling, tail calls, GC
types, `externref`, memory64, multiple memories; such modules fail with a `CompileError` that names
the feature. Memories are limited to 32,767 pages (< 2 GiB, the QuickJS ArrayBuffer limit).
Compilation is synchronous (the promise APIs settle in a microtask). Speed: a tight integer loop
runs ~500 M wasm instructions/s here (20 M iterations of a ~12-instruction body in 0.46 s);
ML-KEM-1024 encapsulation takes ~5 ms.

## Web Workers

A dedicated worker is a **second QuickJS context on the same runtime, thread and poll loop** as
its page: no threads, no locks, no copy of the engine. Its timers, fetches and sockets are owned
by that context and run on the page's loop; a worker that is never created costs nothing. The
context runs its own bundle of dom.js parts (core + web APIs + Intl + IndexedDB + `dom_worker.js`:
no document, no layout, no page CDP), compiled once to bytecode on first use and reused.

* **Global scope**: `self`, `DedicatedWorkerGlobalScope`/`WorkerGlobalScope`, `name`, a worker
  `location` (the script URL), `postMessage`/`onmessage`/`addEventListener('message')`, `close()`,
  `importScripts()` (synchronous fetch + eval), module workers (`{type: 'module'}`: static and
  dynamic `import`, `import.meta.url`), `fetch`/XHR/WebSocket (with the page's cookies and UA),
  timers, `crypto`, `WebAssembly`, `indexedDB`, `BroadcastChannel`, `navigator.locks`,
  `MessageChannel`. No `document`/`window`/`localStorage`. Nested workers work.
* **Messages**: `postMessage` clones synchronously into the receiving realm and is delivered as a
  task there. Contexts share one runtime, so the clone reads the sender's objects directly: it is
  realm-agnostic (built-ins are recognised by their brand, engine classes by a registered symbol),
  handles cycles, Date/RegExp/Map/Set/ArrayBuffer/typed arrays/DataView/errors/Blob/File/CryptoKey,
  rejects functions and DOM nodes (`DataCloneError`), transfers `MessagePort`s (the port's peer
  is re-entangled with a new port in the receiving realm) and shares `WebAssembly.Module`s (the
  compiled module is not copied). Uncaught worker errors fire `error` (an `ErrorEvent` with
  message, filename, line) on the `Worker` object; a script that fails to load fires `error`.
* **IndexedDB is one store per origin**: the page's realm owns the backend (databases, sorted
  records, maintained indexes) and its workers reach the same object through the host, so a write
  in the worker is seen by the page at once and vice versa. Everything the backend keeps is made
  by its own functions, so a terminated worker leaves nothing of its realm behind. Readwrite
  transactions are ordered across contexts (a transaction waits for earlier overlapping ones);
  the key generator runs when a request executes. The databases are written to
  `<udd>/storage/<origin hash>.json` a moment after the last write (spaced at least 10x the cost
  of a save, 1-30 s) and when the document unloads (navigation, tab close, `slimium stop`,
  SIGTERM); a SIGKILL can lose the last seconds of writes.
* **`navigator.locks`** is one lock manager per origin in C, shared by pages and workers
  (exclusive/shared, `ifAvailable`, `steal`, `signal`, `query()`); a context that dies (worker
  terminated, document unloaded) loses its locks and its queued requests.
* **`BroadcastChannel`** reaches every same-origin context (pages and workers) of the process.
* `terminate()`/`close()` stop the worker at once (timers, fetches, sockets, ports, locks) and its
  context is freed on the next loop turn; workers die with their document.
* Not supported: `SharedWorker` (throws `NotSupportedError`), service workers, transferring
  ArrayBuffers without a copy (they are copied), OPFS (`navigator.storage.getDirectory`),
  `OffscreenCanvas` pixels, WebCodecs.
* `SLIM_NATIVE_DEBUG=1` logs worker creation/termination, the modules and `importScripts` a
  worker loads and worker console errors as `[worker N name] ...`; `SLIM_NATIVE_WORKER_INIT=1`
  also runs the page's `Page.addScriptToEvaluateOnNewDocument` scripts in workers (to hook an
  app's logger inside them).

**What WhatsApp Web needs** (measured on its current bundles, December 2026): three or four
dedicated workers per page: `WAWebBackendWorker` (module worker, `webworker_v4`; storage and the
backend bridge; required: without it storage initialisation fails and WhatsApp logs out with "A
database error occurred"), `WAWebFtsWorkerBundle` (classic, `importScripts`; full-text search;
also required for storage init), `RSTWebWorker` (classic) and `WAMediaWasmWorkerBundle` (classic,
3 MB of JS; media; uses OPFS, OffscreenCanvas and WebCodecs, which are missing here). It holds a
`-kill-switch-lock` Web Lock in the backend worker for the worker's lifetime and restarts the
worker whenever the page is granted that lock (so a stub `navigator.locks` that grants at once
makes it restart the worker ten times); it posts a compiled `WebAssembly.Module` to the worker
(url-spoof host checks); page and backend worker open the same IndexedDB databases. No
SharedWorker. With all of this, the linked-device replay gets past storage initialisation, opens
the chat socket with the stored credentials and runs the app-state and offline sync.

**RAM (measured 2026-12-17, PSS of the engine process).** Workers cost nothing until a page creates
one; a worker context with its dom.js bundle and nothing loaded is ~1 MB. WhatsApp's workers load a
lot of code (the backend worker alone ~70 k functions: QuickJS compiles every function eagerly):

| workload | before (no workers) | after |
|---|---:|---:|
| fixture (`bench/native/workload.py --site fixture`, median of 3, loaded) | 5.8 MB | 6.1 MB |
| web.whatsapp.com login, bench (t+~15 s; WhatsApp had not started its workers yet), after | 73.2 MB | 73.4 MB |
| web.whatsapp.com first visit, QR page at t+45 s with its 3 workers | 73 MB (workers fail) | 158 MB (JS heap 143 MB, 132 k functions) |
| linked-device replay, QR page after the server refused the old device (4 workers) | logs out | 84 MB |
| linked-device replay during app-state/offline sync (4 workers) | logs out | 193-252 MB (JS heap 125-177 MB) |

The cost is WhatsApp's worker code, not the worker machinery. These are eager-compilation numbers;
with lazy compilation the QR page with its workers is 94 MB (see "Lazy function compilation").

## Behaviour notes for agents (skill notes)

* Use `--engine native` for scraping, form filling and DOM-level QA where pixels do not matter and
  RAM does; use the default Chromium engine for screenshots, visual QA, iframes, SharedWorker, wasm
  SIMD/threads or anything that must match Chrome rendering.
* `shot`, `pdf`, `record`, `responsive` fail with a clear "no-render" error.
* Dialogs (`alert/confirm/prompt`) never block: they emit `Page.javascriptDialogOpening/Closed`
  and return accept/default (or the answer set with `Page.handleJavaScriptDialog`).
* `box=` values in `snapshot` come from the row model: use them to click, not to judge layout.
* Exceptions from page code are reported as `Runtime.exceptionThrown`; set `SLIM_NATIVE_DEBUG=1`
  to also log them (with stacks) to the session log.

## Environment

| variable | effect |
|---|---|
| `SLIM_ENGINE=native` | default engine for `slimium start` |
| `SLIM_NATIVE` | path of the slimium-native binary (default: next to slimium, then `build/`, then `PATH`) |
| `SLIM_NATIVE_UA` | User-Agent (default: Chrome 143 on Linux) |
| `SLIM_NATIVE_JS_BUDGET_MS` | longest single JS task before it is interrupted (default 30000) |
| `SLIM_NATIVE_FN_SOURCE` | keep function source text up to N bytes for `toString()` (default 256, -1 = all) |
| `SLIM_NATIVE_LAZY` | compile nested functions of at least N bytes on first call (default 64, -1 = compile everything when the script loads) |
| `SLIM_NATIVE_LAZY_SPILL` | directory for the unlinked file holding the text of lazily compiled scripts (default: the user-data-dir, else `~/.cache/slimium`; `0` = keep it in memory) |
| `SLIM_NATIVE_GC_MB` | heap growth that triggers an idle GC + trim (default 8, 0 = off) |
| `SLIM_NATIVE_LIBSSL` | libssl to dlopen (default `libssl.so.3`) |
| `SLIM_NATIVE_INSECURE=1` | do not verify TLS certificates |
| `SLIM_NATIVE_DEBUG=1` | log page errors, GC passes, IndexedDB opens/aborts, workers and the modules they load to stderr (the session log) |
| `SLIM_NATIVE_WORKER_INIT=1` | also run `Page.addScriptToEvaluateOnNewDocument` scripts in workers (debugging) |

## Tests and benchmark

* `tests/native.sh` (`make test-native`): 47 checks through the slimium CLI and MCP against the
  fixture server (`bench/native/fixture.py`, ports 9658/9659/8681 by default).
* `tests/native_lazy.sh` (also in `make test-native` and `make test`): lazy compilation. Every
  `tests/fixtures/lazy/*.js` (hoisting, closures, TDZ, `arguments`, generators/async, classes and
  private names, `super`, default params, `toString`, error stacks with line/column, eval/with,
  modules, early errors) runs eager and lazy (text in memory, in a spill file, and with the engine's
  64-byte/256-byte limits) through `build/native_lazy_run`; outputs must be identical and stubs must
  be created and compiled; plus one engine check (port 9667 by default). The same runner was used for
  a differential run of test262 (language, annexB, built-ins: 48,687 tests, 0 differences, also
  under ASan with the text spilled); test262 itself is not vendored.
* `tests/native_worker.sh` (also in `make test-native` and `make test`): 28 Web Worker checks
  against `tests/fixtures/worker/` (ports 9661/8683 by default): round trips and structured clone,
  importScripts, module workers, error events, failed loads, terminate/close, timers, nested
  workers, transferred MessagePorts, BroadcastChannel, Web Locks across contexts, IndexedDB shared
  by page and worker, workers freed with their document.
* `tests/native_wasm.sh` (also in `make test-native` and `make test`): 26 WebAssembly checks
  against `tests/fixtures/wasm/` (ports 9660/8682 by default); `make asan-native CC=clang` builds
  `build/asan/slimium-native` (run any native suite with `SLIM_NATIVE=` pointing at it).
* `bench/native/workload.py --engine obscura|native [--site fixture|whatsapp] [--runs 3]`.
