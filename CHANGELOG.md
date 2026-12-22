# Changelog

## 0.7.0 — 2026-12-22

### Changed
- MCP servers and launched browsers now share a per-user systemd slice: 400% CPU, 5 GiB memory high, 6 GiB memory max and 512 MiB swap. Launch affinity is restricted to up to four available logical CPUs.
- `--no-gov`, MCP `noGovernor` and native mode retain limits. `--cpu-quota off` disables only the per-scope quota. Restart existing servers and browsers to adopt the new defaults.
- Without a systemd user manager, only affinity applies. `SLIM_SCOPE=0` opts out of both. External browsers and processes moved by Chromium to its own app scope are not covered by the slice.

## 0.6.0 — 2026-12-18

### Added
- **Lazy function compilation in the vendored QuickJS-ng** (`SLIM_NATIVE_LAZY`, default 64 bytes; 0/-1 = off): functions not yet called stay as stubs and compile on first call; script source spills to an unlinked temp file instead of process memory (`SLIM_NATIVE_LAZY_SPILL`). Parsing, hoisting, closures and semantics unchanged (#18).
- `__ne_mem()` reports stub counts; error stacks are truncated and `reportError` no longer recurses when a page error handler throws (#18).

### Verified
- RAM (PSS): WhatsApp QR page with 3 workers 158.8 -> 97.9 MB (-38 %), login page 63.4 -> 34.6 MB (-45 %), logged-in chat list 334-404 -> 313-320 MB. Fixture unchanged (~6 MB). Load times unchanged (login 2.07 s; QR appears 8.9 -> 7.9 s).
- test262 (language, annexB, built-ins; 48,687 tests) identical eager vs lazy, also with spill and under ASan+UBSan. All local suites pass.

## 0.5.0 — 2026-12-17

## 0.5.0 — 2026-12-17

### Added
- **slimium-native: WebAssembly** — own lean C11 interpreter (`native/wasm.c`), lazy `WebAssembly` JS API (zero cost when unused), sign-extension and bulk memory; bit-identical to V8 on WhatsApp's ML-KEM-1024 and url-spoof modules (#16).
- **slimium-native: Web Workers** — dedicated workers as extra QuickJS contexts on the same event loop, structured-clone messaging with MessagePort transfer, `importScripts`, module workers, `BroadcastChannel`, a real `navigator.locks` manager, and one shared IndexedDB per origin for page and workers (#16).
- IndexedDB rewrite: sorted indexes, cross-context readwrite ordering, delayed saves (2,000 puts with a unique index 8.4 s -> 64 ms) (#16).

### Verified
- WhatsApp Web links (QR) and loads the chat list with `--engine native`. RAM: ~6 MB for pages without workers; WhatsApp with its 4 workers ~400 MB (QuickJS compiles all functions eagerly; lazy compilation is next).

### Known limits
- No SharedWorker, service workers, OPFS, OffscreenCanvas, WebCodecs, RSA-OAEP; worker imports load synchronously.

## 0.4.0 — 2026-12-17

### Added
- **`--engine native`** (alias `c`, `SLIM_ENGINE=native`, MCP `browser_start {"engine":"native"}`): `slimium-native`, a no-render C11 engine with vendored QuickJS-ng (MIT) running real page JavaScript, its own DevTools server, HTML parser, DOM/Web APIs (fetch/XHR/WebSocket, storage, IndexedDB, WebCrypto). Local fixture 6.6 MB PSS vs 43.6 MB for Obscura v0.2.9 no-render; WhatsApp login 72.8 vs 86.1 MB steady. No screenshots/PDF/recording, iframes, Workers or WebAssembly yet (#12). See docs/NATIVE.md.
- **`--no-webgl`** (Chromium: `--disable-3d-apis`, ~-7 MB) and **`--blind`** (no WebGL, no compositor frames, V8 lite; screenshots refused): automation-only Chromium sessions, -15..-18 % while browsing, -7..-10 % after a governor pass. MCP `noWebgl`/`blind`, env `SLIM_NO_WEBGL`/`SLIM_BLIND` (#13). See docs/BLIND.md.

### Fixed
- slimium-native persists IndexedDB per origin in the user data dir and keeps `CryptoKey` material through `structuredClone`, so apps that store keys in IndexedDB survive reloads and restarts (#14).

### Known limits
- WhatsApp Web with `--engine native` pairs, but the first history sync needs WebAssembly, which slimium-native does not implement yet. Use Chromium (`--blind`) for WhatsApp meanwhile.

## 0.3.2 — 2026-11-10
- Governor quiet wait, growth triggers, reclaim back-off; cu-slim keeps the frame-rate limit (#1).
