# Lean mode: one tab to one tab, ten tabs to ten tabs (2026-12-10)

What changed, what it measures, and what it costs. The isolated footprint (`iso`) is
`Pss_Anon + Pss_Shmem + the union of resident file pages` of the whole browser tree —
see docs/BENCHMARKS.md for why raw PSS is not usable on a shared machine.

Host: Fedora 45, kernel 7.3, 16 cores, 59 GB RAM. Engine: the `chrome-headless-shell` build
Playwright already keeps in `~/.cache/ms-playwright` (156.0.8078.4) unless a full browser is
asked for. Workload: the `bench/www` pages served on loopback, opened with `slimium open`,
one `gov --once` pass (exactly what the detached governor does once the browser is quiet),
then one `slim-memstat --crashpad` reading.

## 1. A lean engine by default

`slimium start` (and `slimium-chrome`, which is what cu runs) now prefers a
`chrome-headless-shell` / `headless_shell` binary when the browser is headless and no named
user profile is involved. It is the same Chromium, built for exactly this job: no browser
UI, no toolbar, no profile-switcher, no WebUI renderers.

| scenario | engine | iso before gov | iso after gov |
| --- | --- | ---: | ---: |
| 1 tab | full Chromium 158 | 404 MB | 166 MB |
| 1 tab | **headless-shell** | 189 MB | **66 MB** |
| 12 tabs | full Chromium 158 | 956 MB | 346 MB |
| 12 tabs | **headless-shell** | 770 MB | **141 MB** |
| 15 tabs | full Chromium 158 | — | 894 MB (old default) |
| 15 tabs | **headless-shell** | 992 MB | **181 MB** |

`SLIM_ENGINE_MODE=full` keeps the full browser; `--engine full` does the same;
`SLIM_HEADLESS_CHROMIUM=/path/to/chrome-headless-shell` points at a different build;
`SLIM_ENGINE_MODE=headless`/`--engine headless` forces the shell even when the machine has a
display. Nothing changes for `--headful` or for a named user profile (`--user NAME`), which
still get a full browser with a window.

Rendering is the same browser: on 12 fixture pages at an identical viewport, 10 of them are
**pixel-identical** to full Chromium 158 (text with web fonts, CSS, images, SVG, canvas,
WebGL, and a 3864 px full-page capture), one differs on 0.27 % of pixels (subpixel text), and
only native form controls (`<select>`, `<input type=file>`) differ, at 6 % — the shell draws
them with its own theme.

## 2. A leaner flag profile

The `balanced` list carried the process model, the WebUI/extension removals and the
PartitionAlloc knobs. It now also carries what the shell and 158 needed:

- `--num-raster-threads=1`, `--skia-resource-cache-limit-mb=16`, `--skia-font-cache-limit-mb=2`,
  `--gpu-program-cache-size-kb=512`, `--gpu-disk-cache-size-kb=512`,
  `--enable-aggressive-domstorage-flushing`, `--no-unsandboxed-zygote`,
  `--mute-audio`, `--disk-cache-size=1048576`;
- `AudioServiceOutOfProcess`, `PdfOopif`, `HttpDiskCachePrewarming`,
  `FontDataManagerPrewarming` off; `PartitionAllocMemoryPressureMonitor`,
  `MemorySaverModeRenderTuning`, `V8FlushBytecode`/`BaselineCode`/`CodeBasedOnTime`/
  `CodeBasedOnTabVisibility`, `CompressParkableStrings`, `IndexedDBCompressValuesWithSnappy`,
  `ANGLETrimMemory`, `AggressiveShaderCacheLimits`, `FlushGpuChannelOnLayerTreeViewRelease`,
  `VizBufferQueueDiscardOnVisibilityChange` on;
- V8: `--memory-reducer-for-small-heaps --memory-reducer-delay-ms=2000
  --lazy-new-space-shrinking` next to `--max-semi-space-size=1`.

Every list stays in ONE `--enable-features` / `--disable-features` / `--js-flags`, because
Chromium honours only the last of each, and a caller's items are merged rather than dropped.

Two caller flags are dropped with a profile (`SLIM_KEEP_BG_FLAGS=1` keeps them):
`--disable-renderer-backgrounding` and `--disable-backgrounding-occluded-windows`. They keep
background tabs at foreground priority, which stops Chromium from purging their GPU buffers
and Blink caches — they were costing more than they bought on a browser nobody is looking at.

## 3. Deterministic parking: `suspend`

Hibernation (`SLIM_GOV_HIBERNATE=N`) parks a tab as `about:blank` and restores it from its
history entry; it is opt-in and it is asynchronous, so a reading taken at the wrong moment
sees either the working set or the parked one. `suspend` is the deterministic version:

