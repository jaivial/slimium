#!/usr/bin/env bash
# Functional test of `slimium start --engine native` (build/slimium-native, no-render engine)
# against the deterministic fixture in bench/native/www (HTTP + WebSocket on 127.0.0.1).
# Env: SLIM_BIN (default ./slimium), SLIM_NATIVE_TEST_PORT (CDP, default 9658),
#      SLIM_NATIVE_FIXTURE_PORT (HTTP fixture, default 8681), SLIM_STATE_DIR (default: temp dir).
set -u
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-./slimium}
PORT=${SLIM_NATIVE_TEST_PORT:-9658}
FPORT=${SLIM_NATIVE_FIXTURE_PORT:-8681}
[ -x "$BIN" ] || { echo "missing $BIN (run make)"; exit 1; }
[ -x build/slimium-native ] || { echo "missing build/slimium-native (run make)"; exit 1; }
own_state=0
if [ -z "${SLIM_STATE_DIR:-}" ]; then SLIM_STATE_DIR=$(mktemp -d /tmp/slim-native-state.XXXXXX); own_state=1; fi
export SLIM_STATE_DIR
UDD=$(mktemp -d /tmp/slim-native-udd.XXXXXX)
SES=nt$$
FPID=
cleanup() {
    "$BIN" --session "$SES" stop >/dev/null 2>&1
    [ -n "$FPID" ] && kill "$FPID" 2>/dev/null
    rm -rf "$UDD"
    [ "$own_state" = 1 ] && rm -rf "$SLIM_STATE_DIR"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

python3 bench/native/fixture.py "$FPORT" >/dev/null 2>&1 &
FPID=$!
for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$FPORT) 2>/dev/null && break; sleep 0.1; done
BASE=http://127.0.0.1:$FPORT

pass=0 fail=0 LAST=
S() { "$BIN" --session "$SES" "$@"; }
ok() { # NAME CMD... : expect exit 0
    local n=$1; shift
    if LAST=$("$@" 2>&1); then pass=$((pass + 1)); else echo "FAIL [$n] rc=$?: ${LAST:0:300}"; fail=$((fail + 1)); fi
}
has() { # NAME NEEDLE CMD... : exit 0 and output contains NEEDLE
    local n=$1 want=$2; shift 2
    LAST=$("$@" 2>&1); local rc=$?
    if [ $rc = 0 ] && [[ "$LAST" == *"$want"* ]]; then pass=$((pass + 1)); else echo "FAIL [$n] rc=$rc want '$want' got: ${LAST:0:300}"; fail=$((fail + 1)); fi
}
bad() { # NAME CMD... : expect a non-zero exit with a one-line error
    local n=$1; shift
    if LAST=$("$@" 2>&1); then echo "FAIL [$n] expected an error, got: ${LAST:0:200}"; fail=$((fail + 1)); else pass=$((pass + 1)); fi
}

