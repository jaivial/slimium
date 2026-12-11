#!/usr/bin/env python3
"""Copy cu's vault (SQLite + AES-256-GCM, ~/.cu) into slimium's vault, and its TOTP seeds
into `slimium otp`. Read-only on the cu side. Nothing secret is printed.

  slimium vault unlock
  python3 tools/cu-vault-import.py [--cu-dir ~/.cu/daemon] [--dry-run]

Needs python3 with the `cryptography` package (only this helper; slimium itself stays libc-only).
"""
import argparse, json, os, sqlite3, subprocess, sys

USER = ("username", "user", "email", "login", "login_username")
PASS = ("password", "pass", "pwd")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--cu-dir", default=os.path.expanduser("~/.cu/daemon"), help="dir with vault.db; key is ../vault.key")
    ap.add_argument("--slimium", default="slimium")
    ap.add_argument("--dry-run", action="store_true", help="only count what would be imported")
    a = ap.parse_args()
    try:
        from cryptography.hazmat.primitives.ciphers.aead import AESGCM
    except ImportError:
        sys.exit("needs: pip install cryptography")
    db = os.path.join(a.cu_dir, "vault.db")
    keyf = os.path.join(os.path.dirname(a.cu_dir.rstrip("/")), "vault.key")
    if not os.path.exists(keyf):
        keyf = os.path.join(a.cu_dir, "vault.key")
    aes = AESGCM(bytes.fromhex(open(keyf).read().strip()))
    unseal = lambda b: aes.decrypt(bytes(b[:12]), bytes(b[12:]), None).decode()
    con = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
    creds, seeds, sessions, skipped = [], [], {}, 0
    for cid, domain, label, fields in con.execute("SELECT id, domain, label, fields FROM credentials"):
        try:
            fl = json.loads(unseal(fields))
        except Exception:
            skipped += 1; continue
        by = {str(f.get("name", "")).lower(): f.get("value", "") for f in fl}
        user = next((by[k] for k in USER if by.get(k)), None)
        pw = next((by[k] for k in PASS if by.get(k)), None)
        if user is not None and pw is not None:
            creds.append({"domain": domain, "username": user, "password": pw})
        else:
            skipped += 1
        if by.get("totp"):
            seeds.append((f"{domain}-{label or cid}".replace(" ", "_")[:60], by["totp"]))
    for domain, ck, ls in con.execute("SELECT domain, cookies, local_storage FROM sessions"):
        try:
            cookies = json.loads(unseal(ck))
            storage = json.loads(unseal(ls)) if ls else {}
        except Exception:
            skipped += 1; continue
        sessions[domain] = {"cookies": cookies if isinstance(cookies, list) else [],
                            "localStorage": storage if isinstance(storage, dict) else {}, "origin": f"https://{domain}"}
    print(f"cu vault: {len(creds)} credentials, {len(sessions)} sessions, {len(seeds)} TOTP seeds, {skipped} skipped")
    if a.dry_run:
        return
    doc = json.dumps({"credentials": creds, "sessions": sessions})
    r = subprocess.run([a.slimium, "vault", "import"], input=doc.encode(), capture_output=True)
    sys.stdout.write(r.stdout.decode()); sys.stderr.write(r.stderr.decode())
    if r.returncode:
        sys.exit(r.returncode)
    for name, seed in seeds:
        r = subprocess.run([a.slimium, "otp", "add", name, "-"], input=(seed + "\n").encode(), capture_output=True)
        print(f"otp {name}: {'ok' if r.returncode == 0 else r.stderr.decode().strip()}")


if __name__ == "__main__":
    main()
