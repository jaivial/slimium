#!/usr/bin/env bash
# Web Workers in slimium-native (build/slimium-native): dedicated workers as second JS contexts
# on the same runtime and loop. postMessage round trips with structured clone (cross-realm
# types, cycles), importScripts, module workers + dynamic import, uncaught errors, failed script
# loads, terminate()/close(), timers, MessageChannel ports moved to a worker, BroadcastChannel,
# navigator.locks across contexts, nested workers, and IndexedDB shared by page and worker.
# Env: SLIM_BIN (default ./slimium), SLIM_NATIVE_WORKER_PORT (CDP, default 9661),
#      SLIM_NATIVE_WORKER_FIXTURE_PORT (HTTP, default 8683), SLIM_STATE_DIR (default: temp dir).
set -u
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-./slimium}
PORT=${SLIM_NATIVE_WORKER_PORT:-9661}
FPORT=${SLIM_NATIVE_WORKER_FIXTURE_PORT:-8683}
[ -x "$BIN" ] || { echo "missing $BIN (run make)"; exit 1; }
[ -x build/slimium-native ] || { echo "native_worker: skipped (no build/slimium-native; NATIVE=0?)"; exit 0; }
own_state=0
if [ -z "${SLIM_STATE_DIR:-}" ]; then SLIM_STATE_DIR=$(mktemp -d /tmp/slim-nwork-state.XXXXXX); own_state=1; fi
export SLIM_STATE_DIR
UDD=$(mktemp -d /tmp/slim-nwork-udd.XXXXXX)
SES=nk$$
FPID=
cleanup() {
    "$BIN" --session "$SES" stop >/dev/null 2>&1
    [ -n "$FPID" ] && kill "$FPID" 2>/dev/null
    rm -rf "$UDD"
    [ "$own_state" = 1 ] && rm -rf "$SLIM_STATE_DIR"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

python3 tests/fixtures/worker/server.py "$FPORT" >/dev/null 2>&1 &
FPID=$!
for _ in $(seq 50); do (exec 3<>/dev/tcp/127.0.0.1/$FPORT) 2>/dev/null && break; sleep 0.1; done
BASE=http://127.0.0.1:$FPORT

pass=0 fail=0 LAST=
S() { "$BIN" --session "$SES" "$@"; }
has() { # NAME NEEDLE CMD... : exit 0 and output contains NEEDLE
    local n=$1 want=$2; shift 2
    LAST=$("$@" 2>&1); local rc=$?
    if [ $rc = 0 ] && [[ "$LAST" == *"$want"* ]]; then pass=$((pass + 1)); else echo "FAIL [$n] rc=$rc want '$want' got: ${LAST:0:400}"; fail=$((fail + 1)); fi
}
E() { S --timeout 15000 eval "$1"; }
# run worker script $1 (options $2), post $3, answer with the first message / error as text
W() {
    local o=${2:-} post=
    [ -n "$o" ] || o='{}'
    [ -n "${3:-}" ] && post="w.postMessage($3);"
    E "new Promise(r => { const w = new Worker('$1', $o); w.onmessage = e => r(typeof e.data === 'string' ? e.data : JSON.stringify(e.data)); w.onerror = e => { e.preventDefault(); r('error ' + e.message + ' @' + e.filename + ':' + e.lineno); }; $post })"
}
pss() { S --json mem | sed -n 's/.*"pss_kb":\([0-9]*\).*/\1/p'; }

has start "native" "$BIN" --session "$SES" --port "$PORT" --json start --engine native --user-data-dir "$UDD"
has nav "worker fixture" S nav "$BASE/"
p0=$(pss)

# global scope, structured clone of every built-in type (made in the worker's realm), cycles
CLONE="(() => { const o = {date: new Date(3), bytes: new Uint8Array([1, 2, 3]), map: new Map([[1, 'a']]), set: new Set([2]), list: [1, [2]], re: /x/g, buf: new ArrayBuffer(4), err: new TypeError('t'), s: 'str'}; o.self = o; return o; })()"
has scope '"self":true,"scope":true,"dedicated":true,"noDocument":true,"noWindow":true,"name":"w1"' E "new Promise(r => { const w = new Worker('echo.js', {name: 'w1'}); w.onmessage = e => r(JSON.stringify(e.data.facts)); w.postMessage($CLONE); })"
has location "\"href\":\"$BASE/echo.js\",\"origin\":\"$BASE\"" echo "$LAST"
has clone-types '"types":"true,true,true,true,true,true,true,true,true","cyc":true' echo "$LAST"
has apis '"apis":"function,function,function,function,object,function,object,function,undefined"' echo "$LAST"
has clone-back "true 3 Uint8Array 1,2,3 a 2 TypeError t" E "new Promise(r => { const w = new Worker('echo.js'); w.onmessage = e => { const d = e.data.echo; r([d.self === d, d.date.getTime(), d.bytes.constructor.name, [...d.bytes].join(), d.map.get(1), [...d.set][0], d.err.name, d.err.message].join(' ')); }; w.postMessage($CLONE); })"
has clone-func "DataCloneError" E "(() => { try { new Worker('echo.js').postMessage({f() {}}); return 'no'; } catch (e) { return e.name; } })()"

has importScripts "42 NetworkError" W imp.js
has error-event "error Uncaught RangeError: boom from worker @$BASE/err.js:1" W err.js
has timers "ticks 3 true" W timers.js
has module "module 42 2 true" W mod.js "{type: 'module'}" 21
has load-fail "load error error" E "new Promise(r => { const w = new Worker('missing.js'); w.onerror = e => r('load error ' + e.type); })"
has blob "blob functionblob:" E "new Promise(r => { const w = new Worker(URL.createObjectURL(new Blob(['postMessage(typeof importScripts + location.protocol)']))); w.onmessage = e => r('blob ' + e.data); })"
has cross-origin "SecurityError" E "(() => { try { new Worker('http://example.invalid/w.js'); return 'no'; } catch (e) { return e.name; } })()"
has terminate "after terminate 1" E "new Promise(r => { const w = new Worker('echo.js'); let n = 0; w.onmessage = () => n++; w.postMessage(1); setTimeout(() => { w.terminate(); w.postMessage(2); setTimeout(() => r('after terminate ' + n), 150); }, 150); })"
has self-close "closed ok" E "new Promise(r => { const w = new Worker('echo.js'); w.onmessage = () => r('unexpected'); w.postMessage({cmd: 'close'}); setTimeout(() => { w.postMessage(1); setTimeout(() => r('closed ok'), 150); }, 150); })"
has nested "nested hi inner" W nested.js
has port "port:ping" E "new Promise(r => { const w = new Worker('echo.js'); const ch = new MessageChannel(); ch.port1.onmessage = e => { if (e.data === 'port ready') ch.port1.postMessage('ping'); else r(e.data); }; w.postMessage({cmd: 'port'}, [ch.port2]); })"
has broadcast "worker got hello" E "new Promise(r => { const w = new Worker('bc.js'); const bc = new BroadcastChannel('fixture'); bc.onmessage = e => r(e.data); w.onmessage = () => bc.postMessage('hello'); })"
# a lock held by a worker blocks the page until the worker dies (WhatsApp's kill-switch lock)
has locks "busy null -> granted after terminate" E "new Promise(r => { const w = new Worker(URL.createObjectURL(new Blob([\"navigator.locks.request('k', () => { postMessage('held'); return new Promise(() => {}); });\"]))); w.onmessage = async () => { const busy = await navigator.locks.request('k', {ifAvailable: true}, l => l); const q = await navigator.locks.query(); navigator.locks.request('k', l => r('busy ' + busy + ' -> granted after terminate' + (q.held.length === 1 ? '' : ' (query ' + JSON.stringify(q) + ')'))); setTimeout(() => w.terminate(), 50); }; })"
has steal "stolen AbortError" E "new Promise(r => { navigator.locks.request('s', () => new Promise(() => {})).catch(e => r('stolen ' + e.name)); setTimeout(() => navigator.locks.request('s', {steal: true}, () => {}), 20); })"
# IndexedDB: one store per origin, seen by the page and its workers
IDB="new Promise(r => { const rq = indexedDB.open('shared', 1); rq.onupgradeneeded = () => rq.result.createObjectStore('kv'); rq.onsuccess = () => { const db = rq.result; const tx = db.transaction('kv', 'readwrite'); tx.objectStore('kv').put({n: 5, bytes: new Uint8Array([1]), when: new Date(1)}, 'fromPage'); tx.oncomplete = () => { const w = new Worker('idb.js'); w.onmessage = e => { const g = db.transaction('kv').objectStore('kv').get('fromWorker'); g.onsuccess = () => r(e.data + ' | page read ' + g.result.tag + ' ' + (g.result.bytes instanceof Uint8Array) + ' ' + (g.result.when instanceof Date) + ' ' + g.result.when.getTime()); }; }; }; })"
has idb-shared "worker read 5 true true | page read worker true true 5" E "$IDB"
has idb-autoinc "1,2,3" E "new Promise(r => { const rq = indexedDB.open('ai', 1); rq.onupgradeneeded = () => rq.result.createObjectStore('s', {autoIncrement: true}); rq.onsuccess = () => { const tx = rq.result.transaction('s', 'readwrite'); const st = tx.objectStore('s'); const ks = []; for (const v of ['a', 'b', 'c']) st.add(v).onsuccess = e => ks.push(e.target.result); tx.oncomplete = () => r(ks.join()); }; })"
# workers die with their document, and a document without workers pays nothing for them
has nav2 "worker fixture" S nav "$BASE/?again"
has idb-persisted "worker" E "new Promise(r => { const rq = indexedDB.open('shared', 1); rq.onsuccess = () => { const g = rq.result.transaction('kv').objectStore('kv').get('fromWorker'); g.onsuccess = () => r(g.result.tag); }; })"
sleep 1
p1=$(pss)
# (skipped under ASan: its quarantine keeps freed memory)
if [[ "${SLIM_NATIVE:-}" == */asan/* ]] || { [ -n "$p0" ] && [ -n "$p1" ] && [ $((p1 - p0)) -lt 6144 ]; }; then pass=$((pass + 1)); else echo "FAIL [workers-freed] pss ${p0:-?} -> ${p1:-?} KB"; fail=$((fail + 1)); fi
has stop "stopped" S stop
echo "native_worker: $pass passed, $fail failed"
[ "$fail" = 0 ]
