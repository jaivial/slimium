#!/usr/bin/env bash
# End-to-end verification of all cu CLI + MCP operations unified natively into slimium.
set -euo pipefail
cd "$(dirname "$0")/.."
BIN=${SLIM_BIN:-$PWD/slimium}
PORT=${SLIM_QA_TEST_PORT:-9568}
HTTP_PORT=${SLIM_QA_HTTP_PORT:-8868}
TMP=$(mktemp -d /tmp/slim-qa-unify.XXXXXX)
SES=qa-unify-$$
export SLIM_STATE_DIR=$TMP/state
export XDG_DATA_HOME=$TMP/data
mkdir -p "$SLIM_STATE_DIR" "$XDG_DATA_HOME"

HTTP_PID=
cleanup() {
  "$BIN" --session "$SES" stop >/dev/null 2>&1 || true
  [ -n "$HTTP_PID" ] && kill "$HTTP_PID" 2>/dev/null || true
  rm -rf "$TMP"
}
trap cleanup EXIT
trap 'exit 130' INT TERM

python3 - "$HTTP_PORT" "$TMP" <<'PY' >/dev/null 2>&1 &
import http.server, socketserver, sys, os
port = int(sys.argv[1])
root = sys.argv[2]

HTML = """<!doctype html><html lang="en"><head>
<meta charset="utf-8"><title>Unified QA Fixture</title>
<meta name="description" content="Slimium unified QA test page description">
<link rel="canonical" href="http://127.0.0.1:%d/">
<script type="application/ld+json">{"@type":"WebPage","name":"QA"}</script>
</head><body>
<main aria-label="Primary"><header><h1>Unified QA Heading</h1></header>
<form id="f" data-component="LoginForm" data-source-file="src/LoginForm.tsx" data-source-line="42">
  <input id="email" name="email" data-testid="email-input" placeholder="Email">
  <input id="pw" type="password" value="super-secret-pw">
  <input id="up" type="file">
  <button id="go" type="button" data-testid="submit-btn" onclick="onGo()">Go</button>
</form>
<div id="shadow-host"></div>
<div id="out"></div>
<img src="/ok.png" alt="Logo"><img src="/noalt.png">
<a href="/next">Next</a>
<script>
const host = document.getElementById('shadow-host');
const sr = host.attachShadow({mode:'open'});
sr.innerHTML = '<button id="sbtn" data-testid="shadow-btn">Shadow Click</button>';
function onGo(){
  document.getElementById('out').textContent = 'Saved:' + document.getElementById('email').value;
  console.warn('qa-warn-token');
  console.error('qa-error-token');
  fetch('/api/ok').then(()=>{}).catch(()=>{});
  fetch('/api/fail').then(()=>{}).catch(()=>{});
}
</script></body></html>""" % port

class H(http.server.BaseHTTPRequestHandler):
    def log_message(self, *a): pass
    def do_GET(self):
        if self.path.startswith('/api/ok'):
            self.send_response(200); self.send_header('Content-Type','application/json'); self.end_headers()
            self.wfile.write(b'{"ok":true}')
        elif self.path.startswith('/api/fail'):
            self.send_response(500); self.send_header('Content-Type','application/json'); self.end_headers()
            self.wfile.write(b'{"err":"boom"}')
        elif self.path.startswith('/next'):
            self.send_response(200); self.send_header('Content-Type','text/html'); self.end_headers()
            self.wfile.write(b'<!doctype html><title>Next Page</title><h1>Next</h1><p>Arrived</p>')
        else:
            self.send_response(200); self.send_header('Content-Type','text/html'); self.end_headers()
            self.wfile.write(HTML.encode())

socketserver.TCPServer.allow_reuse_address = True
with socketserver.TCPServer(('127.0.0.1', port), H) as httpd:
    httpd.serve_forever()
PY
HTTP_PID=$!

for _ in $(seq 40); do curl -s -o /dev/null "http://127.0.0.1:$HTTP_PORT/" && break; sleep 0.1; done

python3 - "$BIN" "$SES" "$PORT" "$HTTP_PORT" "$TMP" <<'PY'
import base64, json, os, pathlib, select, subprocess, sys, time

BIN, SES, PORT, HPORT, TMP = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), pathlib.Path(sys.argv[5])
URL = f"http://127.0.0.1:{HPORT}/"
passed = 0

def check(cond, name):
    global passed
    if not cond:
        raise AssertionError(f"FAIL: {name}")
    passed += 1

def cli(*args):
    p = subprocess.run([BIN, "--session", SES, "--json", *args], capture_output=True, text=True)
    if p.returncode != 0:
        raise AssertionError(f"CLI {args} rc={p.returncode} out={p.stdout!r} err={p.stderr!r}")
    return json.loads(p.stdout)

