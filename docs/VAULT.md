# Vault, hand-offs to a person, and the rest of cu's surface

Everything here is plain C11 + libc (no third-party code). The crypto lives in `src/crypto.c` (SHA-256, HMAC,
PBKDF2-SHA256, ChaCha20-Poly1305 per RFC 8439) and checks itself with the RFC vectors (`slimium vault selftest`).

## Vault (`slimium vault …`)

| command | what it does |
|---|---|
| `init [--password-stdin] [--iterations N]` | create `~/.local/share/slimium/vault.slv` (0600). Master password -> PBKDF2-SHA256 (600k) -> ChaCha20-Poly1305, fresh nonce on every write |
| `unlock [--ttl S]` / `lock` / `status` / `passwd` | the derived key is cached on tmpfs (`$XDG_RUNTIME_DIR/slimium/vault.key`, 0600) until the TTL; agents use the vault without seeing the master password |
| `cred add DOMAIN --user U [--password-stdin]` / `list` / `rm ID` | site credentials; passwords are never printed |
| `fill [DOMAIN] [--user U] [--submit]` | finds the login form (shadow DOM too) and types into it via CDP `Input.insertText` |
| `basic-auth [URL] [--user U]` | HTTP basic auth: one navigation with the credential in the URL userinfo; Chrome's auth cache covers later requests |
| `session save [DOMAIN]` / `load DOMAIN` / `list` / `rm` | cookies of the domain + localStorage of the origin, encrypted |
| `import < JSON` | bulk import (used by the cu migration) |

Env: `SLIM_VAULT_FILE`, `SLIM_VAULT_KEYCACHE`, `SLIM_VAULT_PASSWORD` (non-interactive unlock). The derived key is cached in the state dir, which is tmpfs unless `SLIM_STATE_DIR` points elsewhere.

### Moving from cu

```sh
slimium vault init && slimium vault unlock
python3 tools/cu-vault-import.py --dry-run     # counts only
python3 tools/cu-vault-import.py               # credentials + sessions -> vault, totp fields -> slimium otp
```
Reads `~/.cu/daemon/vault.db` read-only with `~/.cu/vault.key`. Needs python `cryptography` (the helper only).

## Hand a step to a person (`slimium ask …`)

`ask login DOMAIN` / `ask otp DOMAIN` / `ask live` start a small background server for that one request and
print a link (`http://127.0.0.1:PORT/a/<128-bit token>`). `--bind 0.0.0.0` (or `SLIM_ASK_BIND`) to open it
from a phone on the LAN/tailnet, `SLIM_ASK_PUBLIC_URL` when a proxy fronts it. Then:

```sh
slimium ask wait ID [--timeout-s 300] [--fill SEL] [--submit]
```
- **login**: the form stores the credential straight into the vault (must be unlocked); `--fill auto --submit` signs in.
- **otp**: the code is handed over once (tmpfs, 0600, wiped on collection); `--fill '#code'` types it without returning it.
- **live**: a JPEG view of the tab; taps/drags/wheel/typed text/Enter/Tab/Esc are relayed like a person's input; *Done* returns the tab.

The server answers only its token (20 wrong tokens end it), sends `no-store`, `no-referrer`, a strict CSP and
`frame-ancestors 'none'`, and exits when answered, cancelled (`ask cancel ID`) or at `--ttl`.

## TOTP

`otp add NAME -` reads the seed from stdin (never in `ps`). `otp capture NAME` on a 2FA setup page stores the
seed, trying in order: an `otpauth://` URI anywhere in the DOM (links, attributes, QR image URLs, frames, shadow
roots); the QR itself, decoded by slimium's own decoder (`src/qr.c`: Reed-Solomon corrected, versions 1-40) from
an `<img>`, `<canvas>` or inline `<svg>` (a cross-origin image is read from a screenshot of its box); and the
"can't scan? enter this key" text. Neither engine ships `BarcodeDetector`, so the decoder is what reads pixels.

## Persistent scripts and permission grants (`inject`, `grant`)

The session's keeper holds one DevTools connection for the life of the browser, so:

- `grant add NAME --origin O --permission P[,P]` stays granted. CDP grants die with the connection
  that issued them; the keeper re-applies them on every (re)connect.
- `inject add NAME --match GLOB (--js CODE|--file F) [--retry-ms N] [--keep-open URL]` runs the script
  in every matching tab, again after each navigation or reload. With `--retry-ms` it is re-evaluated
  every N ms until it answers `ok…`, `started…` or `already…` (an app that is still loading answers
  something else). With `--keep-open` the URL is opened in a background tab whenever no tab matches,
  at most once a minute. This is what keeps a plugin bridge alive in a Figma file tab.

## Also from cu

- `start --xvfb`: real window on a private Xvfb (`:100`+); for sites that treat headless differently.
- `serp QUERY --geo "Town,Region,Country" [--geo …] [--compare] [--hl es --gl ES]`: Google as seen from a place.

MCP: `serp`, `vault_status`, `vault_fill`, `vault_basic_auth`, `vault_session`, `ask_human`, `ask_wait`,
`otp_capture`, `browser_start {xvfb:true}`.