```sh
slimium tabs --stats              # open / active / hibernated / suspended, plus iso and pss
slimium suspend --all-idle --keep 1   # close every idle tab's target, keep a transparent handle
slimium suspend ID                # or one tab
slimium wake ID                   # or just use it: `--tab ID` wakes it first
slimium tabs --gc --suspend --keep 1  # what a governor pass would do, on demand
```

The handle lives in `<user-data-dir>/.slimium-suspended` (`<id> <context> <sx> <sy> <url>⇥<title>`)
and `tabs` lists those tabs with `"suspended":true` and their real URL and title. A command on
such a tab recreates the target, waits for load, restores the scroll position and runs — no
race, because the CLI does it inside the same command that needs the page.

Measured, the same 12-tab flow: **141 MB** live (one governor pass), **111 MB** with the 10
oldest suspended, **100 MB** in `max`. A 15-tab flow: 181 MB live, and 428 MB peak for the
whole run that opened all fifteen.

## 4. Through cu

`cu-slim` (`tests/cu/cu-slim`) runs cu on `slimium-chrome`, so it gets the lean engine and the
lean profile without any env: 12 tabs, measured with `tests/cu/ram-cu.sh`:

| | before the governor | after a pass |
| --- | ---: | ---: |
| cu + slimium 0.3.2 (full Chromium) | 463 MB iso / 455 PSS | 218 MB iso / 210 PSS |
| cu + slimium (lean, headless shell) | **322 MB iso / 317 PSS** | 230 MB iso / 225 PSS |

Before the governor the lean engine is **-30 %**. After a pass the two converge, because a
pass evicts the same code pages in both and cu keeps its tabs attached, so nothing is parked.
What is left to win through cu is the parking: `cu tabs --gc` closes what cu owns (by TTL and
cap), and `slimium suspend` frees the rest.

`CU_LEAN=1` in cu's own environment applies the same process model and caches when cu runs a
stock Chromium instead of slimium; `CU_PREFER_SLIMIUM=1` makes cu pick `slimium-chrome` when it
is installed. Both are opt-in.

## 5. What it costs

- A single renderer (`--renderer-process-limit=1`) has always been part of the profile: a
  renderer crash takes every tab with it. Do not use it as a hardened daily browser.
- One raster thread is slower on a page that repaints a lot; captures keep the compositor's
  frame-rate limit, so a screenshot still waits for the next frame.
- The shell has no `<select>` popup of its own and its own form-control theme (the 6 % above).
  `select` still sets the value through the DOM, and `check`/`fill`/`type` are unaffected.
- `suspend` drops the page's in-memory JavaScript state; the reloaded page comes back from the
  network, with its scroll position, not with what a script had built in memory. That is the
  same trade hibernation already had.

## 6. Parallel agents on one browser: `SLIM_AGENT`

cu gives every agent process its own tab. slimium now does too, opt-in:

```sh
SLIM_AGENT=checkout slimium nav https://app/checkout   # this agent's own tab, created on first use
SLIM_AGENT=auto slimium ...   # agent = nearest ancestor that is not a shell (the harness process)
SLIM_AGENT=auto slimium mcp   # each MCP connection is one agent
slimium tabs --gc             # also closes the tabs of `auto` agents whose process exited
```

Each agent's current tab lives in `<state>/<session>.agent-<id>`; the session's own current tab
is never moved by an agent. `tabs` marks the agent's tab with `"yours":true`. Measured: 8
agents in parallel (nav, fill, click, read) on one browser: **8/8 in ~110 ms**; the same flow
through cu-slim passes 1/6. Inside one shell script, give each worker a name
(`SLIM_AGENT=w$i`): `auto` would see the script itself as the single agent.

## 7. 2FA codes and site-wide SEO, without cu

```sh
slimium otp add github 'otpauth://totp/GitHub:me@x?secret=...&issuer=GitHub'   # or: otp add NAME BASE32SEED
slimium otp code github          # 6-digit TOTP; also matches by issuer ("otp code GitHub")
slimium otp list                 # names, issuers, accounts -- never the seed
slimium otp rm github
slimium otp selftest             # RFC 6238 appendix B vectors (6/6)
```

Seeds live in `~/.local/share/slimium/otp.json` (`SLIM_OTP_STORE` to move it), mode 0600 in a
0700 dir; a store readable by others is refused. No output ever carries a seed. SHA-1 TOTP
(what every authenticator app uses); own SHA-1/HMAC, checked against an independent
implementation. MCP: `otp_code` (by name only; seeds are added on the CLI).

```sh
slimium seo robots [URL]                                  # robots.txt groups, sitemaps, is this path allowed
slimium seo crawl URL [--max-pages 20] [--delay-ms 500]   # same-origin BFS, honours Disallow for *, one audit per page
```

The crawl runs in a background tab of its own, closed afterwards, so the session's tab is not
touched. MCP: `seo_audit` with `mode: audit|robots|crawl`.

