#!/usr/bin/env bash
# WebAssembly in slimium-native (build/slimium-native): the JS API against hand-assembled
# modules and a clang-built numeric module whose results must match V8's (see
# tests/fixtures/wasm/). Also: the JS task budget interrupts endless wasm loops, linear memory
# costs RAM only when touched, and a page that never uses WebAssembly never materialises it.
# Env: SLIM_BIN (default ./slimium), SLIM_NATIVE_WASM_PORT (CDP, default 9660),
#      SLIM_NATIVE_WASM_FIXTURE_PORT (HTTP, default 8682), SLIM_STATE_DIR (default: temp dir).
set -u
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-./slimium}
PORT=${SLIM_NATIVE_WASM_PORT:-9660}
FPORT=${SLIM_NATIVE_WASM_FIXTURE_PORT:-8682}
[ -x "$BIN" ] || { echo "missing $BIN (run make)"; exit 1; }
[ -x build/slimium-native ] || { echo "native_wasm: skipped (no build/slimium-native; NATIVE=0?)"; exit 0; }
own_state=0
if [ -z "${SLIM_STATE_DIR:-}" ]; then SLIM_STATE_DIR=$(mktemp -d /tmp/slim-nwasm-state.XXXXXX); own_state=1; fi
export SLIM_STATE_DIR
UDD=$(mktemp -d /tmp/slim-nwasm-udd.XXXXXX)
SES=nw$$
FPID=
cleanup() {
    "$BIN" --session "$SES" stop >/dev/null 2>&1
    [ -n "$FPID" ] && kill "$FPID" 2>/dev/null
    rm -rf "$UDD"
    [ "$own_state" = 1 ] && rm -rf "$SLIM_STATE_DIR"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

python3 tests/fixtures/wasm/server.py "$FPORT" >/dev/null 2>&1 &
FPID=$!
for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$FPORT) 2>/dev/null && break; sleep 0.1; done
BASE=http://127.0.0.1:$FPORT

pass=0 fail=0 LAST=
S() { "$BIN" --session "$SES" "$@"; }
has() { # NAME NEEDLE CMD... : exit 0 and output contains NEEDLE
    local n=$1 want=$2; shift 2
    LAST=$("$@" 2>&1); local rc=$?
    if [ $rc = 0 ] && [[ "$LAST" == *"$want"* ]]; then pass=$((pass + 1)); else echo "FAIL [$n] rc=$rc want '$want' got: ${LAST:0:300}"; fail=$((fail + 1)); fi
}
pss() { S --json mem | sed -n 's/.*"pss_kb":\([0-9]*\).*/\1/p'; }

# a 3 s JS budget so the endless-loop check below is quick
has start "native" env SLIM_NATIVE_JS_BUDGET_MS=3000 "$BIN" --session "$SES" --port "$PORT" --json start --engine native --user-data-dir "$UDD"
has nav "wasm fixture" S nav "$BASE/"
has lazy "function" S eval "typeof Object.getOwnPropertyDescriptor(globalThis, 'WebAssembly').get"

# the API suite (same file passes under node: node tests/fixtures/wasm/tests.js $BASE)
LAST=$({ cat tests/fixtures/wasm/tests.js; echo "runWasmTests(location.origin).then(r => r.join('\n'))"; } | S --timeout 60000 eval - 2>&1)
if [ -z "$LAST" ]; then echo "FAIL [api-suite] no output"; fail=$((fail + 1)); fi
while IFS= read -r line; do
    case "$line" in
        ok\ *) pass=$((pass + 1)) ;;
        *) echo "FAIL [api-suite] $line"; fail=$((fail + 1)) ;;
    esac
done <<<"$LAST"
has materialised "object" S eval "typeof Object.getOwnPropertyDescriptor(globalThis, 'WebAssembly').value"

# an endless wasm loop is stopped by SLIM_NATIVE_JS_BUDGET_MS and the page keeps working
t0=$(date +%s)
has budget "RuntimeError: interrupted" S --timeout 20000 eval "fetch('/mods/traps.wasm').then(r => r.arrayBuffer()).then(b => WebAssembly.instantiate(b)).then(r => { try { r.instance.exports.spin(); return 'no'; } catch (e) { return e.name + ': ' + e.message; } })"
dt=$(($(date +%s) - t0))
if [ "$dt" -le 10 ]; then pass=$((pass + 1)); else echo "FAIL [budget-time] ${dt}s"; fail=$((fail + 1)); fi
has after-budget "2" S eval "1 + 1"

# 16 MiB of linear memory with one touched page costs (almost) no RAM
p0=$(pss)
has bigmem "256 pages 16777216" S eval "fetch('/mods/bigmem.wasm').then(r => r.arrayBuffer()).then(b => WebAssembly.instantiate(b)).then(r => { globalThis.keep = r; return r.instance.exports.pages() + ' pages ' + r.instance.exports.mem.buffer.byteLength; })"
p1=$(pss)
if [ -n "$p0" ] && [ -n "$p1" ] && [ $((p1 - p0)) -lt 4096 ]; then pass=$((pass + 1)); else echo "FAIL [bigmem-pss] ${p0:-?} -> ${p1:-?} KB"; fail=$((fail + 1)); fi

# a fresh document that never reads WebAssembly does not pay for it
has nav2 "wasm fixture" S nav "$BASE/?fresh"
has still-lazy "function" S eval "typeof Object.getOwnPropertyDescriptor(globalThis, 'WebAssembly').get"
has stop "stopped" S stop
echo "native_wasm: $pass passed, $fail failed"
[ "$fail" = 0 ]