has start "native" S --port "$PORT" --json start --engine native --user-data-dir "$UDD"
has status "SlimiumNative" S status
has nav "Native engine fixture" S nav "$BASE/index.html"
has title "Native engine fixture" S title
has checks "dom-ok timer-ok fetch-alpha,beta,gamma 200-xhr-ok ws-hello|echo:ping" S eval "new Promise(r=>{const f=()=>{const t=[...document.querySelectorAll('#checks span')].map(e=>e.textContent).join(' ');t.includes('pending')?setTimeout(f,50):r(t)};f()})"
has checks2 "cookie-cli=2&srv=1 storage-v1 dyn-ok" S eval "[...document.querySelectorAll('#checks span')].map(e=>e.textContent).join(' ')"
has early-script "loading true" S eval "window.__early + ' ' + window.appLoaded"
has text "Plain text with a link." S text
has text-sel "secret panel" S html '#panel'
has hidden "none" S eval "getComputedStyle(document.getElementById('panel')).display"
has click-inline "clicked 1" sh -c "$BIN --session $SES click '#counter' >/dev/null && $BIN --session $SES text '#counter'"
has dblclick "clicked 3" sh -c "$BIN --session $SES dblclick '#counter' >/dev/null && $BIN --session $SES text '#counter'"
has click-listener "block" sh -c "$BIN --session $SES click '#show' >/dev/null && $BIN --session $SES eval \"getComputedStyle(document.getElementById('panel')).display\""
has fill "bob" sh -c "$BIN --session $SES fill '#user' bob >/dev/null && $BIN --session $SES eval \"document.getElementById('user').value\""
has type-keys "!" sh -c "$BIN --session $SES type '#user' '!' >/dev/null && $BIN --session $SES text '#keys'"
has select "es" sh -c "$BIN --session $SES select '#lang' es >/dev/null && $BIN --session $SES eval \"document.getElementById('lang').value\""
has check "true" sh -c "$BIN --session $SES check '#agree' >/dev/null && $BIN --session $SES eval \"document.getElementById('agree').checked\""
ok type-area S type '#msg' 'hi there'
has submit "submitted:user=bob%21&lang=es&msg=hi+there&agree=yes" sh -c "$BIN --session $SES click '#go' >/dev/null && $BIN --session $SES wait '#out:not(:empty)' >/dev/null && $BIN --session $SES text '#out'"
has press-enter "submitted:user=bob%21x" sh -c "$BIN --session $SES type '#user' x >/dev/null && $BIN --session $SES press Enter >/dev/null && sleep 0.3 && $BIN --session $SES text '#out'"
has snapshot "button \"Sign in\"" S snapshot
has find "@e" S find 'role=button'
has cookies "srv" S cookies
ok cookie-set S cookie-set extra 42 --url "$BASE/"
has cookie-js "extra=42" S eval "document.cookie"
has localstorage "v1" S eval "localStorage.getItem('k')"
has wait-text "found h1" S wait 'h1'
ok wait-load S wait-load
has link-nav "Page two" sh -c "$BIN --session $SES click '#next' >/dev/null && sleep 0.3 && $BIN --session $SES title"
has back "index.html" sh -c "$BIN --session $SES back >/dev/null && $BIN --session $SES url"
has storage-persist "v2" S eval "localStorage.getItem('k')"
has open-tab "Page two" S open "$BASE/page2.html"
has tabs "page2.html" S tabs
ok close-tab S close
has console "hello-console" sh -c "$BIN --session $SES eval \"setTimeout(()=>console.log('hello-console'),200)\" >/dev/null && $BIN --session $SES console --timeout 1500"
has exception "boom" sh -c "$BIN --session $SES eval \"throw new Error('boom')\" 2>&1; true"
has html "<h1 id=\"title\">" S html
has mem "pss" S --json mem
has offline "net::ERR_INTERNET_DISCONNECTED" sh -c "$BIN --session $SES offline on >/dev/null; $BIN --session $SES eval \"fetch('/api/data').then(()=>'online',e=>'net::ERR_INTERNET_DISCONNECTED')\"; $BIN --session $SES offline off >/dev/null"
bad screenshot S shot /tmp/slim-native-shot.png
has screenshot-msg "no-render" sh -c "$BIN --session $SES shot /tmp/slim-native-shot.png 2>&1; true"
has cdp-unsupported "not supported" sh -c "$BIN --session $SES cdp Profiler.enable 2>&1; true"
has protocol "Runtime" sh -c "curl -s http://127.0.0.1:$PORT/json/protocol"
# own RSS of the slimium CLI stays small even with this engine
if [ -x /usr/bin/time ]; then
    rss=$( { /usr/bin/time -f '%M' "$BIN" --session "$SES" eval 1 >/dev/null; } 2>&1 | tail -1)
    if [ "${rss:-99999}" -lt 4096 ]; then pass=$((pass + 1)); else echo "FAIL [cli-rss] ${rss} KB"; fail=$((fail + 1)); fi
fi
# whole engine (one process) stays far below a Chromium/V8 engine on this page
pss=$(S --json mem | sed -n 's/.*"pss_kb":\([0-9]*\).*/\1/p')
if [ -n "$pss" ] && [ "$pss" -lt 40000 ]; then pass=$((pass + 1)); else echo "FAIL [engine-pss] ${pss:-?} KB"; fail=$((fail + 1)); fi
has stop "stopped" S stop
# MCP: browser_start {engine:"native"} then navigate/text/stop through the stdio server
has mcp "MCP-NATIVE-OK" python3 - "$BIN" "$SES-mcp" "$BASE" "$((PORT + 1))" "$UDD-mcp" <<'PY'
import json, subprocess, sys
b, ses, base, port, udd = sys.argv[1:6]
p = subprocess.Popen([b, "--session", ses, "mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
n = 0
def call(m, params):
    global n
    n += 1
    p.stdin.write(json.dumps({"jsonrpc": "2.0", "id": n, "method": m, "params": params}) + "\n"); p.stdin.flush()
    while True:
        r = json.loads(p.stdout.readline())
        if r.get("id") == n: return r
def tool(name, **kw):
    r = call("tools/call", {"name": name, "arguments": kw})["result"]
    if r.get("isError"): raise SystemExit("tool %s failed: %s" % (name, r))
    return r["content"][0]["text"]
call("initialize", {"protocolVersion": "2024-11-05", "capabilities": {}, "clientInfo": {"name": "t", "version": "1"}})
try:
    assert "native" in tool("browser_start", engine="native", userDataDir=udd, port=int(port))
    tool("navigate", url=base + "/index.html")
    assert "Native fixture" in tool("text")
    print("MCP-NATIVE-OK")
finally:
    try: tool("browser_stop")
    except BaseException: pass
    p.stdin.close(); p.wait(10)
PY
rm -rf "$UDD-mcp"
sleep 0.3
if (exec 3<>/dev/tcp/127.0.0.1/$((PORT + 1))) 2>/dev/null; then echo "FAIL [mcp-stop] engine still listening on $((PORT + 1))"; fail=$((fail + 1)); else pass=$((pass + 1)); fi
echo "native: $pass passed, $fail failed (engine pss ${pss:-?} KB)"
[ "$fail" = 0 ]
