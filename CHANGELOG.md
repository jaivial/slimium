# Changelog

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
