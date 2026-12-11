#!/usr/bin/env bash
# Vault: crypto selftest, init/unlock/lock, credentials never printed, fill+submit into a real
# login form (checked server side), encrypted session save/load, tamper and wrong-password refusal.
set -u
cd "$(dirname "$0")/.." || exit 2
S=${SLIM_BIN:-$PWD/slimium}
T=$(mktemp -d /tmp/vault-test.XXXXXX)
export SLIM_STATE_DIR=$T/st SLIM_VAULT_FILE=$T/vault.slv SLIM_VAULT_KEYCACHE=$T/st/vault.key
mkdir -p $T/st && chmod 700 $T/st
PORT=${SLIM_VAULT_TEST_PORT:-9566} HPORT=${SLIM_VAULT_HTTP_PORT:-8890}
fail=0; ck(){ if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=$((fail+1)); fi; }
MASTER='correct horse battery 42'
SITEPW='s1te-Pa55-not-in-output'
python3 - "$HPORT" "$T" <<'PY' &
import http.server, socketserver, sys, urllib.parse, json
port, T = int(sys.argv[1]), sys.argv[2]
FORM = b"""<!doctype html><title>Login</title><form method=post action=/login>
<input name=email type=email placeholder=Email><input name=pw type=password><button>Sign in</button></form>"""
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path.startswith('/basic'):
            import base64
            want = 'Basic ' + base64.b64encode(b'basicuser:' + open(T + '/bpw').read().encode()).decode()
            if self.headers.get('Authorization') != want:
                self.send_response(401); self.send_header('WWW-Authenticate', 'Basic realm="t"'); self.end_headers(); return
            open(T + '/basic-hits', 'a').write(self.path + '\n')
            body = b'<title>Basic OK</title><img src="/basic/sub.png">'
            self.send_response(200); self.send_header('Content-Type','text/html'); self.end_headers(); self.wfile.write(body); return
        if self.path.startswith('/account'):
            ok = 'sid=good' in (self.headers.get('Cookie') or '')
            body = (b'<title>Account</title><h1>Welcome back</h1>' if ok else b'<title>Login</title><h1>Not signed in</h1>')
        else: body = FORM
        self.send_response(200); self.send_header('Content-Type','text/html'); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        n = int(self.headers.get('Content-Length', 0)); q = urllib.parse.parse_qs(self.rfile.read(n).decode())
        open(T + '/posted.json', 'w').write(json.dumps({k: v[0] for k, v in q.items()}))
        self.send_response(302); self.send_header('Set-Cookie','sid=good; Path=/; Max-Age=3600'); self.send_header('Location','/account'); self.end_headers()
socketserver.TCPServer.allow_reuse_address = True
socketserver.TCPServer(('127.0.0.1', port), H).serve_forever()
PY
H=$!
trap '$S --session vt stop >/dev/null 2>&1; kill $H 2>/dev/null; rm -rf $T' EXIT
sleep 0.5
OUT=$T/all-output.txt; : > $OUT
run() { "$S" "$@" 2>&1 | tee -a $OUT; }

ck crypto-selftest "$S vault selftest >/dev/null"
printf '%s\n' "$MASTER" | run vault init --password-stdin --iterations 20000 >/dev/null
ck vault-file-0600 '[ "$(stat -c %a $SLIM_VAULT_FILE)" = 600 ]'
ck locked-refuses "! $S vault cred list </dev/null >/dev/null 2>&1"
ck wrong-password "! (printf 'nope-nope\n' | $S vault unlock --password-stdin >/dev/null 2>&1)"
printf '%s\n' "$MASTER" | run vault unlock --password-stdin --ttl 120 >/dev/null
ck unlocked '$S --json vault status | grep -q "\"unlocked\":true"'
printf '%s\n' "$SITEPW" | run vault cred add 127.0.0.1 --user ada@example.test --password-stdin >/dev/null
run --json vault cred list >/dev/null
ck file-is-ciphertext "! grep -q -e ada@example -e $SITEPW $SLIM_VAULT_FILE"

$S --session vt start --port $PORT --user-data-dir $T/udd >/dev/null
$S --session vt nav http://127.0.0.1:$HPORT/login >/dev/null
run --session vt --json vault fill --submit >/dev/null
sleep 1
ck fill-reached-server "python3 -c \"import json;d=json.load(open('$T/posted.json'));exit(0 if d=={'email':'ada@example.test','pw':'$SITEPW'} else 1)\""
ck signed-in '[ "$($S --session vt title)" = Account ]'
run --session vt vault session save 127.0.0.1 >/dev/null
$S --session vt cookies-clear >/dev/null; $S --session vt nav http://127.0.0.1:$HPORT/account >/dev/null
ck cookies-cleared '[ "$($S --session vt title)" = Login ]'
run --session vt vault session load 127.0.0.1 >/dev/null
$S --session vt nav http://127.0.0.1:$HPORT/account >/dev/null
ck session-restored '[ "$($S --session vt title)" = Account ]'
ck no-secret-in-any-output "! grep -q -e $SITEPW -e 'sid=good' -e '\"good\"' $OUT"

# ---- HTTP basic auth from the vault
BPW='b4sic:p@ss/w%rd'; printf '%s' "$BPW" > $T/bpw
printf '%s\n' "$BPW" | run vault cred add localhost --user basicuser --password-stdin >/dev/null
run --session vt vault basic-auth http://localhost:$HPORT/basic/page >/dev/null
ck basic-auth-page '[ "$($S --session vt title)" = "Basic OK" ]'
sleep 0.5
ck basic-auth-subresource "grep -q '^/basic/sub.png' $T/basic-hits"
ck basic-auth-url-clean "! $S --session vt url | grep -q basicuser"
ck no-basic-secret-in-output "! grep -qF -e \"$BPW\" -e 'b4sic' $OUT"
cp $SLIM_VAULT_FILE $T/v.bak
python3 - "$SLIM_VAULT_FILE" <<'PY'
import json,sys,base64
p=sys.argv[1]; d=json.load(open(p)); ct=bytearray(base64.b64decode(d['ct'])); ct[3]^=1
d['ct']=base64.b64encode(bytes(ct)).decode(); json.dump(d,open(p,'w'))
PY
ck tamper-detected "! $S vault cred list >/dev/null 2>&1"
cp $T/v.bak $SLIM_VAULT_FILE; chmod 600 $SLIM_VAULT_FILE
run vault lock >/dev/null
ck lock-forgets-key "[ ! -e $SLIM_VAULT_KEYCACHE ] && ! $S vault cred list </dev/null >/dev/null 2>&1"
echo "== vault: $fail failed"; [ $fail = 0 ]