What stays in cu: the encrypted credential vault and its login web form, OTP requests sent to a
person by link and QR capture of a setup code, location-aware SERPs (`cu serp --geo`), the
headful-on-Xvfb launch that avoids Cloudflare's headless challenge, and the live viewer.

## Background windows and WebGL

Chrome Headless Shell assigns a separate window to each page. On this engine,
opening a new tab can leave every earlier tab visible. On foreground changes
Slimium now restores the next window and minimizes the previous one. Chromium
can release its compositor buffers while the page retains its DOM, JavaScript,
navigation history and GL contexts. A scoped `--tab` command temporarily restores
a minimized window. The same code serves CLI and MCP calls.

This applies to owned shell sessions using balanced or max. It skips named user
profiles, attached or stateless sessions, full browsers, explicit background
opens and the governor's pinned URLs (including figma.com/design by default).
Other CDP clients driving targets directly do not run this logic. Hidden pages
receive visibility events. Chromium may throttle timers and pause animation
frames. Set `SLIM_KEEP_BG_FLAGS=1` for the whole client session if every window
needs continuous foreground rendering. For selected URLs use
`SLIMIUM_PINNED_ORIGINS`, which replaces the default comma-separated list.

### Five-tab comparison against 5a91807

Linux, Chrome Headless Shell, balanced, 1280 × 720, fresh profiles, grscup.com.
Two runs per build per interface, with the order reversed on the second pair.
All five tabs stayed open. The CLI and MCP trials overlapped, so the shared
portion of PSS can vary. Compare builds within each row only.

| Measurement in MiB | Main | Branch | Reduction |
| --- | ---: | ---: | ---: |
| CLI browser tree, isolated footprint | 580.7 | 498.5 | 14.1% |
| CLI browser tree, shared memory component | 163.7 | 85.9 | 47.5% |
| MCP and browser helpers, median PSS | 390.3 | 377.8 | 3.2% |

The CLI sequence used nav then four opens with DOM wait, a two-second delay,
shot and mem for each page, then mem after four seconds before manual GC.
The MCP sequence navigated the initial tab by ID and opened four more with
load wait. It saved screenshots by ID after two seconds, checked the five
targets, and sampled PSS every 100 ms for five seconds after a three-second
settle. The table averages the two readings or medians. These short runs
measure one site. Intro timing varied on the first tab. All captures on tabs
2–5 matched byte for byte. A fixed GPU memory cap was rejected after missing
pixels appeared in the 8 and 12 MiB trials.

Run `tests/webgl_ram.sh` with jq and Chrome Headless Shell installed. It keeps
both WebGL versions alive through a pressure pass and checks readPixels,
PNG equality, scoped access, switching and visibility exclusions.

### Second pass against dcea186

Four sequential pairs used the five-tab MCP sequence above with fresh profiles.
Pair order alternated. The sampler counted the server, keeper, governor and
Chromium tree once each. Values are medians across runs of each window's
median PSS, with time measured from the final capture and tab check.

| Whole session, MiB | dcea186 | Second pass |
| --- | ---: | ---: |
| Sampled peak through 8 s | 417.2 | 416.8 |
| 3–8 s | 415.4 | 375.0 |
| 8–10 s | 415.4 | 374.3 |
| 17–20 s, one extended pair | 361.3 | 359.7 |

The first large idle GC can now advance file reclaim (see GOVERNOR.md).
The benefit depends on timing. In one run the 3–8 s median was still
413.0 MiB. By 8–10 s all four runs were between 371.8 and 375.7 MiB.
The extended pair converged after both builds had reclaimed file pages.
PSS depends on sharing with other browsers. At 8 s, `slimium mem` also
reported a decline in the browser tree's median isolated footprint from
479.9 to 439.7 MiB. Resident file pages accounted for 39.0 MiB of the
difference. All 32 images from tabs 2–5 matched byte for byte.

A separate stress test captured a deterministic 1920 × 1080 noise canvas
four times, once to a file and three times to both file and inline MCP
image. Each PNG was 6,241,170 bytes. Two trials per build used Linux
`/proc/PID/status` (VmHWM for peak RSS and VmRSS after the fourth image).

| Process, MiB | dcea186 | Second pass |
| --- | ---: | ---: |
| MCP peak RSS | 31.8–32.3 | 2.7 |
| Keeper final RSS | 18.4–18.6 | 2.6–2.8 |

Slimium reads dimensions from image headers and streams inline responses.
The keeper defaults to a 128 KiB glibc mmap threshold so freed large CDP
buffers can return to the OS. An existing `MALLOC_MMAP_THRESHOLD_` takes
precedence. Other allocators may ignore this setting. The MCP tests cover
large files, all three image encodings, and byte equality over stdout.
