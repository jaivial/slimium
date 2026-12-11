#!/usr/bin/env bash
# ask (login form, OTP by link, live view with control) and otp capture, end to end.
set -u
cd "$(dirname "$0")/.." || exit 2
S=${SLIM_BIN:-$PWD/slimium}
T=$(mktemp -d /tmp/ask-test.XXXXXX)
export SLIM_STATE_DIR=$T/st SLIM_VAULT_FILE=$T/vault.slv SLIM_VAULT_KEYCACHE=$T/st/vault.key SLIM_OTP_STORE=$T/otp.json
mkdir -p $T/st && chmod 700 $T/st
PORT=${SLIM_ASK_TEST_PORT:-9567} HPORT=${SLIM_ASK_HTTP_PORT:-8891}
fail=0; ck(){ if eval "$2"; then echo "ok   $1"; else echo "FAIL $1 ${3:-}"; fail=$((fail+1)); fi; }
SITEPW='Ask-Pa55-never-printed'
python3 - "$HPORT" "$T" <<'PY' &
import http.server, socketserver, sys, urllib.parse, json, io, base64
port, T = int(sys.argv[1]), sys.argv[2]
import qrcode, qrcode.image.svg
QURI = 'otpauth://totp/Pix:bob%40x.test?secret=KRSXG5CTMVRXEZLUKN2XAZLSKNSWG4TFOQ&issuer=Pix'
def png(scale=6):   # stdlib-only PNG (8-bit grey)
    import zlib, struct
    q = qrcode.QRCode(border=4); q.add_data(QURI); q.make(fit=True); m = q.get_matrix(); n = len(m) * scale
    raw = b''.join(b'\x00' + bytes(0 if m[y // scale][x // scale] else 255 for x in range(n)) for y in range(n))
    ch = lambda t, d: struct.pack('>I', len(d)) + t + d + struct.pack('>I', zlib.crc32(t + d) & 0xffffffff)
    return b'\x89PNG\r\n\x1a\n' + ch(b'IHDR', struct.pack('>IIBBBBB', n, n, 8, 0, 0, 0, 0)) + ch(b'IDAT', zlib.compress(raw)) + ch(b'IEND', b'')
PNG = png()
SVG = qrcode.make(QURI, image_factory=qrcode.image.svg.SvgPathImage, box_size=10).to_string().decode()
SVG = SVG[SVG.index('<svg'):]
RECTS = (lambda M: f'<svg viewBox="0 0 {len(M)} {len(M)}" width="220" height="220" shape-rendering="crispEdges">' + ''.join(f'<rect x="{c}" y="{r}" width="1" height="1"/>' for r, row in enumerate(M) for c, v in enumerate(row) if v) + '</svg>')((lambda q: (q.add_data(QURI), q.make(fit=True), q.get_matrix())[2])(qrcode.QRCode(border=2)))
q = qrcode.QRCode(border=4); q.add_data(QURI); q.make(fit=True); MAT = json.dumps([[1 if v else 0 for v in r] for r in q.get_matrix()])
PAGES = {
 '/login': b"<!doctype html><title>Login</title><form method=post action=/login><input name=email type=email><input name=pw type=password><button>Go</button></form>",
 '/code': b"<!doctype html><title>Code</title><input id=code autocomplete=one-time-code>",
 '/btn': b"<!doctype html><title>Before</title><style>button{position:fixed;left:0;top:0;width:100vw;height:50vh}</style><button onclick=\"document.title='Clicked'\">x</button><input id=i style='position:fixed;top:60vh' autofocus oninput=\"document.title='T:'+this.value\">",
 '/enroll-uri': b"<!doctype html><title>2FA</title><a href='otpauth://totp/Acme:ada%40x.test?secret=JBSWY3DPEHPK3PXP&issuer=Acme'><img alt=qr width=150 height=150></a>",
 '/enroll-key': b"<!doctype html><title>2FA</title><div><p>Can't scan it? Enter this setup key:</p><code>GEZD GNBV GY3T QOJQ GEZD GNBV GY3T QOJQ</code></div>",
 '/plain': b"<!doctype html><title>Plain</title><p>nothing here</p>",
 '/qr-png': b"<!doctype html><title>QR</title><p>Scan with your authenticator</p><img class=qr src='data:image/png;base64," + base64.b64encode(PNG) + b"' width=200 height=200>",
 '/qr-xo': ("<!doctype html><title>QR</title><img alt='2fa qr' src='http://localhost:%d/qr.png' width=220 height=220>" % port).encode(),
 '/qr-canvas': ("<!doctype html><title>QR</title><canvas id=c width=300 height=300></canvas><script>var m=" + MAT + ",x=document.getElementById('c').getContext('2d'),s=300/m.length;x.fillStyle='#fff';x.fillRect(0,0,300,300);x.fillStyle='#111';m.forEach(function(r,i){r.forEach(function(v,j){if(v)x.fillRect(Math.floor(j*s),Math.floor(i*s),Math.ceil(s),Math.ceil(s))})})</script>").encode(),
 '/qr-svgrect': ("<!doctype html><title>QR</title><p>Scan it</p>" + RECTS).encode(),
 '/qr-svg': ("<!doctype html><title>QR</title><div style='width:240px;height:240px'>" + SVG.replace('<svg', '<svg width=240 height=240', 1) + "</div>").encode(),
}
class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path == '/qr.png':
            self.send_response(200); self.send_header('Content-Type','image/png'); self.end_headers(); self.wfile.write(PNG); return
        body = PAGES.get(self.path.split('?')[0], PAGES['/plain'])
        self.send_response(200); self.send_header('Content-Type','text/html'); self.end_headers(); self.wfile.write(body)
    def do_POST(self):
        n = int(self.headers.get('Content-Length', 0)); q = urllib.parse.parse_qs(self.rfile.read(n).decode())
        open(T + '/posted.json', 'w').write(json.dumps({k: v[0] for k, v in q.items()}))
        self.send_response(302); self.send_header('Location','/plain'); self.end_headers()
socketserver.TCPServer.allow_reuse_address = True
socketserver.TCPServer(('127.0.0.1', port), H).serve_forever()
PY
H=$!
cleanup() { for f in $T/st/ask/*.json; do [ -e "$f" ] && "$S" ask cancel "$(basename "$f" .json)" >/dev/null 2>&1; done; "$S" --session at stop >/dev/null 2>&1; kill $H 2>/dev/null; rm -rf $T; }
trap cleanup EXIT
sleep 0.5
OUT=$T/out.txt; : > $OUT
run() { "$S" "$@" 2>&1 | tee -a $OUT; }
field() { python3 -c "import json,sys;print(json.load(sys.stdin)$1)"; }

printf 'master-pass-123\n' | $S vault init --password-stdin --iterations 20000 >/dev/null
ck login-needs-unlocked "! $S ask login example.test >/dev/null 2>&1"
printf 'master-pass-123\n' | $S vault unlock --password-stdin >/dev/null
$S --session at start --port $PORT --user-data-dir $T/udd >/dev/null

# ---- login form by link
J=$(run --json ask login 127.0.0.1 --reason "QA login"); ID=$(echo "$J" | field "['id']"); URL=$(echo "$J" | field "['url']")
ck login-url "echo '$URL' | grep -Eq '^http://127.0.0.1:[0-9]+/a/[0-9a-f]{32}$'"
ck form-served "curl -fsS '$URL' | grep -q 'name=password'"
ck bad-token-404 "[ \"\$(curl -s -o /dev/null -w '%{http_code}' \"\${URL%/*}/00000000000000000000000000000000\")\" = 404 ]"
ck form-headers "curl -sSI '$URL' | grep -qi 'frame-ancestors .none.'"
curl -fsS --data-urlencode "username=ada@example.test" --data-urlencode "password=$SITEPW" "$URL" | grep -q Saved
ck login-answer-saved "[ \$? = 0 ]"
$S --session at nav http://127.0.0.1:$HPORT/login >/dev/null
run --session at --json ask wait $ID --timeout-s 10 --fill auto --submit >/dev/null
sleep 1
ck login-fill-submitted "python3 -c \"import json;d=json.load(open('$T/posted.json'));exit(0 if d=={'email':'ada@example.test','pw':'$SITEPW'} else 1)\""
ck login-server-exited "! curl -s -m 2 '$URL' >/dev/null"

# ---- OTP by link: blocking wait, typed without echo, single use
J=$(run --json ask otp 127.0.0.1 --ttl 60); ID=$(echo "$J" | field "['id']"); URL=$(echo "$J" | field "['url']")
( sleep 2; curl -fsS --data 'code=482913' "$URL" >/dev/null ) &
$S --session at nav http://127.0.0.1:$HPORT/code >/dev/null
t0=$(date +%s)
run --session at --json ask wait $ID --timeout-s 20 --fill '#code' >/dev/null
ck otp-wait-blocked '[ $(( $(date +%s) - t0 )) -ge 1 ]'
ck otp-filled '[ "$($S --session at eval "document.getElementById(\"code\").value")" = 482913 ]'
ck otp-single-use "! $S ask wait $ID --timeout-s 1 >/dev/null 2>&1"
ck otp-wait-timeout "J2=\$($S --json ask otp x.test --ttl 60); I2=\$(echo \"\$J2\" | field \"['id']\"); ! $S ask wait \$I2 --timeout-s 1 >/dev/null 2>&1; $S ask cancel \$I2 >/dev/null"

# ---- live view with control
$S --session at nav http://127.0.0.1:$HPORT/btn >/dev/null
J=$(run --session at --json ask live --reason "solve the check"); ID=$(echo "$J" | field "['id']"); URL=$(echo "$J" | field "['url']")
ck live-page "curl -fsS '$URL' | grep -q 'solve the check'"
ck live-frame-jpeg "curl -fsS '$URL/frame' | head -c 2 | od -An -tx1 | grep -q 'ff d8'"
curl -fsS -H 'Content-Type: application/json' -d '{"t":"click","x":0.5,"y":0.2}' "$URL/input" >/dev/null; sleep 0.5
ck live-click "[ \"\$($S --session at title)\" = Clicked ]"
$S --session at eval "document.getElementById('i').focus()" >/dev/null
curl -fsS -d '{"t":"text","s":"hola"}' "$URL/input" >/dev/null; sleep 0.3
ck live-type "[ \"\$($S --session at title)\" = T:hola ]"
curl -fsS -d '{"t":"done"}' "$URL/input" >/dev/null
ck live-done "$S ask wait $ID --timeout-s 5 >/dev/null"

# ---- cancel ends the server
J=$($S --json ask otp y.test); ID=$(echo "$J" | field "['id']"); URL=$(echo "$J" | field "['url']")
$S ask cancel $ID >/dev/null; sleep 1.5
ck cancel-stops-server "! curl -s -m 2 '$URL' >/dev/null"

# ---- otp capture from a 2FA enrollment page
$S --session at nav http://127.0.0.1:$HPORT/enroll-uri >/dev/null
run --session at otp capture acme >/dev/null
want=$(python3 -c "import hmac,hashlib,struct,time,base64;k=base64.b32decode('JBSWY3DPEHPK3PXP');h=hmac.new(k,struct.pack('>Q',int(time.time())//30),hashlib.sha1).digest();o=h[-1]&15;print('%06d'%((struct.unpack('>I',h[o:o+4])[0]&0x7fffffff)%1000000))")
ck capture-otpauth "[ \"\$($S otp code acme)\" = $want ]"
$S --session at nav http://127.0.0.1:$HPORT/enroll-key >/dev/null
run --session at otp capture keyed >/dev/null
want=$(python3 -c "import hmac,hashlib,struct,time,base64;k=base64.b32decode('GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ');h=hmac.new(k,struct.pack('>Q',int(time.time())//30),hashlib.sha1).digest();o=h[-1]&15;print('%06d'%((struct.unpack('>I',h[o:o+4])[0]&0x7fffffff)%1000000))")
ck capture-setup-key "[ \"\$($S otp code keyed)\" = $want ]"
$S --session at nav http://127.0.0.1:$HPORT/plain >/dev/null
ck capture-none-fails "! $S --session at otp capture nada >/dev/null 2>&1"

ck mcp-ask "python3 tests/mcp_ask.py $S | tee $T/mcp.txt | grep -c True | grep -qx 5" "\$(cat $T/mcp.txt)"
want=$(python3 -c "import hmac,hashlib,struct,time,base64;k=base64.b32decode('KRSXG5CTMVRXEZLUKN2XAZLSKNSWG4TFOQ'+'='*((8-len('KRSXG5CTMVRXEZLUKN2XAZLSKNSWG4TFOQ')%8)%8));h=hmac.new(k,struct.pack('>Q',int(time.time())//30),hashlib.sha1).digest();o=h[-1]&15;print('%06d'%((struct.unpack('>I',h[o:o+4])[0]&0x7fffffff)%1000000))")
for pg in qr-png qr-xo qr-canvas qr-svg qr-svgrect; do
  $S --session at nav http://127.0.0.1:$HPORT/$pg >/dev/null; sleep 0.3
  src=$($S --session at --json otp capture q$pg 2>&1 | tee -a $OUT | python3 -c "import json,sys;print(json.load(sys.stdin).get('source',''))" 2>/dev/null)
  ck "qr-pixels-$pg" "[ \"$src\" = qr ] && [ \"\$($S otp code q$pg)\" = $want ]" "source=$src"
done
ck no-secret-in-output "! grep -q -e $SITEPW -e JBSWY3DPEHPK3PXP -e GEZDGNBV -e KRSXG5CT $OUT"
echo "== ask: $fail failed"; [ $fail = 0 ]
