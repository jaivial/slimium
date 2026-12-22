# slimium

A Chromium-based browser for AI agents, written in C: the Chromium engine under a low-memory
process model, with every operation available from the command line, built to be cu's browser.

**13 tabs through cu: 225 MB, where Chromium takes 532** (steady footprint, median). Landing page:
<https://jaivial.github.io/slimium/> (source in [`site/`](site/index.html), deployed by
[`.github/workflows/pages.yml`](.github/workflows/pages.yml)).

- **Half the RAM or less.** Same Chromium 156 engine, low-memory process model ([docs/PROFILE.md](docs/PROFILE.md)) plus a
  tiny memory governor ([docs/GOVERNOR.md](docs/GOVERNOR.md)): idle GC + memory-pressure and cgroup proactive reclaim of
  the engine's file pages (private reflinked engine copy, own systemd scope, pid preserved).
- **Pixel-identical rendering.** Screenshots match stock Chromium (0.0% pixel diff on text/web fonts, images, canvas,
  SVG, CSS, WebGL, full page, Wikipedia).
- **Everything on the CLI.** One <300 KB C binary (libc only), ~2 MB RSS on ordinary commands; all 674 methods
  advertised by Chromium 156 are invocable, with live schema discovery ([docs/CDP.md](docs/CDP.md)).
- **Fast element workflows.** Compact snapshots with stable `@eN` refs, CSS/XPath/text/role/test-id/label locators,
  `act` action arrays and a persistent NDJSON `pipe` ([docs/INTERACTION.md](docs/INTERACTION.md)); act/pipe cut
  median action latency by 88.2%/87.4% versus batch ([docs/PERFORMANCE.md](docs/PERFORMANCE.md)).
- **Persistent user profiles.** Named, isolated browser profiles keep website login storage across browser/daemon
  restarts; `profile save/restore` also restores tabs and scroll ([docs/PROFILES.md](docs/PROFILES.md)).
- **MCP without process churn.** `slimium mcp` offers 24 closed-schema tools over one persistent CDP connection,
  plus generic CLI/batch/CDP forwarding ([docs/MCP.md](docs/MCP.md)).
- **Automation-only modes.** `slimium start --no-webgl` disables WebGL/3D APIs
  (2D screenshots still work); `slimium start --blind` (MCP `browser_start {blind:true}`)
  adds no compositor frames and V8 lite mode for text/DOM automation — 15-18 % less
  memory while browsing (7-10 % after a governor pass), with no screenshots or rAF
  ([docs/BLIND.md](docs/BLIND.md)).
- **Screenshots, video and responsive testing.** Capture PNG/JPEG/WebP, record MP4/WebM/AVI, resize the live page
  without reloading and capture several breakpoints ([docs/MEDIA.md](docs/MEDIA.md)).
- **Built for cu.** `CU_BROWSER=slimium-chrome` is a drop-in browser for cu: cu's 71-check suite passes
  ([docs/CU.md](docs/CU.md)); `cu-slim` is a second, isolated cu deployment wired to slimium.

## Results (isolated footprint = Pss_Anon + Pss_Shmem + union of resident file pages, MB)

| workload | stock | slimium | ratio |
| --- | ---: | ---: | ---: |
| 12 tabs, headless shell, one governor pass (new default) | 733 | **141** | **0.19x** |
| 15 tabs, headless shell, one governor pass | 894 (old slimium) | **181** | **0.20x** |
| 1 tab, headless shell, one governor pass | 404 (full engine) | **66** | **0.16x** |
| 12 tabs through cu-slim (lean engine), before the governor | 455 PSS | 317 PSS | 0.70x |
| through cu, 13 tabs, steady median — vs plain Chromium (cu compat mode) | 709 | 225 | **0.32x** |
| through cu, 13 tabs, steady median — vs cu's own fast-mode Chromium | 532 | 225 | **0.42x** |
| standalone, workload A, steady median (`slimium start` vs stock ELF) | 828-836 | 410 | 0.49x |

