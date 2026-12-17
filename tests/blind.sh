#!/usr/bin/env bash
# Blind automation mode (--blind) and WebGL-off mode (--no-webgl).
set -u
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-./slimium}
PORT=${SLIM_BLIND_TEST_PORT:-9570}
PORT2=$((PORT + 1))
TMP=$(mktemp -d /tmp/slimium-blind-test.XXXXXX)
export SLIM_STATE_DIR=$TMP/state SLIM_PROFILES_ROOT=$TMP/profiles
mkdir -p "$SLIM_STATE_DIR" "$SLIM_PROFILES_ROOT"
SES=blind-test-$$
SESU=blind-user-$$
pass=0
fail=0
cleanup() {
    "$BIN" --session "$SES" stop >/dev/null 2>&1 || true
    "$BIN" --session "$SESU" stop >/dev/null 2>&1 || true
    rm -rf "$TMP"
}
trap cleanup EXIT
ok() { if eval "$2"; then pass=$((pass + 1)); else echo "FAIL [$1]: $3" >&2; fail=$((fail + 1)); fi; }

out=$("$BIN" --session "$SES" --json start --blind --no-gov --port "$PORT" --user-data-dir "$TMP/ud" 2>&1)
rc=$?
ok start-blind "[[ $rc == 0 && '$out' == *'\"blind\":true'* && '$out' == *headless-shell* ]]" "start --blind: $out"
ok start-keeps-shell "grep -qa 'enable-begin-frame-control' /proc/$(printf '%s' "$out" | sed -n 's/.*\"pid\":\([0-9]*\).*/\1/p')/cmdline" "no begin-frame-control flag"

"$BIN" --session "$SES" nav "file://$PWD/tests/fixtures/render.html" --wait load >/dev/null 2>&1
out=$("$BIN" --session "$SES" --json eval 'window.webglOK' 2>&1)
ok no-webgl "[[ '$out' == *'\"value\":false'* ]]" "WebGL available in blind mode: $out"
out=$("$BIN" --session "$SES" --json eval 'new Promise(function(r){var n=0;function f(){n++;requestAnimationFrame(f)}requestAnimationFrame(f);setTimeout(function(){r(n)},250)})' 2>&1)
ok no-frames "[[ '$out' == *'\"value\":0'* ]]" "requestAnimationFrame fired in blind mode: $out"

"$BIN" --session "$SES" nav "file://$PWD/tests/fixtures/form.html" --wait load >/dev/null 2>&1
out=$("$BIN" --session "$SES" --json fill '#name' 'hola' 2>&1)
out=$("$BIN" --session "$SES" --json eval 'document.getElementById("name").value' 2>&1)
ok blind-fill "[[ '$out' == *'\"value\":\"hola\"'* ]]" "fill failed: $out"
out=$("$BIN" --session "$SES" --json click '#clicks' 2>&1)
out=$("$BIN" --session "$SES" --json eval 'document.getElementById("clicks").textContent' 2>&1)
ok blind-click "[[ '$out' == *'clicks 1'* ]]" "click failed: $out"
out=$("$BIN" --session "$SES" snapshot --interactive 2>&1)
ok blind-snapshot "[[ '$out' == *'@e'* ]]" "snapshot failed: $out"

for cmd in "shot $TMP/x.png" "pdf $TMP/x.pdf" "record start $TMP/x.webm"; do
    # shellcheck disable=SC2086
    out=$("$BIN" --session "$SES" $cmd 2>&1 >/dev/null); rc=$?
    ok "blind-refuses-${cmd%% *}" "[[ $rc != 0 && '$out' == *'blind mode'* ]]" "$cmd should fail in blind mode (rc=$rc): $out"
done
out=$("$BIN" --session "$SES" --json status 2>&1)
ok status-blind "[[ '$out' == *'\"blind\":true'* ]]" "status lacks blind: $out"
"$BIN" --session "$SES" stop >/dev/null 2>&1

out=$("$BIN" --session "$SES" --json start --no-webgl --no-gov --port "$PORT" --user-data-dir "$TMP/ud2" 2>&1)
rc=$?
ok start-nowebgl "[[ $rc == 0 && '$out' == *'\"no_webgl\":true'* ]]" "start --no-webgl: $out"
"$BIN" --session "$SES" nav "file://$PWD/tests/fixtures/render.html" --wait load >/dev/null 2>&1
out=$("$BIN" --session "$SES" --json eval 'window.webglOK' 2>&1)
ok nowebgl-off "[[ '$out' == *'\"value\":false'* ]]" "WebGL available in --no-webgl: $out"
"$BIN" --session "$SES" shot "$TMP/ok.png" >/dev/null 2>&1; rc=$?
ok nowebgl-shot "[[ $rc == 0 && -s '$TMP/ok.png' ]]" "--no-webgl screenshot failed"
ok nowebgl-png "[[ \$(od -An -c -N8 '$TMP/ok.png' | tr -d ' ') == *'PNG'* ]]" "--no-webgl file is not a PNG"
"$BIN" --session "$SES" stop >/dev/null 2>&1

out=$("$BIN" --session "$SES" start --blind --headful --no-gov --port "$PORT" --user-data-dir "$TMP/ud3" 2>&1); rc=$?
ok blind-headful "[[ $rc == 2 && '$out' == *'headless'* ]]" "--blind --headful should be a usage error: $out"

# A named login profile uses the headless shell in blind mode (frames still off).
"$BIN" profile create blindprof >/dev/null 2>&1
out=$("$BIN" --session "$SESU" --json start --blind --user blindprof --no-gov --port "$PORT2" 2>&1)
rc=$?
ok blind-user "[[ $rc == 0 && '$out' == *headless-shell* && '$out' == *'blindprof'* ]]" "start --blind --user: $out"
"$BIN" --session "$SESU" nav "file://$PWD/tests/fixtures/render.html" --wait load >/dev/null 2>&1
out=$("$BIN" --session "$SESU" --json eval 'new Promise(function(r){var n=0;function f(){n++;requestAnimationFrame(f)}requestAnimationFrame(f);setTimeout(function(){r(n)},200)})' 2>&1)
ok user-no-frames "[[ '$out' == *'\"value\":0'* ]]" "rAF fired with --blind --user: $out"
"$BIN" --session "$SESU" stop >/dev/null 2>&1

echo "blind tests: $pass passed, $fail failed"
[ "$fail" = 0 ]
