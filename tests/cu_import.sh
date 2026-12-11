#!/usr/bin/env bash
# tools/cu-vault-import.py against a synthetic vault in cu's exact format (SQLite + AES-256-GCM).
set -u
cd "$(dirname "$0")/.." || exit 2
S=${SLIM_BIN:-$PWD/slimium}
python3 -c 'import cryptography' 2>/dev/null || { echo "skip: python cryptography missing"; exit 0; }
T=$(mktemp -d /tmp/cuimp.XXXXXX); trap 'rm -rf $T' EXIT
export SLIM_STATE_DIR=$T/st SLIM_VAULT_FILE=$T/v.slv SLIM_VAULT_KEYCACHE=$T/st/vault.key SLIM_OTP_STORE=$T/otp.json
mkdir -p $T/st $T/cu/daemon && chmod 700 $T/st
fail=0; ck(){ if eval "$2"; then echo "ok   $1"; else echo "FAIL $1"; fail=$((fail+1)); fi; }
python3 - $T/cu <<'PY'
import os, sys, json, sqlite3
from cryptography.hazmat.primitives.ciphers.aead import AESGCM
d = sys.argv[1]; key = os.urandom(32); open(d + '/vault.key', 'w').write(key.hex())
seal = lambda s: (lambda n: n + AESGCM(key).encrypt(n, s.encode(), None))(os.urandom(12))
c = sqlite3.connect(d + '/daemon/vault.db')
c.executescript("CREATE TABLE credentials(id INTEGER PRIMARY KEY, domain TEXT, label TEXT, kind TEXT, fields BLOB, notes TEXT, created_at INT, updated_at INT);"
                "CREATE TABLE sessions(domain TEXT, profile TEXT, cookies BLOB, local_storage BLOB, tokens TEXT, expires_at INT, updated_at INT);")
f1 = json.dumps([{"name":"user","value":"jaime","secret":False},{"name":"Password","value":"hunter2-cu","secret":True},{"name":"totp","value":"JBSWY3DPEHPK3PXP","secret":True}])
f2 = json.dumps([{"name":"email","value":"x@y.z","secret":False},{"name":"pass","value":"pw2","secret":True}])
f3 = json.dumps([{"name":"api_token","value":"t","secret":True}])
c.execute("INSERT INTO credentials VALUES(1,'example.com','main','login',?, '',0,0)", (seal(f1),))
c.execute("INSERT INTO credentials VALUES(2,'shop.test','x','login',?, '',0,0)", (seal(f2),))
c.execute("INSERT INTO credentials VALUES(3,'api.test','x','token',?, '',0,0)", (seal(f3),))
ck = json.dumps([{"name":"sid","value":"abc","domain":".example.com","path":"/"}])
c.execute("INSERT INTO sessions VALUES('example.com','default',?,?,NULL,NULL,0)", (seal(ck), seal(json.dumps({"k":"v"}))))
c.commit()
PY
printf 'master-pass-1\n' | $S vault init --password-stdin --iterations 20000 >/dev/null
printf 'master-pass-1\n' | $S vault unlock --password-stdin >/dev/null
out=$(python3 tools/cu-vault-import.py --cu-dir $T/cu/daemon --slimium $S 2>&1)
echo "$out" | sed 's/^/  | /'
ck counts 'echo "$out" | grep -q "2 credentials, 1 sessions, 1 TOTP seeds, 1 skipped"'
ck creds-listed '[ "$($S --json vault cred list | python3 -c "import json,sys;print(sorted(c[\"username\"] for c in json.load(sys.stdin)[\"credentials\"]))")" = "['"'"'jaime'"'"', '"'"'x@y.z'"'"']" ]'
ck session-listed '$S vault session list | grep -q "example.com.*1 cookies"'
want=$(python3 -c "import hmac,hashlib,struct,time,base64;k=base64.b32decode('JBSWY3DPEHPK3PXP');h=hmac.new(k,struct.pack('>Q',int(time.time())//30),hashlib.sha1).digest();o=h[-1]&15;print('%06d'%((struct.unpack('>I',h[o:o+4])[0]&0x7fffffff)%1000000))")
ck totp-imported '[ "$($S otp code example.com-main)" = "$want" ]'
ck no-secret-printed '! echo "$out" | grep -q -e hunter2 -e JBSWY'
echo "== cu import: $fail failed"; [ $fail = 0 ]