Profile `balanced` (default). `max` adds V8 lite mode and PartitionAlloc hardening off (215 MB through cu, 0.40x).
Numbers and method: [docs/LEAN.md](docs/LEAN.md), [docs/BENCHMARKS.md](docs/BENCHMARKS.md),
[docs/GOVERNOR.md](docs/GOVERNOR.md), [docs/CU.md](docs/CU.md).
Trade-offs: the first action after a reclaim pays +30-110 ms once; private engine copies (reflinks on btrfs);
a single renderer process (no site isolation), one raster thread and native form controls drawn with the shell's
own theme — use it for agent work, not as a hardened daily browser.

## With cu

slimium is the browser of `cu-slim`: cu with `CU_BROWSER=slimium-chrome`, in a daemon of its own
beside the user's cu ([tests/cu/cu-slim](tests/cu/cu-slim), installed by `tests/cu/install.sh`).
`cu status --detail` then answers `"engine":"slimium"`. Measured on one QA flow (38 commands over
three development apps, 8 s apart, headless, software rendering):

| | cu 1.10 + slimium 0.3.1 | cu 1.12 + slimium 0.3.2 |
| --- | ---: | ---: |
| browser CPU for the flow | 458 s | 27.5 s |
| browser CPU while the agent is quiet | 203 % of a core | 5 % |
| time spent in cu commands | 6.4 s | 3.3 s |
| anonymous memory, mean / peak | 521 / 1009 MB | 387 / 475 MB |

