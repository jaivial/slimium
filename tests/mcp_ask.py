import json, subprocess, os, sys, threading, time, urllib.request, tempfile
S = sys.argv[1]; T = tempfile.mkdtemp(prefix='mcpask.')
env = dict(os.environ, SLIM_STATE_DIR=T+'/st', SLIM_VAULT_FILE=T+'/v.slv', SLIM_VAULT_KEYCACHE=T+'/st/vault.key')
os.makedirs(T+'/st', mode=0o700)
p = subprocess.Popen([S, '--session', 'mq', 'mcp'], stdin=subprocess.PIPE, stdout=subprocess.PIPE, env=env, text=True)
n = 0
def call(method, params=None):
    global n; n += 1
    p.stdin.write(json.dumps({"jsonrpc":"2.0","id":n,"method":method,"params":params or {}})+"\n"); p.stdin.flush()
    while True:
        m = json.loads(p.stdout.readline())
        if m.get("id") == n: return m
def tool(name, args):
    r = call("tools/call", {"name": name, "arguments": args})["result"]
    return r.get("isError", False), r["content"][0]["text"]
call("initialize", {"protocolVersion":"2024-11-05","capabilities":{},"clientInfo":{"name":"t","version":"1"}})
names = [t["name"] for t in call("tools/list")["result"]["tools"]]
new = ["serp","vault_status","vault_fill","vault_session","ask_human","ask_wait","otp_capture"]
print("new tools present:", all(x in names for x in new))
print("vault_status ok:", json.loads(tool("vault_status", {})[1])["exists"] is False)
e, txt = tool("ask_human", {"kind":"otp","domain":"example.test","reason":"mcp test"})
d = json.loads(txt); url, iid = d["url"], d["id"]; 
print("ask_human url ok:", url.startswith("http://127.0.0.1:"))
threading.Thread(target=lambda: (time.sleep(1.5), urllib.request.urlopen(url, data=b"code=777111"))).start()
t0 = time.time(); e, txt = tool("ask_wait", {"id": iid, "timeout_s": 15})
w = json.loads(txt); print("ask_wait ok:", (not e) and w["code"] == "777111" and time.time()-t0 >= 1.0)
bad = call("tools/call", {"name":"ask_human","arguments":{"kind":"nope"}})
print("bad kind rejected:", "error" in bad or bad.get("result",{}).get("isError"))
p.stdin.close(); p.wait(timeout=10)
subprocess.run(["rm","-rf",T])
