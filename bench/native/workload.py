#!/usr/bin/env python3
"""Same CDP workload against any engine, with PSS sampling of the engine's whole process tree.

  python3 bench/native/workload.py --engine obscura|native --port 9651 [--runs 3] [--url URL] [--site fixture|whatsapp] [--wasm]

Starts the engine itself (fresh, no profile), drives ONE CDP connection (browser endpoint,
Target.createTarget + flatten attach), samples PSS (/proc/PID/smaps_rollup, every process in
the tree) every 100 ms, and prints one JSON line per run plus a median summary:
  idle      PSS after start, before any page (MB)
  loaded    steady PSS --settle s (default 3) after the page is ready (median of the last 1 s of samples)
  peak      max PSS during load + scripted interaction
  after     steady PSS 2 s after the interaction
  wasm_after  (--wasm, whatsapp) steady PSS 2 s after the page ran its own wasm modules (ML-KEM + url-spoof)
Stdlib only. Env: OBSCURA (binary), SLIM_NATIVE (binary).
"""
import argparse, base64, json, os, socket, statistics, struct, subprocess, sys, threading, time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))


class WS:
    def __init__(self, url, timeout=30):
        assert url.startswith("ws://")
        hp, path = url[5:].split("/", 1)
        host, port = hp.split(":")
        self.s = socket.create_connection((host, int(port)), timeout=timeout)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall((f"GET /{path} HTTP/1.1\r\nHost: {hp}\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        f"Sec-WebSocket-Key: {key}\r\nSec-WebSocket-Version: 13\r\n\r\n").encode())
        buf = b""
        while b"\r\n\r\n" not in buf:
            buf += self.s.recv(4096)
        head, self.buf = buf.split(b"\r\n\r\n", 1)
        assert b" 101 " in head.split(b"\r\n")[0], head
        self.id = 0
        self.events = []

    def _read(self, n):
        while len(self.buf) < n:
            d = self.s.recv(1 << 16)
            if not d:
                raise EOFError
            self.buf += d
        r, self.buf = self.buf[:n], self.buf[n:]
        return r

    def recv(self):
        data = b""
        while True:
            b0, b1 = self._read(2)
            n = b1 & 127
            if n == 126:
                n = struct.unpack(">H", self._read(2))[0]
            elif n == 127:
                n = struct.unpack(">Q", self._read(8))[0]
            data += self._read(n)
            if b0 & 0x80:
                return json.loads(data)

    def send(self, obj):
        p = json.dumps(obj).encode()
        h = bytes([0x81])
        n = len(p)
        h += bytes([0x80 | n]) if n < 126 else (bytes([0xFE]) + struct.pack(">H", n) if n < 65536 else bytes([0xFF]) + struct.pack(">Q", n))
        m = os.urandom(4)
        self.s.sendall(h + m + bytes(c ^ m[i % 4] for i, c in enumerate(p)))

    def call(self, method, params=None, sid=None, timeout=30):
        self.id += 1
        msg = {"id": self.id, "method": method, "params": params or {}}
        if sid:
            msg["sessionId"] = sid
        self.send(msg)
        self.s.settimeout(timeout)
        while True:
            r = self.recv()
            if r.get("id") == self.id:
                if "error" in r:
                    raise RuntimeError(f"{method}: {r['error']}")
                return r.get("result", {})
            self.events.append(r)


def tree_pss(root):
    pids, todo = set(), [root]
    while todo:
        p = todo.pop()
        if p in pids:
            continue
        pids.add(p)
        try:
            for t in os.listdir(f"/proc/{p}/task"):
                with open(f"/proc/{p}/task/{t}/children") as f:
                    todo += [int(x) for x in f.read().split()]
        except OSError:
            pass
    tot = 0
    for p in pids:
        try:
            with open(f"/proc/{p}/smaps_rollup") as f:
                for line in f:
                    if line.startswith("Pss:"):
                        tot += int(line.split()[1])
        except OSError:
            pass
    return tot / 1024.0, len(pids)


def start(engine, port):
    if engine == "obscura":
        exe = os.environ.get("OBSCURA", os.path.expanduser("~/.cache/obscura-v029/obscura"))
        av = [exe, "--allow-private-network", "serve", "-p", str(port)]
    else:
        exe = os.environ.get("SLIM_NATIVE", os.path.join(ROOT, "build", "slimium-native"))
        av = [exe, f"--remote-debugging-port={port}"]
    p = subprocess.Popen(av, stdout=subprocess.DEVNULL, stderr=open(f"/tmp/ne-{engine}-{port}.log", "w"), start_new_session=True)
    for _ in range(200):
        try:
            s = socket.create_connection(("127.0.0.1", port), timeout=0.2)
            s.sendall(f"GET /json/version HTTP/1.1\r\nHost: 127.0.0.1:{port}\r\nConnection: close\r\n\r\n".encode())
            d = b""
            while True:
                c = s.recv(65536)
                if not c:
                    break
                d += c
                if b"\r\n\r\n" in d:
                    h, body = d.split(b"\r\n\r\n", 1)
                    cl = [l for l in h.split(b"\r\n") if l.lower().startswith(b"content-length:")]
                    if cl and len(body) >= int(cl[0].split(b":")[1]):
                        break
            s.close()
            ws = json.loads(d.split(b"\r\n\r\n", 1)[1])["webSocketDebuggerUrl"]
            return p, ws
        except (OSError, ValueError, IndexError, KeyError):
            time.sleep(0.05)
    p.kill()
    raise RuntimeError("engine did not come up")


def ev(ws, sid, expr, timeout=30):
    r = ws.call("Runtime.evaluate", {"expression": expr, "returnByValue": True, "awaitPromise": True}, sid, timeout)
    if "exceptionDetails" in r:
        raise RuntimeError(f"eval {expr[:60]}: {r['exceptionDetails'].get('exception', {}).get('description') or r['exceptionDetails'].get('text')}")
    return r["result"].get("value")


def center(ws, sid, sel):
    return ev(ws, sid, "(function(){var e=document.querySelector(%s);if(!e)return null;e.scrollIntoView({block:'center'});"
                       "var r=e.getBoundingClientRect();return [r.left+r.width/2,r.top+r.height/2]})()" % json.dumps(sel))


def click(ws, sid, sel):
    xy = center(ws, sid, sel)
    if not xy:
        raise RuntimeError("no element " + sel)
    for t in ("mouseMoved", "mousePressed", "mouseReleased"):
        ws.call("Input.dispatchMouseEvent", {"type": t, "x": xy[0], "y": xy[1], "button": "left" if t != "mouseMoved" else "none", "clickCount": 1}, sid)


def wait_for(ws, sid, expr, ms):
    dl = time.time() + ms / 1000
    while time.time() < dl:
        try:
            v = ev(ws, sid, expr)
            if v:
                return v
        except RuntimeError:
            pass
        time.sleep(0.1)
    return None


def workload_fixture(ws, sid, url, log):
    ws.call("Page.navigate", {"url": url}, sid, 60)
    ok = wait_for(ws, sid, "document.getElementById('c-ws')&&document.getElementById('c-ws').textContent.indexOf('ws-')==0&&document.getElementById('c-dyn').textContent=='dyn-ok'&&document.getElementById('c-timer').textContent=='timer-ok'", 15000)
    log["checks"] = ev(ws, sid, "[...document.querySelectorAll('#checks span')].map(e=>e.textContent).join(' ')")
    log["ok_load"] = bool(ok)
    return lambda: interact_fixture(ws, sid, log)


def interact_fixture(ws, sid, log):
    ev(ws, sid, "document.getElementById('user').focus()")
    ws.call("Input.insertText", {"text": "bob"}, sid)
    click(ws, sid, "#counter")
    click(ws, sid, "#counter")
    click(ws, sid, "#show")
    click(ws, sid, "#agree")
    click(ws, sid, "#go")
    log["submitted"] = wait_for(ws, sid, "document.getElementById('out').textContent", 5000)
    log["counter"] = ev(ws, sid, "document.getElementById('counter').textContent")
    log["panel"] = ev(ws, sid, "getComputedStyle(document.getElementById('panel')).display")
    log["cookies"] = sorted(c["name"] for c in ws.call("Storage.getCookies", {})["cookies"])


def workload_whatsapp(ws, sid, url, log):
    ws.call("Page.navigate", {"url": url}, sid, 60)
    q = ("(function(){var b=[...document.querySelectorAll('button,[role=button],a,span,div')].reverse().find(function(e){"
         "return /^(log in with phone number|link with phone number instead\\.?)$/i.test((e.textContent||'').trim())});"
         "if(b){var c=b.closest('button,[role=button],a');if(c)b=c}return b?b.textContent.trim():''})()")
    log["qr_page"] = wait_for(ws, sid, q, 30000)
    log["title"] = ev(ws, sid, "document.title")
    log["body_len"] = ev(ws, sid, "document.body?document.body.innerText.length:0")
    return lambda: interact_whatsapp(ws, sid, log, q)


def interact_whatsapp(ws, sid, log, q):
    if not log.get("qr_page"):
        return
    ev(ws, sid, q.replace("return b?b.textContent.trim():''", "if(b)b.setAttribute('data-ne-target','1');return !!b"))
    click(ws, sid, "[data-ne-target]")
    log["phone_form"] = bool(wait_for(ws, sid, "!!document.querySelector('input[type=tel],input[aria-label*=phone i],input[aria-label*=tel],[data-testid*=phone] input')", 20000))


WA_WASM = ("(async()=>{const K=require('WAKemModule');const kp=await K.generateKeyPairFromSeed(new Uint8Array(64).map((_,i)=>i));"
           "const e=await K.encapsulate(kp.publicKey);const ss=await K.decapsulate(e.ciphertext,kp.secretKey);"
           "let sp='n/a (not in this page\\'s resource map)';try{"   # url-spoof module (WAGetUrlSpoofChecksWasm), served on web.whatsapp.com/
           "const bx=require('bx'),m=await WebAssembly.compileStreaming(fetch(bx.getURL(bx('111117'))));"
           "const x=new WebAssembly.Instance(m).exports,en=new TextEncoder();"
           "const p=['g\\u043e\\u043egle.com','ES','en'].map(t=>{const b=en.encode(t+'\\0'),r=x.url_spoof_check_alloc(b.length);new Uint8Array(x.memory.buffer,r,b.length).set(b);return r});"
           "sp=String(x.url_spoof_check_hostname(p[0],p[1],p[2])!==0)}catch(err){}"
           "return 'kem '+ss.every((b,i)=>b===e.sharedSecret[i])+', spoof '+sp})()")


def run(args, i):
    port = args.port + i % 3
    proc, wsurl = start(args.engine, port)
    samples, stop = [], threading.Event()
    marks = {}

    def sampler():
        while not stop.is_set():
            samples.append((time.time(), *tree_pss(proc.pid)))
            stop.wait(0.1)

    th = threading.Thread(target=sampler, daemon=True)
    log = {"engine": args.engine, "run": i}
    try:
        time.sleep(1.0)
        log["idle"] = round(tree_pss(proc.pid)[0], 1)
        th.start()
        ws = WS(wsurl)
        tid = ws.call("Target.createTarget", {"url": "about:blank"})["targetId"]
        sid = ws.call("Target.attachToTarget", {"targetId": tid, "flatten": True})["sessionId"]
        ws.call("Page.enable", {}, sid)
        ws.call("Runtime.enable", {}, sid)
        t0 = time.time()
        fn = (workload_whatsapp if args.site == "whatsapp" else workload_fixture)(ws, sid, args.url, log)
        log["load_s"] = round(time.time() - t0, 2)
        if args.site == "whatsapp":   # same wall-clock point for every engine: navigation + settle
            time.sleep(max(1.0, t0 + args.settle - time.time()))
        else:
            time.sleep(args.settle)
        tl = time.time()
        log["loaded"] = round(statistics.median([s[1] for s in samples if s[0] > tl - 1.0]), 1)
        try:
            fn()
        except Exception as e:  # noqa: BLE001 - report, keep measuring
            log["interact_error"] = str(e)[:200]
        time.sleep(2)
        ta = time.time()
        log["after"] = round(statistics.median([s[1] for s in samples if s[0] > ta - 1.0]), 1)
        if args.wasm and args.site == "whatsapp":   # the page's own wasm users: ML-KEM (liboqs) + url-spoof checks
            try:
                log["wasm"] = ev(ws, sid, WA_WASM, 120)
            except Exception as e:  # noqa: BLE001
                log["wasm"] = "error: " + str(e)[:200]
            time.sleep(2)
            tw = time.time()
            log["wasm_after"] = round(statistics.median([s[1] for s in samples if s[0] > tw - 1.0]), 1)
        log["peak"] = round(max(s[1] for s in samples), 1)
        log["procs"] = max(s[2] for s in samples)
    except Exception as e:  # noqa: BLE001
        log["error"] = str(e)[:300]
    finally:
        stop.set()
        try:
            os.killpg(proc.pid, 15)
        except OSError:
            pass
        try:
            proc.wait(5)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, 9)
            proc.wait()
    return log


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True, choices=["obscura", "native"])
    ap.add_argument("--port", type=int, default=9651)
    ap.add_argument("--runs", type=int, default=3)
    ap.add_argument("--site", default="fixture", choices=["fixture", "whatsapp"])
    ap.add_argument("--url", default=None)
    ap.add_argument("--settle", type=float, default=3.0, help="seconds after the page is ready before the steady sample")
    ap.add_argument("--wasm", action="store_true", help="whatsapp: afterwards run the page's own WebAssembly users and sample again")
    a = ap.parse_args()
    if not a.url:
        a.url = "https://web.whatsapp.com/login/" if a.site == "whatsapp" else "http://127.0.0.1:8680/index.html"
    logs = []
    for i in range(a.runs):
        lg = run(a, i)
        print(json.dumps(lg), flush=True)
        logs.append(lg)
    summ = {"engine": a.engine, "site": a.site, "runs": a.runs, "settle_s": a.settle}
    for k in ("ok_load", "phone_form", "submitted"):
        v = [l.get(k) for l in logs]
        if any(x is not None for x in v):
            summ[k] = v
    for k in ("idle", "loaded", "peak", "after", "wasm_after"):
        v = [l[k] for l in logs if k in l]
        if v:
            summ[k + "_median_mb"] = round(statistics.median(v), 1)
    print(json.dumps({"summary": summ}), flush=True)


if __name__ == "__main__":
    main()