On slimium's side of that: `cu-slim` keeps Chromium's frame-rate limit, and the 0.3.2 governor
collects once the browser is quiet for 30 s or has grown, not between an agent's commands
([docs/GOVERNOR.md](docs/GOVERNOR.md), round 3). cu's side is in its
[README](https://github.com/jaivial/cu#cu-on-slimium).

See AGENTS.md for the rules and layout.

## No-render engine (`--engine native`)

`slimium start --engine native` swaps Chromium for **slimium-native**: one C11 process with an
embedded QuickJS-ng that runs page JavaScript against its own DOM and speaks the DevTools subset
slimium uses (nav, eval, text/html, snapshot, click/type/fill/press, wait, cookies, storage, tabs,
console, network events). No pixels (screenshots/PDF fail with a clear error), no iframes'
documents, no workers or WebAssembly. Measured against Obscura v0.2.9 no-render on the same CDP
workload: local fixture 6.6 MB vs 43.6 MB loaded (9.3 vs 51.7 MB peak); web.whatsapp.com login
72.8 MB vs 86.1 MB while reaching the QR handshake and the phone-number form that Obscura does not.
Details, CDP contract and limits: [docs/NATIVE.md](docs/NATIVE.md). MCP: `browser_start
{"engine":"native"}`.

## Build

```sh
make                 # ./slimium (+ ./slimium-chrome symlink); C11, libc only, gcc -Os, stripped <300 KB
make test            # unit, functional, governor, profiles, interaction, media, protocol and MCP suites
make test-cu         # isolated cu-slim CLI + native MCP integration (ports 8790/9390)
make test-asan       # same under AddressSanitizer/UBSan/LeakSanitizer (host libasan or Flatpak SDK gcc)
make install         # PREFIX=~/.local -> ~/.local/bin/slimium + slimium-chrome symlink (+ slimium-native)
make test-native     # tests/native.sh: the no-render engine through the CLI and MCP (docs/NATIVE.md)
make NATIVE=0        # skip building build/slimium-native (vendored QuickJS-ng, ~1 MB)
```

## Usage

```sh
slimium start                           # headless browser, session "default", port 9230+
slimium nav example.com                 # scheme optional; ./file.html -> file://
slimium click 'a[href="/about"]'        # real mouse event at the element's center
slimium fill '#q' 'hello' && slimium press Enter
slimium text                            # document.body.innerText
slimium shot page.png --full            # png|jpeg|webp from extension or --format
slimium --json eval 'document.title'    # {"ok":true,"value":"...","type":"string"}
slimium snapshot --interactive          # compact elements with stable @eN refs
slimium click @e3
slimium fill 'label=Email' 'ada@example.test'
printf '%s\n' '{"cmd":"eval","args":["document.title"]}' '{"cmd":"click","args":["@e3"]}' | slimium pipe
slimium viewport mobile                # 390x844 dpr 3 touch portrait; kept across reloads and new tabs
slimium record start run.mp4 --fps 10 && slimium record stop
slimium profile create work && slimium start --user work
slimium mcp                             # MCP stdio server for agent clients
slimium stop
```

Each command connects to the browser's DevTools websocket, attaches to the current tab, runs, and
exits (~5-30 ms per command, ~2 MB RSS). The only long-lived slimium process per session is a
~2 MB keeper (`__hold`, see [docs/EMULATION.md](docs/EMULATION.md)). It keeps emulation alive
between commands and handles JavaScript dialogs by policy. `SLIM_HOLD=0` disables it.
Session state lives in `$XDG_RUNTIME_DIR/slimium/<session>.json` (fallback `/tmp/slimium-$UID`,
override `SLIM_STATE_DIR`); the browser log next to it in `<session>.log`.

### Global options (anywhere before `--`)

| option | meaning |
|---|---|
| `--session NAME` | session to use (default `$SLIM_SESSION` or `default`) |
| `--port N` | talk to any CDP browser on 127.0.0.1:N without a session (stateless) |
| `--tab ID` | target tab (id or unique prefix) instead of the session's current tab |
| `--json` | one compact JSON object per line: `{"ok":true,...}` / `{"ok":false,"error":"..."}` |
| `--timeout MS` | per-operation timeout (default 30000); for `console` the collection time |

Exit codes: 0 ok, 1 error (one line on stderr), 2 usage error. `SLIM_DEBUG=1` traces DevTools traffic.

### Commands

| command | |
|---|---|
| `start [--profile off\|balanced\|max] [--no-webgl] [--blind] [--headful] [--user-data-dir D] [--engine PATH\|native] [--window WxH] [--no-gov] [-- ARGS]` | launch detached (setsid, log file); default headless, port 9230-9361 (skips 9222, 9362-9386), data dir `~/.local/share/slimium/<session>`; own systemd scope; memory governor and private engine copy unless `--no-gov` / `SLIM_GOV=0` |
| `stop` | Browser.close, then SIGTERM/SIGKILL of the browser's own process group; attached sessions are only forgotten |
| `status` | alive, pid, port, browser, profile, tabs, procs/pss/rss/uss of the process tree |
| `attach --port N` | adopt an existing browser (e.g. one cu started) as a session; never killed by `stop` |
| `sessions` | list saved sessions |
| `tabs` / `open [URL] [--context ID] [--background]` / `close [ID]` / `switch ID` | tab management; `open` and `switch` change the current tab |
| `nav URL [--wait load\|dom\|none]` / `back` / `forward` / `reload [--hard]` | navigation (waits for load by default) |
| `url` / `title` / `text [SEL]` / `html [SEL]` | read page |
| `eval JS\|-` | Runtime.evaluate (awaits promises, returns by value; `-` reads stdin) |
| `shot FILE [--full] [--selector S] [--format png\|jpeg\|webp] [--quality N]` | screenshot (`-` = stdout) |
| `pdf FILE [--landscape] [--background]` | print to PDF (headless only) |
| `click` / `dblclick` / `hover SEL` | Input.dispatchMouseEvent at the element center (scrolled into view) |
| `type SEL TEXT` | focus, then key events per character (keydown/keypress/input/keyup) |
| `fill SEL TEXT` | clear, Input.insertText, fire change |
| `press KEY` | Enter, Tab, Escape, Backspace, Arrow*, Home, End, PageUp/Down, F1-F12, any char, modifiers `Control+a`, `Shift+Tab` |
| `scroll DX DY` / `scroll-to SEL` | mouse wheel / scrollIntoView |
| `select SEL VALUE` / `check SEL [--off]` | form controls (option value or label) |
| `wait SEL [--visible] [--gone]` / `wait-load` / `wait-idle [--idle MS]` | waits (bounded by --timeout) |
| `cookies` / `cookie-set NAME VALUE [--domain D] [--path P] [--url U] [--secure] [--httponly]` / `cookies-clear` / `storage-clear` | storage |
| `viewport W H [--scale F] [--mobile] [--touch\|--no-touch] [--orientation portrait\|landscape\|auto]` \| `viewport mobile\|tablet\|desktop\|reset`, `ua STRING\|--reset`, `offline on\|off`, `block [PATTERN...]` | emulation (size, DPR, screen, orientation, touch, UA), held by the session keeper: survives reloads, navigations, new tabs and popups (docs/EMULATION.md) |
| `dialog policy [TYPE=accept\|dismiss\|manual,...\|reset]` / `dialog accept [TEXT]\|dismiss` / `dialogs [--last N]` | JavaScript dialogs: default beforeunload/alert accept, confirm/prompt dismiss; manual dialogs make commands fail fast until answered |
| `download-dir DIR\|off` | Browser.setDownloadBehavior (re-applied on connect) |
| `frames` | frame tree |
| `console` | console messages, exceptions and log entries (buffered ones are replayed) for --timeout MS (default 1000) |
| `mem` | process-tree memory of the browser (iso = anon + shmem + file_union, the official metric; pss/rss/uss; governor pid) + JS heap per tab (heap is per renderer isolate, shared by tabs of one renderer) |
| `gov [--once] [--pid P] [--reclaim-s N] [--grow-mb N] [--idle-ms N] [--idle-cpu PCT] [--hibernate K] [--no-gc]` | memory governor in the foreground (events on stdout, JSON lines with `--json`); `--once` = one pass now, prints iso before/after. See docs/GOVERNOR.md |
| `purge` | HeapProfiler.collectGarbage on every tab + Memory.simulatePressureNotification critical |
| `freeze [ID]` / `thaw [ID]` | Page.setWebLifecycleState frozen/active |
| `context-new [--url URL]` / `context-close ID` / `contexts` | isolated browser contexts (incognito-like) |
| `cdp METHOD [PARAMS_JSON] [--target browser\|page] [--events MS]` | raw DevTools passthrough: any protocol method |
| `batch` | read commands from stdin, one per line (shell-like quoting, `#` comments), run over ONE connection, one JSON line each |
| `snapshot` / `find` / `inspect` | compact element tree, stable `@eN` refs and element details |
| `act JSON\|@file\|-` / `pipe` | action arrays / persistent NDJSON pipeline over one connection |
| `upload` / `drag` / `focus` / `submit` / `form fill` | additional form and element operations |
| `profile create\|list\|use\|save\|restore\|password-store\|...` | named persistent user profiles (pinned cookie password store) and tab-session restore |
| `record start\|stop\|status\|list` | browser-tab video recording via screencast + runtime ffmpeg |
| `resize W H` / `responsive OUTDIR --sizes ...` | live viewport resize (alias of `viewport`) and multi-breakpoint screenshots |
| `protocol domains\|methods\|events\|show\|coverage` | live CDP schema discovery; `cdp-listen` collects events |
| `mcp` | stdio JSON-RPC MCP server with persistent in-process command invocation |

Selectors include CSS, `xpath=`, `text=`, `role=...`, `testid=`, `label=` and snapshot refs
(`@eN`). Snapshots traverse open shadow roots and frames where CDP exposes a context.
See docs/INTERACTION.md for staleness, actionability and pipeline semantics.

Notes:
- DevTools resets emulation overrides when a client disconnects. The session keeper therefore holds
  `viewport`/`ua`/`offline`/`block` in its own persistent session. Without it (`SLIM_HOLD=0`,
  `--port`) they are only active while a slimium command is connected.
- `block` (Network.setBlockedURLs) blocks subresource requests, not top-level navigations.
- In `--port` mode nothing is persisted; the current tab is the first page target unless `--tab`.

### Wrapper: `slimium-chrome`

`slimium-chrome [chromium args...]` (or `slimium chrome ...`) execs the engine directly (no fork) with
the low-memory profile merged into the given argv — a drop-in browser for cu: `CU_BROWSER=slimium-chrome`.

| env | |
|---|---|
| `SLIM_CHROMIUM` | engine path (default: first of chromium-browser, chromium, google-chrome-stable, google-chrome in PATH) |
| `SLIM_PROFILE` | memory profile: `off\|balanced\|max` (default balanced) |
| `SLIM_NO_WEBGL` / `SLIM_BLIND` | non-zero starts sessions with `--no-webgl` / `--blind` |
| `SLIM_USER_PROFILE` | named persistent website-login profile; overrides the caller's data dir |
| `SLIM_WRAPPER_LOG=FILE` | append the final argv (shell-quoted) |
| `SLIM_ENGINE_DIRECT=0` | do not bypass distro launcher scripts (Fedora's chromium-browser.sh adds flags and two `cat` processes; by default the sibling ELF is exec'd) |
| `SLIM_GOV=0` | no governor, private engine copy or fadvise; resource limits stay on |
| `SLIM_CPU_QUOTA` | individual scope quota (default `200%`); `start --cpu-quota off` removes only the individual quota |
| `SLIM_SCOPE=0` | skip affinity and new scopes; inherited limits still apply |
| `SLIM_ENGINE_COPY=0` | use the system engine files instead of the private (reflinked) copies in `~/.cache/slimium/engines` |
| `SLIM_ENGINE_COPY_LIBS=0` | do not use private copies of the system shared libraries (LD_LIBRARY_PATH into the copy slot; glibc never copied) |
| `SLIM_GOV_LOG=FILE`, `SLIM_GOV_*` | governor log (JSON lines) and knobs, see docs/GOVERNOR.md |

### Shared resource limits

On Linux with cgroup v2 and a systemd user manager, `slimium mcp`, `slimium start`
(including native and `--no-gov`) and `slimium-chrome` share **one budget per Unix user**.
Starting more agent clients does not multiply it: `slimium-browsers.slice` has a 400% CPU
quota, memory pressure at 5 GiB, a 6 GiB memory ceiling and 512 MiB of swap. At the hard
limit the kernel may kill processes in the slice. Each launch also inherits at most the
first four logical CPUs available to its caller. To lower aggregate limits, configure the
parent `slimium.slice`. Inspect with `systemctl --user status slimium-browsers.slice`.

Restart existing MCP clients and browser sessions to adopt this policy. Attached external
browsers are not moved. Without systemd user scopes only the affinity restriction applies;
full Chromium may move its main process outside the slice (see [governor](docs/GOVERNOR.md)).

`--version` is passed through unchanged (engine's version line on stdout, no profile flags, no governor).

### Headless background tabs

In balanced and max, foreground tab changes let Chrome Headless Shell free
background compositor buffers. WebGL stays enabled. Hidden pages can pause
animation frames. Set `SLIM_KEEP_BG_FLAGS=1` throughout a session for continuous
background rendering. See [measurements and exclusions](docs/LEAN.md#background-windows-and-webgl).

### Memory governor

By default `slimium-chrome` and `slimium start` keep the engine's pid but run it in its own systemd
user scope (`systemd-run --user --scope`), from a private copy of the engine ELF (a reflink on
btrfs/xfs). They also fork a detached `slimium gov` process. Once nobody has used the browser
for 30 s (idle, tree CPU < 5 %, and no real activity) it sends critical memory pressure + GC.
Then it evicts the browser's cold file pages (mostly engine code) with cgroup v2 `memory.reclaim`
(`swappiness=0`: file pages only, no swap), again every 30 s or sooner once 24 MB came back,
backing off while the pages keep coming back, and only in cgroups whose processes all belong to
the browser tree. Memory that grows does not wait: 256 MB more since the last pass is collected
at the first idle moment, 1 GB more even while the browser is busy. Opt-in tab hibernation:
`SLIM_GOV_HIBERNATE=K`. Details, numbers and caveats: [docs/GOVERNOR.md](docs/GOVERNOR.md).