# 1. Start + navigate alias + diagnostics + targets
st = cli("start", "--port", str(PORT), "--user-data-dir", str(TMP / "udd"), "--no-gov")
check(st["ok"] and st["keeper"] > 0, "start with unified keeper")
diag = cli("diagnostics")
check(diag["ok"] and diag["port"] == PORT and diag["iso_kb"] > 0, "diagnostics")
nav = cli("navigate", URL, "--snapshot")
check(nav["ok"] and nav["title"] == "Unified QA Fixture" and "snapshot" in nav, "navigate --snapshot")
tgts = cli("targets")
check(tgts["ok"] and tgts["count"] >= 1, "targets")

# 2. Snapshot + bare eN ref + rich inspect (testid, landmarks, component, source, shadow >>>)
snap = cli("snapshot", "--interactive")
email_ref = next(e["ref"] for e in snap["elements"] if e.get("name") == "Email")
bare_ref = email_ref.lstrip("@")
btn_ref = next(e["ref"] for e in snap["elements"] if e.get("name") == "Go").lstrip("@")
insp = cli("inspect", bare_ref)
check(insp["testid"] == "email-input" and insp["component"] == "LoginForm" and "LoginForm.tsx:42" in insp["source"], "rich inspect component/source/testid")
check("main" in insp["landmarks"], "inspect landmarks")
sinsp = cli("inspect", "--selector", "#shadow-host >>> #sbtn")
check(sinsp["testid"] == "shadow-btn" and ">>>" in sinsp["selector"], "inspect shadow DOM >>>")

# 3. cu-format act ({"do":...}) + bare ref + wait --text + console + net
act_steps = json.dumps([
    {"do": "type", "ref": bare_ref, "text": "ada@example.test"},
    {"do": "click", "ref": btn_ref},
    {"do": "wait", "text": "Saved:ada@example.test", "timeout": 5},
])
ar = cli("act", act_steps)
check(ar["ok"] and ar["failures"] == 0 and ar["actions"] == 3, "cu-format act batch")
wr = cli("wait", "--text", "Saved:ada@example.test", "--timeout-s", "3")
check(wr["ok"], "wait --text")
time.sleep(0.2)

con = cli("console", "--level", "warn+", "--grep", "qa-")
check(con["ok"] and con["count"] >= 2, f"console --level warn+ got {con}")
net_all = cli("net", "--grep", "/api/")
check(net_all["ok"] and net_all["count"] >= 2, f"net --grep got {net_all}")
net_fail = cli("net", "--failed")
check(net_fail["ok"] and any(r["status"] == 500 for r in net_fail["requests"]), f"net --failed got {net_fail}")

# 4. QA mark / marks / marks --md / shot --marks --annotate --ref --padding
mk = cli("mark", btn_ref, "Button overlaps footer", "--severity", "blocker")
check(mk["ok"] and mk["id"] == 1 and mk["severity"] == "blocker", "mark by bare ref")
mks = cli("marks")
check(mks["ok"] and mks["count"] == 1, "marks json")
mks_md = cli("marks", "--md")
check("#1 [blocker] Button overlaps footer" in mks_md["markdown"] and "LoginForm.tsx:42" in mks_md["markdown"], "marks --md")

shot_m = TMP / "marks.png"
sh = cli("screenshot", str(shot_m), "--marks", "--annotate", "all")
check(sh["ok"] and shot_m.is_file() and sh["bytes"] > 500, "screenshot --marks --annotate")
shot_c = TMP / "clip.png"
sh2 = cli("shot", str(shot_c), "--ref", btn_ref, "--padding", "8", "--width", "800", "--height", "600", "--scale", "2")
check(sh2["ok"] and shot_c.is_file() and sh2["bytes"] > 100, "shot --ref --padding --width --scale")
cli("marks", "clear")
check(cli("marks")["count"] == 0, "marks clear")

# 5. upload auto-file-input + --selector
upf = TMP / "hello.txt"
upf.write_text("hello")
up = cli("upload", str(upf))
check(up["ok"] and up["files"] == 1, "upload auto input[type=file]")

# 6. inject + grant + downloads
inj = cli("inject", "add", "tag", "--match", f"http://127.0.0.1:{HPORT}/*", "--js", "window.__inj_ok='yes';'ok'")
check(inj["ok"], "inject add")
check(cli("inject", "list")["count"] == 1, "inject list")
irun = cli("inject", "run", "tag")
check(irun["ok"] and irun["matched"] >= 1, "inject run")
check(cli("eval", "window.__inj_ok")["value"] == "yes", "inject executed")
cli("inject", "rm", "tag")
gr = cli("grant", "add", "clip", "--origin", f"http://127.0.0.1:{HPORT}", "--permission", "clipboardReadWrite")
check(gr["ok"], "grant add")
check(cli("grant", "list")["count"] == 1, "grant list")
cli("grant", "rm", "clip")
dl = cli("downloads")
check(dl["ok"], "downloads")

