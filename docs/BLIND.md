# Automation-only modes: `--no-webgl` and `--blind`

When slimium is only driving a browser over DevTools (reading text, snapshots,
clicking, filling forms, evaluating JS, network), nobody looks at the pixels.
These two opt-in modes drop work the agent does not need. They are independent
of the memory profiles (`--profile off|balanced|max`) and of named login
profiles (`--user NAME`).

```sh
slimium start --no-webgl                 # no WebGL/WebGL2; 2D screenshots still work
slimium start --blind                    # automation only: no WebGL, no frames, V8 lite
slimium start --blind --user whatsapp    # named login profile, headless shell, still blind

slimium --session s nav https://web.whatsapp.com/login/ --wait load
slimium --session s snapshot --interactive
slimium --session s fill 'input' '+34...'
```

MCP: `browser_start {noWebgl: true}` or `browser_start {blind: true}`.
Environment: `SLIM_NO_WEBGL=1`, `SLIM_BLIND=1`.

## What each flag adds to the engine argv

| flag | Chromium switches |
|---|---|
| `--no-webgl` | `--disable-3d-apis` |
| `--blind` | `--disable-3d-apis`, `--enable-begin-frame-control`, `--run-all-compositor-stages-before-draw`, `--js-flags=--lite-mode` (merged with the memory profile's V8 flags) |

`--blind` therefore also selects the `chrome-headless-shell` engine when a named
`--user` profile is active, because that is the engine where begin-frame control
stops all automatic frame production (full Chromium `--headless=new` ignores it).
It rejects `--headful`, `--xvfb` and an explicit full `--engine`. `--no-webgl`
works with any engine.

## Measurements

Host: Fedora 45, 16 cores, 59 GB RAM. Engine: Chrome-for-Testing
`chrome-headless-shell` 156.0.8078.4 (`HeadlessChrome/156.0.8078.4`), profile
`balanced`, fresh state and browser profile per run, `--no-gov` during load,
settle, then one `gov --once` pass. Median of 3 runs. `iso` is the isolated
footprint (`Pss_Anon + Pss_Shmem + union of resident file pages`, the metric of
`docs/BENCHMARKS.md`); PSS is shown for comparison. Reproduce with
`python3 bench/blind.py --runs 3 --settle 3` (local fixture) and
`python3 bench/blind.py --runs 3 --settle 5 https://web.whatsapp.com/login/`.

Local JS-heavy fixture (`bench/www/spa.html`, 90,343 text chars, one page):

| mode | WebGL | idle iso | idle PSS | iso after 1 gov pass | PSS after 1 gov pass | procs |
|---|---:|---:|---:|---:|---:|---:|
| default | yes | 291.6 | 258.4 | 268.1 | 234.8 | 5 |
| `--no-webgl` | no | 284.1 (-2.6 %) | 251.2 | 261.0 (-2.6 %) | 227.9 (-3.0 %) | 5 |
| `--blind` | no | 245.9 (-15.7 %) | 215.1 (-16.8 %) | 248.0 (-7.5 %) | 216.9 (-7.6 %) | 5 |
| `--profile max --blind` | no | 242.9 (-16.7 %) | 212.2 | 244.0 (-9.0 %) | 212.9 (-9.3 %) | 5 |

Real site: WhatsApp Web login page (`https://web.whatsapp.com/login/`, QR and
phone-number entry, 353 text chars):

| mode | WebGL | idle iso | idle PSS | iso after 1 gov pass | PSS after 1 gov pass | procs |
|---|---:|---:|---:|---:|---:|---:|
| default | yes | 327.4 | 288.6 | 294.3 | 255.4 | 5 |
| `--no-webgl` | no | 319.9 (-2.3 %) | 281.2 | 289.7 (-1.6 %) | 251.0 (-1.7 %) | 5 |
| `--blind` | no | 269.5 (-17.7 %) | 233.7 (-19.0 %) | 266.6 (-9.4 %) | 230.1 (-9.9 %) | 5 |
| `--profile max --blind` | no | 264.9 (-19.1 %) | 228.8 | 260.9 (-11.4 %) | 224.2 (-12.2 %) | 5 |

All rows returned the same page content (`text` length unchanged; WebGL is `yes`
only in the default row). A check on the same login page: clicking "Log in with
phone number" in `--blind` swapped to the phone-number form (`inputs: 1`).

### Where the saving comes from, and where it does not

- **Disabling WebGL alone** (`--disable-3d-apis`, i.e. `--no-webgl`) removes the
  SwiftShader WebGL allocations from the GPU process: about **-7 MB iso** on
  both workloads (2-3 %). The GPU process itself stays because software
  compositing still exists; this is the same reason the older `--disable-gpu`
  measurements in `docs/PROFILE.md` found no saving and lost WebGL.
- **`--blind`** adds two larger effects: with begin-frame control and no
  `HeadlessExperimental.beginFrame`, no compositor frames are produced at all
  (GPU process and renderer cc/skia buffers shrink, and images are not
  rasterised), and V8 lite mode (`--lite-mode`) shrinks the renderer JS heap.
  That is **-15 to -18 %** while the page sits un-governed (active automation),
  or **-7 to -10 %** after the governor's one reclaim pass. `max --blind` adds
  another ~3-5 MB by also disabling the PartitionAlloc hardening knobs (the
  security trade-off of `--profile max`).
- The remainder is the page's own live V8/Blink DOM heaps and the engine's
  resident code pages; disabling WebGL cannot remove those. A bigger logged-in
  JS app will still be dominated by its own JavaScript heap. If even fewer
  frames are acceptable, `slimium suspend`/hibernation already parks whole tabs.

## Behaviour and limits of `--blind`

Works over the normal command surface: `eval`, `text`, `html`, `snapshot`/`find`/
`inspect`, `click`/`type`/`fill`/`press`/`scroll`, `wait`, `cookies`, `net`,
`console`, `cdp` DOM/Runtime/Network methods, tabs and MCP tools. Form controls,
synchronous layout reads (`getBoundingClientRect`) and JS timers still work.

- **No frames are painted.** Screenshots (`shot`/`screenshot`), `pdf`, `record`,
  `responsive` and internal screenshot-taking tools (`otp capture`, handoff
  images) return a clear `blind mode (no rendering)` error instead of hanging.
  Restart the session without `--blind` when visual output is needed;
  `--no-webgl` keeps software 2D screenshots working (WebGL canvases are blank).
- **`requestAnimationFrame` callbacks do not fire** (verified: 0 callbacks in
  250 ms). Timers and DOM events still run. Pages that wait for rAF to update
  their DOM (some virtualised lists, animation-gated reveals, canvas draw loops)
  may never change state; use default mode or `--render` alternatives for those.
- **WebGL/WebGL2 unavailable** in both modes; sites may show a fallback or
  disable a 3D feature. WhatsApp login, text automation and forms are unaffected.
- **CPU cost:** V8 lite mode is the `max` profile's `--lite-mode`, measured in
  `docs/PROFILE.md` at ~2.5-4x slower CPU-bound JS (page loads stayed fine in
  those benchmarks). Blind mode is for automation throughput, not benchmarks of
  the page's own JavaScript speed; drop `--blind` (or use `--no-webgl`) if the
  page's JS must be fast.
- **Named login profiles** keep their cookies and storage; in `--blind` they are
  launched with the headless shell (same Chromium engine, same profile dir) so
  frames stay off.
- Attached sessions (`slimium attach --port`) are not marked blind; the flags
  only apply to sessions started with them. Session state records `blind` /
  `no_webgl` and `status` reports them.

Tests: `tests/blind.sh` covers WebGL off, no rAF, fill/click/snapshot, refusal of
shot/pdf/record, `--no-webgl` screenshots, `--blind --headful` rejection and a
named profile staying blind.
