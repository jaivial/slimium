#!/usr/bin/env bash
# Lazy function compilation in the vendored QuickJS-ng (native/vendor/quickjs/VENDOR.md):
# 1. differential: every fixture in tests/fixtures/lazy runs eager (js_lazy_min -1) and lazy
#    (0, text in memory / in a spill file; 64 with toString limited to 256 bytes like the
#    engine); the output must be identical, and lazy runs must really create and compile stubs.
# 2. engine: slimium-native (default SLIM_NATIVE_LAZY=64) runs a page whose functions are stubs.
# Env: SLIM_BIN (default ./slimium), SLIM_NATIVE_LAZY_TEST_PORT (CDP, default 9667).
set -u
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-./slimium}
PORT=${SLIM_NATIVE_LAZY_TEST_PORT:-9667}
pass=0; fail=0
make -s build/native_lazy_run || { echo "FAIL: cannot build build/native_lazy_run"; exit 1; }
RUN=build/native_lazy_run
TMP=$(mktemp -d /tmp/slim-native-lazy.XXXXXX)
SES=nl$$
cleanup() { [ -x "$BIN" ] && "$BIN" --session "$SES" stop >/dev/null 2>&1; rm -rf "$TMP"; }
trap cleanup EXIT
trap 'exit 130' INT TERM

for f in tests/fixtures/lazy/*.js; do
    n=$(basename "$f" .js); m=; [ "$n" = module ] && m=-m
    # module.js imports itself by its own name: run from its directory
    (cd "$(dirname "$f")" && "$OLDPWD/$RUN" -1 $m "$n.js") >"$TMP/$n.eager" 2>&1
    (cd "$(dirname "$f")" && FN_SOURCE=256 "$OLDPWD/$RUN" -1 $m "$n.js") >"$TMP/$n.eager256" 2>&1
    for mode in mem spill limit; do
        case $mode in
            mem)   env=(); lazy=0; ref=eager ;;
            spill) env=(LAZY_SPILL=1); lazy=0; ref=eager ;;
            limit) env=(LAZY_SPILL=1 FN_SOURCE=256); lazy=64; ref=eager256 ;;
        esac
        (cd "$(dirname "$f")" && env "${env[@]}" LAZY_STATS=1 "$OLDPWD/$RUN" $lazy $m "$n.js") >"$TMP/$n.$mode" 2>"$TMP/$n.$mode.err"
        if diff -u "$TMP/$n.$ref" "$TMP/$n.$mode" >"$TMP/diff" 2>&1; then
            pass=$((pass + 1))
        else
            echo "FAIL [$n/$mode] output differs from eager:"; head -20 "$TMP/diff"; fail=$((fail + 1))
        fi
        read -r _ stubs _ compiled < "$TMP/$n.$mode.err"
        if [ "${stubs:-0}" -gt 0 ] && [ "${compiled:-0}" -gt 0 ]; then pass=$((pass + 1)); else
            echo "FAIL [$n/$mode] no lazy stubs used ($(cat "$TMP/$n.$mode.err"))"; fail=$((fail + 1)); fi
    done
done
grep -q "^uncaught" "$TMP/semantics.eager" && { echo "FAIL [semantics] eager run threw: $(grep -A3 ^uncaught "$TMP/semantics.eager")"; fail=$((fail + 1)); }

# engine: a page with nested functions; most stay stubs, the called ones work
if [ -x "$BIN" ] && [ -x build/slimium-native ]; then
    export SLIM_STATE_DIR="$TMP/state"
    S() { "$BIN" --session "$SES" "$@"; }
    if S --port "$PORT" start --engine native --user-data-dir "$TMP/udd" >/dev/null 2>&1; then
        page='<script>var M={};for(var i=0;i<50;i++)M[i]=function(k){var t=k*2;return function inner(){return [k,t,typeof M].join(":")}};window.r=M[7](7)()+"|"+(()=>{let z=3;return [1,2].map(x=>x*z).join()})();</script>ok'
        S nav "data:text/html,$(python3 -c 'import sys,urllib.parse;print(urllib.parse.quote(sys.argv[1]))' "$page")" >/dev/null 2>&1
        got=$(S eval 'window.r+"|"+(__ne_mem().lazy_stubs>0)' 2>&1)
        if [ "$got" = "7:14:object|3,6|true" ]; then pass=$((pass + 1)); else echo "FAIL [engine] got: $got"; fail=$((fail + 1)); fi
        S stop >/dev/null 2>&1
    else
        echo "FAIL [engine] cannot start slimium-native"; fail=$((fail + 1))
    fi
fi
echo "native_lazy: $pass passed, $fail failed"
[ "$fail" = 0 ]