# 7. named contexts + session save/load + virtual tab suspend & zero-race wake + tabs --stats/--gc
ctx_nav = subprocess.run([BIN, "--session", SES, "--json", "--context", "buyer", "navigate", URL + "next"], capture_output=True, text=True, check=True)
check(json.loads(ctx_nav.stdout)["title"] == "Next Page", "--context named isolation")
cli("cookie-set", "sid", "v42", "--url", URL)
check(cli("session", "save", "snap1")["ok"], "session save")
cli("cookies-clear")
check(cli("session", "load", "snap1")["ok"], "session load")
check(any(c["name"] == "sid" and c["value"] == "v42" for c in cli("cookies")["cookies"]), "session cookies restored")
cli("session", "rm", "snap1")
cli("close-context", "buyer")

t2 = cli("open", URL + "next")
t2_id = t2["id"]
su = cli("suspend", t2_id)
check(su["ok"] and su["suspended"] is True, "virtual suspend tab")
tbs = cli("tabs")
check(any(t["id"] == t2_id and t.get("suspended") for t in tbs["tabs"]), "suspended tab listed in tabs")
# Zero-race auto-wake when targeting suspended tab!
woken_title = subprocess.run([BIN, "--session", SES, "--json", "--tab", t2_id, "title"], capture_output=True, text=True, check=True)
check(json.loads(woken_title.stdout)["value"] == "Next Page", "zero-race auto-wake on --tab access")
stats = cli("tabs", "--stats")
check(stats["ok"] and stats["open"] >= 2, "tabs --stats")

# 8. handoff + seo audit + login
ho = cli("handoff")
check(ho["ok"] and ho["needed"] is False, "handoff clear")
seo = cli("seo", "audit", URL, "--keywords", "Unified,Heading", "--md")
check(seo["ok"] and seo["audit"]["h1_count"] == 1 and seo["audit"]["images_missing_alt"] == 1, "seo audit")
check(cli("login")["ok"], "login helper")

# 9. Unified MCP server: test ALL new cu MCP tools + inline screenshot image block!
proc = subprocess.Popen([BIN, "--session", SES, "mcp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
mid = 0
def mcall(tool, arguments=None):
    global mid
    mid += 1
    req = {"jsonrpc": "2.0", "id": mid, "method": "tools/call", "params": {"name": tool, "arguments": arguments or {}}}
    proc.stdin.write(json.dumps(req).encode() + b"\n"); proc.stdin.flush()
    ready, _, _ = select.select([proc.stdout], [], [], 20)
    assert ready, f"MCP timeout on {tool}"
    resp = json.loads(proc.stdout.readline().decode())
    assert "error" not in resp, f"MCP protocol error on {tool}: {resp}"
    res = resp["result"]
    assert not res.get("isError"), f"MCP tool error on {tool}: {res}"
    return json.loads(res["content"][0]["text"]), res

try:
    p, _ = mcall("status")
    check(p["alive"] is True, "MCP status")
    p, _ = mcall("diagnostics")
    check(p["port"] == PORT, "MCP diagnostics")
    p, _ = mcall("navigate", {"url": URL, "snapshot": True})
    check(p["title"] == "Unified QA Fixture" and "snapshot" in p, "MCP navigate with snapshot")
    p, _ = mcall("inspect", {"selector": "#email"})
    check(p["testid"] == "email-input", "MCP inspect")
    p, _ = mcall("mark", {"selector": "#go", "note": "MCP QA mark", "severity": "minor"})
    check(p["id"] == 1, "MCP mark")
    p, _ = mcall("marks", {"format": "md"})
    check("MCP QA mark" in p["markdown"], "MCP marks md")
    p, _ = mcall("act", {"actions": [{"do": "fill", "selector": "#email", "text": "mcp@test"}, {"do": "click", "selector": "#go"}, {"do": "wait", "text": "Saved:mcp@test"}, {"do": "wait", "ms": 150}]})
    check(p["failures"] == 0, "MCP act cu-format")
    p, _ = mcall("console", {"level": "warn+"})
    check(p["count"] >= 2, "MCP console")
    p, _ = mcall("net", {"failed": True})
    check(p["count"] >= 1, "MCP net --failed")
    p, full_res = mcall("screenshot", {"marks": True})  # omitted path -> inline image block!
    check(len(full_res["content"]) == 2 and full_res["content"][1]["type"] == "image" and full_res["content"][1]["mimeType"] == "image/png", "MCP inline screenshot image content block")
    raw_png = base64.b64decode(full_res["content"][1]["data"])
    check(raw_png[:8] == b"\x89PNG\r\n\x1a\n", "MCP inline PNG magic valid")
    p, _ = mcall("seo_audit", {"keywords": "Unified"})
    check(p["audit"]["h1_count"] == 1, "MCP seo_audit")
    p, _ = mcall("handoff")
    check(p["needed"] is False, "MCP handoff")
    p, _ = mcall("targets")
    check(p["count"] >= 1, "MCP targets")
    p, _ = mcall("tabs", {"stats": True})
    check(p["open"] >= 1, "MCP tabs stats")
    p, _ = mcall("login_url")
    check(p["ok"] is True, "MCP login_url")
finally:
    proc.stdin.close()
    proc.wait(timeout=10)

print(f"== qa_unify: {passed} passed, 0 failed")
PY
