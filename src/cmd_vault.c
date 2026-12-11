/* Encrypted credential and session vault.
 *   file   $XDG_DATA_HOME/slimium/vault.slv (0600) or SLIM_VAULT_FILE:
 *          {"v":1,"kdf":"pbkdf2-sha256","iter":N,"salt":b64,"nonce":b64,"ct":b64,"tag":b64}
 *   key    PBKDF2-HMAC-SHA256(master, salt, iter) -> 32 bytes; ChaCha20-Poly1305, AAD "slimium-vault-v1",
 *          a fresh random nonce on every write.
 *   unlock the derived key cached in $XDG_RUNTIME_DIR/slimium/vault.key (tmpfs, 0600) until a TTL,
 *          so agents use the vault without ever seeing the master password.
 * Plaintext: {"credentials":[{"id","domain","username","password"}],"sessions":{DOMAIN:{...}}}.
 * No command prints a password, a cookie value or the key. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "cmd.h"
#include "crypto.h"
#include "b64.h"
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#define VAULT_AAD "slimium-vault-v1"
#define VAULT_ITER_DEFAULT 600000u

/* ---- paths ---- */
static int vault_path(char *p, size_t n) {
    const char *e = getenv("SLIM_VAULT_FILE");
    if (e && *e) { snprintf(p, n, "%s", e); return 0; }
    const char *x = getenv("XDG_DATA_HOME"), *h = getenv("HOME");
    char dir[3000];
    if (x && *x == '/') snprintf(dir, sizeof dir, "%s/slimium", x);
    else if (h && *h == '/') snprintf(dir, sizeof dir, "%s/.local/share/slimium", h);
    else return slim_seterr("no HOME for the vault");
    if (mkdir_p(dir, 0700)) return -1;
    chmod(dir, 0700);
    snprintf(p, n, "%s/vault.slv", dir);
    return 0;
}
static int keycache_path(char *p, size_t n) {
    const char *e = getenv("SLIM_VAULT_KEYCACHE");
    if (e && *e) { snprintf(p, n, "%s", e); return 0; }
    char d[3072];
    if (state_dir(d, sizeof d)) return -1;   /* $XDG_RUNTIME_DIR/slimium (tmpfs), 0700 */
    snprintf(p, n, "%s/vault.key", d);
    return 0;
}

/* ---- password input: SLIM_VAULT_PASSWORD, --password-stdin, or the terminal without echo ---- */
static char *read_secret(const char *prompt, int from_stdin) {
    const char *env = getenv("SLIM_VAULT_PASSWORD");
    if (env && *env && !from_stdin) return xstrdup(env);
    char buf[1024]; size_t n = 0;
    if (from_stdin) {
        if (!fgets(buf, sizeof buf, stdin)) { slim_seterr("no password on stdin"); return NULL; }
    } else {
        int fd = open("/dev/tty", O_RDWR | O_CLOEXEC);
        if (fd < 0) { slim_seterr("no terminal to ask for the password (use SLIM_VAULT_PASSWORD or --password-stdin)"); return NULL; }
        struct termios old, raw;
        int tty = tcgetattr(fd, &old) == 0;
        if (tty) { raw = old; raw.c_lflag &= ~(tcflag_t)ECHO; tcsetattr(fd, TCSAFLUSH, &raw); }
        ssize_t w = write(fd, prompt, strlen(prompt)); (void)w;
        ssize_t r; char ch;
        while ((r = read(fd, &ch, 1)) == 1 && ch != '\n' && n + 1 < sizeof buf) buf[n++] = ch;
        buf[n] = 0;
        if (tty) tcsetattr(fd, TCSAFLUSH, &old);
        w = write(fd, "\n", 1); (void)w;
        close(fd);
    }
    size_t l = strlen(buf);
    while (l && (buf[l - 1] == '\n' || buf[l - 1] == '\r')) buf[--l] = 0;
    char *out = xstrdup(buf);
    sc_wipe(buf, sizeof buf);
    if (!*out) { free(out); slim_seterr("empty password"); return NULL; }
    return out;
}

/* ---- base64 helpers ---- */
static char *b64e(const uint8_t *p, size_t n) {
    char *o = xmalloc(((n + 2) / 3) * 4 + 4);
    size_t l = b64_encode(p, n, o); o[l] = 0;
    return o;
}
static long b64d(const char *s, uint8_t *out, size_t cap) {
    size_t n = strlen(s);
    if (((n + 3) / 4) * 3 > cap + 2) return -1;
    char *tmp = xstrdup(s);
    long r = b64_decode(tmp, n, (unsigned char *)tmp);
    if (r >= 0 && (size_t)r <= cap) memcpy(out, tmp, (size_t)r); else r = -1;
    sc_wipe(tmp, n); free(tmp);
    return r;
}

/* ---- the vault in memory ---- */
typedef struct {
    uint8_t key[32], salt[16];
    uint32_t iter;
    char *plain;   /* JSON text */
    size_t plain_n;
} vault_t;

static void vault_free(vault_t *v) {
    sc_wipe(v->key, sizeof v->key);
    if (v->plain) { sc_wipe(v->plain, v->plain_n); free(v->plain); }
    memset(v, 0, sizeof *v);
}

static int vault_write(vault_t *v) {
    char p[4096], tmp[4200];
    if (vault_path(p, sizeof p)) return -1;
    uint8_t nonce[12], tag[16];
    if (sc_random(nonce, sizeof nonce)) return slim_seterr("no randomness");
    uint8_t *ct = xmalloc(v->plain_n + 1);
    sc_aead_seal(v->key, nonce, (const uint8_t *)VAULT_AAD, strlen(VAULT_AAD), (const uint8_t *)v->plain, v->plain_n, ct, tag);
    char *s_salt = b64e(v->salt, 16), *s_nonce = b64e(nonce, 12), *s_ct = b64e(ct, v->plain_n), *s_tag = b64e(tag, 16);
    sbuf b = {0};
    sb_printf(&b, "{\"v\":1,\"kdf\":\"pbkdf2-sha256\",\"iter\":%u,\"salt\":\"%s\",\"nonce\":\"%s\",\"tag\":\"%s\",\"ct\":\"%s\"}\n",
              v->iter, s_salt, s_nonce, s_tag, s_ct);
    free(s_salt); free(s_nonce); free(s_ct); free(s_tag); free(ct);
    snprintf(tmp, sizeof tmp, "%s.%d", p, (int)getpid());
    mode_t old = umask(077);
    int r = write_file(tmp, b.p, b.n, 0);
    umask(old);
    sb_free(&b);
    if (r) { unlink(tmp); return -1; }
    chmod(tmp, 0600);
    if (rename(tmp, p)) { unlink(tmp); return slim_seterr("could not write the vault"); }
    return 0;
}

static int keycache_load(uint8_t key[32]) {
    char p[4096], *d; size_t n;
    if (keycache_path(p, sizeof p) || read_file(p, &d, &n, 256)) return -1;
    struct stat st;
    if (stat(p, &st) || (st.st_mode & 077)) { sc_wipe(d, n); free(d); return -1; }
    long long exp = 0; char hex[80] = "";
    int ok = sscanf(d, "%lld %70s", &exp, hex) == 2 && exp > (long long)time(NULL) && strlen(hex) == 64;
    if (ok) for (int i = 0; i < 32; i++) { unsigned v; sscanf(hex + 2 * i, "%2x", &v); key[i] = (uint8_t)v; }
    sc_wipe(d, n); free(d); sc_wipe(hex, sizeof hex);
    if (!ok) { unlink(p); return -1; }
    return 0;
}
static int keycache_store(const uint8_t key[32], long ttl) {
    char p[4096], b[128];
    if (keycache_path(p, sizeof p)) return -1;
    int k = snprintf(b, sizeof b, "%lld ", (long long)time(NULL) + ttl);
    for (int i = 0; i < 32; i++) k += snprintf(b + k, sizeof b - (size_t)k, "%02x", key[i]);
    b[k++] = '\n';
    mode_t old = umask(077);
    int r = write_file(p, b, (size_t)k, 0);
    umask(old);
    chmod(p, 0600);
    sc_wipe(b, sizeof b);
    return r;
}

/* Open the vault: cached key, else SLIM_VAULT_PASSWORD / terminal. need_password forces asking. */
static int vault_open(vault_t *v, int need_password, int from_stdin) {
    memset(v, 0, sizeof *v);
    char p[4096], *d; size_t n;
    if (vault_path(p, sizeof p)) return -1;
    struct stat st;
    if (stat(p, &st)) return slim_seterr("no vault yet (run: slimium vault init)");
    if (st.st_mode & 077) return slim_seterr("%s is readable by others; chmod 600 it", p);
    if (read_file(p, &d, &n, 64u << 20)) return -1;
    jv doc;
    if (json_parse(d, n, &doc) || doc.t != J_OBJ) { free(d); return slim_seterr("vault file is corrupt"); }
    char *s_salt = json_get_str(doc, "salt"), *s_nonce = json_get_str(doc, "nonce"), *s_tag = json_get_str(doc, "tag"), *s_ct = json_get_str(doc, "ct");
    v->iter = (uint32_t)json_get_num(doc, "iter", VAULT_ITER_DEFAULT);
    uint8_t nonce[12], tag[16];
    size_t ctcap = s_ct ? strlen(s_ct) : 0;
    uint8_t *ct = xmalloc(ctcap + 4);
    long ctn = s_ct ? b64d(s_ct, ct, ctcap) : -1;
    int bad = !s_salt || !s_nonce || !s_tag || b64d(s_salt, v->salt, 16) != 16 || b64d(s_nonce, nonce, 12) != 12 ||
              b64d(s_tag, tag, 16) != 16 || ctn < 0 || v->iter < 1000;
    free(s_salt); free(s_nonce); free(s_tag); free(s_ct); free(d);
    if (bad) { free(ct); return slim_seterr("vault file is corrupt"); }
    int have_key = !need_password && keycache_load(v->key) == 0;
    v->plain = xmalloc((size_t)ctn + 1);
    for (int attempt = 0; attempt < 2; attempt++) {
        if (!have_key) {
            char *pw = read_secret("vault password: ", from_stdin);
            if (!pw) { free(ct); vault_free(v); return -1; }
            sc_pbkdf2_sha256((const uint8_t *)pw, strlen(pw), v->salt, 16, v->iter, v->key, 32);
            sc_wipe(pw, strlen(pw)); free(pw);
        }
        if (sc_aead_open(v->key, nonce, (const uint8_t *)VAULT_AAD, strlen(VAULT_AAD), ct, (size_t)ctn, tag, (uint8_t *)v->plain) == 0) {
            v->plain[ctn] = 0; v->plain_n = (size_t)ctn;
            free(ct);
            return 0;
        }
        if (!have_key) break;
        /* a stale cached key (e.g. the password was changed elsewhere): forget it, ask once */
        char kp[4096]; if (keycache_path(kp, sizeof kp) == 0) unlink(kp);
        have_key = 0;
        if (!isatty(0) && !getenv("SLIM_VAULT_PASSWORD")) break;
    }
    free(ct); vault_free(v);
    return slim_seterr("wrong vault password (or the vault is locked: slimium vault unlock)");
}

static void vault_set_plain(vault_t *v, sbuf *b) {
    if (v->plain) { sc_wipe(v->plain, v->plain_n); free(v->plain); }
    v->plain = b->p; v->plain_n = b->n; b->p = NULL; b->n = b->cap = 0;
}

/* Rebuild the plaintext with credentials `creds` (JSON array text) and sessions `sess` (object). */
static void build_plain(sbuf *out, const char *creds, size_t cn, const char *sess, size_t sn) {
    sb_puts(out, "{\"credentials\":"); sb_add(out, creds, cn);
    sb_puts(out, ",\"sessions\":"); sb_add(out, sess, sn); sb_putc(out, '}');
}
static void get_parts(vault_t *v, jv *creds, jv *sess) {
    jv doc;
    static const char empty_a[] = "[]", empty_o[] = "{}";
    if (json_parse(v->plain, v->plain_n, &doc) || !json_get(doc, "credentials", creds) || creds->t != J_ARR) {
        creds->p = empty_a; creds->n = 2; creds->t = J_ARR;
    }
    if (json_parse(v->plain, v->plain_n, &doc) || !json_get(doc, "sessions", sess) || sess->t != J_OBJ) {
        sess->p = empty_o; sess->n = 2; sess->t = J_OBJ;
    }
}

static int domain_match(const char *want, const char *have) {
    /* exact, or a subdomain of the stored domain, case-insensitive */
    size_t a = strlen(want), b = strlen(have);
    if (!strcasecmp(want, have)) return 1;
    return a > b && want[a - b - 1] == '.' && !strcasecmp(want + a - b, have);
}

static char *current_host(ctx_t *c) {
    char *r; jv o;
    if (ctx_eval(c, "location.hostname", &r, &o)) return NULL;
    char *h = json_get_str(o, "value"); free(r);
    if (h && !*h) { free(h); h = NULL; }
    return h;
}

/* ---- commands ---- */
static int vault_init(ctx_t *c, int argc, char **argv) {
    int from_stdin = opt_flag(&argc, argv, "--password-stdin");
    const char *its = opt_val(c, &argc, argv, "--iterations");
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault init [--password-stdin] [--iterations N]");
    char p[4096]; struct stat st;
    if (vault_path(p, sizeof p)) return -1;
    if (stat(p, &st) == 0) return slim_seterr("a vault already exists at %s (vault passwd to change the password)", p);
    long iters = VAULT_ITER_DEFAULT;
    if (its && (parse_int(its, &iters) || iters < 10000 || iters > 10000000)) return usage_err(c, "--iterations must be 10000..10000000");
    char *pw = read_secret("new vault password: ", from_stdin);
    if (!pw) return -1;
    if (!from_stdin && !getenv("SLIM_VAULT_PASSWORD")) {
        char *again = read_secret("again: ", 0);
        int same = again && !strcmp(pw, again);
        if (again) { sc_wipe(again, strlen(again)); free(again); }
        if (!same) { sc_wipe(pw, strlen(pw)); free(pw); return slim_seterr("the passwords differ"); }
    }
    if (strlen(pw) < 8) { sc_wipe(pw, strlen(pw)); free(pw); return slim_seterr("use at least 8 characters"); }
    vault_t v; memset(&v, 0, sizeof v);
    v.iter = (uint32_t)iters;
    if (sc_random(v.salt, 16)) { free(pw); return slim_seterr("no randomness"); }
    sc_pbkdf2_sha256((const uint8_t *)pw, strlen(pw), v.salt, 16, v.iter, v.key, 32);
    sc_wipe(pw, strlen(pw)); free(pw);
    sbuf b = {0}; build_plain(&b, "[]", 2, "{}", 2); vault_set_plain(&v, &b);
    int r = vault_write(&v);
    vault_free(&v);
    if (r) return -1;
    out_s(c, "file", p); out_t(c, "vault created at %s (locked; slimium vault unlock to use it)", p);
    return 0;
}

static int vault_unlock(ctx_t *c, int argc, char **argv) {
    int from_stdin = opt_flag(&argc, argv, "--password-stdin");
    const char *ttls = opt_val(c, &argc, argv, "--ttl");
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault unlock [--ttl SECONDS] [--password-stdin]");
    long ttl = 3600;
    if (ttls && (parse_int(ttls, &ttl) || ttl < 10 || ttl > 7 * 86400)) return usage_err(c, "--ttl must be 10..604800 seconds");
    vault_t v;
    if (vault_open(&v, 1, from_stdin)) return -1;
    int r = keycache_store(v.key, ttl);
    vault_free(&v);
    if (r) return -1;
    out_i(c, "ttl", ttl); out_t(c, "vault unlocked for %ld s", ttl);
    return 0;
}

static int vault_lock(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault lock");
    char p[4096], *d; size_t n;
    if (keycache_path(p, sizeof p)) return -1;
    if (read_file(p, &d, &n, 256) == 0) { sc_wipe(d, n); write_file(p, d, n, 0); free(d); }   /* overwrite before unlink */
    unlink(p);
    out_t(c, "vault locked");
    return 0;
}

static int vault_status(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault status");
    char p[4096]; struct stat st; uint8_t k[32];
    if (vault_path(p, sizeof p)) return -1;
    int exists = stat(p, &st) == 0;
    int unlocked = exists && keycache_load(k) == 0;
    sc_wipe(k, sizeof k);
    out_b(c, "exists", exists); out_b(c, "unlocked", unlocked); out_s(c, "file", p);
    int ncred = -1, nsess = -1;
    if (unlocked) {
        vault_t v;
        if (vault_open(&v, 0, 0) == 0) {
            jv cr, se; get_parts(&v, &cr, &se);
            ncred = (int)json_len(cr); nsess = (int)json_len(se);
            vault_free(&v);
        }
    }
    if (ncred >= 0) { out_i(c, "credentials", ncred); out_i(c, "sessions", nsess); }
    out_t(c, "vault %s%s", !exists ? "not created" : unlocked ? "unlocked" : "locked", exists ? "" : " (slimium vault init)");
    if (ncred >= 0) out_t(c, ": %d credentials, %d sessions", ncred, nsess);
    return 0;
}

static int vault_passwd(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault passwd");
    vault_t v;
    if (vault_open(&v, 1, 0)) return -1;
    char *pw = read_secret("new vault password: ", 0);
    if (!pw) { vault_free(&v); return -1; }
    char *again = getenv("SLIM_VAULT_PASSWORD") ? NULL : read_secret("again: ", 0);
    if (again && strcmp(pw, again)) { sc_wipe(pw, strlen(pw)); free(pw); sc_wipe(again, strlen(again)); free(again); vault_free(&v); return slim_seterr("the passwords differ"); }
    if (again) { sc_wipe(again, strlen(again)); free(again); }
    sc_random(v.salt, 16);
    sc_pbkdf2_sha256((const uint8_t *)pw, strlen(pw), v.salt, 16, v.iter, v.key, 32);
    sc_wipe(pw, strlen(pw)); free(pw);
    int r = vault_write(&v);
    if (!r) keycache_store(v.key, 600);
    vault_free(&v);
    if (r) return -1;
    out_t(c, "vault password changed");
    return 0;
}

static int vault_cred(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "vault cred add DOMAIN --user U [--password-stdin] | list [DOMAIN] | rm ID");
    const char *sub = argv[0]; argc--; argv++;
    if (!strcmp(sub, "add")) {
        const char *user = opt_val(c, &argc, argv, "--user");
        int from_stdin = opt_flag(&argc, argv, "--password-stdin");
        if (opt_done(c, &argc, argv) || argc != 1 || !user) return usage_err(c, "vault cred add DOMAIN --user U [--password-stdin]");
        vault_t v;
        if (vault_open(&v, 0, 0)) return -1;
        char *pw;
        { const char *saved = getenv("SLIM_VAULT_PASSWORD"); char *keep = saved ? xstrdup(saved) : NULL;
          if (keep) unsetenv("SLIM_VAULT_PASSWORD");   /* the site password is not the master one */
          pw = read_secret("site password: ", from_stdin);
          if (keep) { setenv("SLIM_VAULT_PASSWORD", keep, 1); sc_wipe(keep, strlen(keep)); free(keep); } }
        if (!pw) { vault_free(&v); return -1; }
        jv cr, se; get_parts(&v, &cr, &se);
        sbuf a = {0}; sb_putc(&a, '[');
        size_t pos = 0; jv it; int k = 0; long maxid = 0;
        while (json_next(cr, &pos, NULL, &it)) {
            char *id = json_get_str(it, "id"), *d = json_get_str(it, "domain"), *u = json_get_str(it, "username");
            if (id && id[0] == 'c') { long x = atol(id + 1); if (x > maxid) maxid = x; }
            int same = d && u && !strcasecmp(d, argv[0]) && !strcmp(u, user);
            free(id); free(d); free(u);
            if (same) continue;   /* replace */
            if (k++) sb_putc(&a, ',');
            sb_add(&a, it.p, it.n);
        }
        if (k) sb_putc(&a, ',');
        char idb[24]; snprintf(idb, sizeof idb, "c%ld", maxid + 1);
        sb_puts(&a, "{\"id\":"); sb_jstrz(&a, idb);
        sb_puts(&a, ",\"domain\":"); sb_jstrz(&a, argv[0]);
        sb_puts(&a, ",\"username\":"); sb_jstrz(&a, user);
        sb_puts(&a, ",\"password\":"); sb_jstrz(&a, pw);
        sb_printf(&a, ",\"added\":%lld}]", (long long)time(NULL));
        sc_wipe(pw, strlen(pw)); free(pw);
        sbuf b = {0}; build_plain(&b, a.p, a.n, se.p, se.n);
        sc_wipe(a.p, a.n); sb_free(&a);
        vault_set_plain(&v, &b);
        int r = vault_write(&v);
        vault_free(&v);
        if (r) return -1;
        out_s(c, "id", idb); out_s(c, "domain", argv[0]); out_s(c, "username", user);
        out_t(c, "stored %s for %s as %s", user, argv[0], idb);
        return 0;
    }
    if (!strcmp(sub, "list")) {
        if (opt_done(c, &argc, argv) || argc > 1) return usage_err(c, "vault cred list [DOMAIN]");
        vault_t v;
        if (vault_open(&v, 0, 0)) return -1;
        jv cr, se; get_parts(&v, &cr, &se);
        size_t pos = 0; jv it; int n = 0;
        sb_puts(&c->oj, ",\"credentials\":[");
        while (json_next(cr, &pos, NULL, &it)) {
            char *id = json_get_str(it, "id"), *d = json_get_str(it, "domain"), *u = json_get_str(it, "username");
            if (!argc || (d && (domain_match(argv[0], d) || domain_match(d, argv[0])))) {
                if (n++) sb_putc(&c->oj, ',');
                sb_puts(&c->oj, "{\"id\":"); sb_jstrz(&c->oj, id);
                sb_puts(&c->oj, ",\"domain\":"); sb_jstrz(&c->oj, d);
                sb_puts(&c->oj, ",\"username\":"); sb_jstrz(&c->oj, u); sb_putc(&c->oj, '}');
                out_t(c, "%s%s\t%s\t%s", n > 1 ? "\n" : "", id ? id : "", d ? d : "", u ? u : "");
            }
            free(id); free(d); free(u);
        }
        sb_putc(&c->oj, ']'); out_i(c, "count", n);
        if (!n) out_t(c, "no credentials");
        vault_free(&v);
        return 0;
    }
    if (!strcmp(sub, "rm")) {
        if (opt_done(c, &argc, argv) || argc != 1) return usage_err(c, "vault cred rm ID");
        vault_t v;
        if (vault_open(&v, 0, 0)) return -1;
        jv cr, se; get_parts(&v, &cr, &se);
        sbuf a = {0}; sb_putc(&a, '[');
        size_t pos = 0; jv it; int k = 0, found = 0;
        while (json_next(cr, &pos, NULL, &it)) {
            char *id = json_get_str(it, "id");
            int same = id && !strcmp(id, argv[0]); free(id);
            if (same) { found = 1; continue; }
            if (k++) sb_putc(&a, ',');
            sb_add(&a, it.p, it.n);
        }
        sb_putc(&a, ']');
        int r = 0;
        if (found) { sbuf b = {0}; build_plain(&b, a.p, a.n, se.p, se.n); vault_set_plain(&v, &b); r = vault_write(&v); }
        sc_wipe(a.p, a.n); sb_free(&a); vault_free(&v);
        if (!found) return slim_seterr("no credential %s", argv[0]);
        if (r) return -1;
        out_s(c, "removed", argv[0]); out_t(c, "removed %s", argv[0]);
        return 0;
    }
    return usage_err(c, "unknown vault cred subcommand '%s' (add|list|rm)", sub);
}


/* ---- used by `ask` (the person's login form) and `vault import` ---- */
/* Add or replace credentials. items: JSON array of {domain,username,password}. Needs the vault
 * unlocked (cached key). Returns the number stored, -1 on error; last id into idout. */
int slim_vault_put_creds(const char *items, size_t n, char *idout, size_t idn) {
    vault_t v;
    if (vault_open(&v, 0, 0)) return -1;
    jv add; if (json_parse(items, n, &add) || add.t != J_ARR) { vault_free(&v); return slim_seterr("expected a JSON array"); }
    jv cr, se; get_parts(&v, &cr, &se);
    long maxid = 0; size_t pos = 0; jv it;
    while (json_next(cr, &pos, NULL, &it)) { char *id = json_get_str(it, "id"); if (id && id[0] == 'c' && atol(id + 1) > maxid) maxid = atol(id + 1); free(id); }
    sbuf a = {0}; sb_putc(&a, '['); int k = 0, stored = 0;
    pos = 0;
    while (json_next(cr, &pos, NULL, &it)) {
        char *d = json_get_str(it, "domain"), *u = json_get_str(it, "username");
        int replaced = 0; size_t ap = 0; jv x;
        while (json_next(add, &ap, NULL, &x)) {
            char *d2 = json_get_str(x, "domain"), *u2 = json_get_str(x, "username");
            if (d && u && d2 && u2 && !strcasecmp(d, d2) && !strcmp(u, u2)) replaced = 1;
            free(d2); free(u2);
        }
        free(d); free(u);
        if (replaced) continue;
        if (k++) sb_putc(&a, ',');
        sb_add(&a, it.p, it.n);
    }
    size_t ap = 0; jv x;
    while (json_next(add, &ap, NULL, &x)) {
        char *d = json_get_str(x, "domain"), *u = json_get_str(x, "username"), *pw = json_get_str(x, "password");
        if (d && *d && u && pw) {
            if (k++) sb_putc(&a, ',');
            snprintf(idout, idn, "c%ld", ++maxid);
            sb_puts(&a, "{\"id\":"); sb_jstrz(&a, idout);
            sb_puts(&a, ",\"domain\":"); sb_jstrz(&a, d);
            sb_puts(&a, ",\"username\":"); sb_jstrz(&a, u);
            sb_puts(&a, ",\"password\":"); sb_jstrz(&a, pw);
            sb_printf(&a, ",\"added\":%lld}", (long long)time(NULL));
            stored++;
        }
        if (pw) { sc_wipe(pw, strlen(pw)); free(pw); }
        free(d); free(u);
    }
    sb_putc(&a, ']');
    sbuf b = {0}; build_plain(&b, a.p, a.n, se.p, se.n);
    sc_wipe(a.p, a.n); sb_free(&a);
    vault_set_plain(&v, &b);
    int r = vault_write(&v);
    vault_free(&v);
    return r ? -1 : stored;
}
/* Merge sessions: JSON object DOMAIN -> {cookies:[...],localStorage:{...},origin}. */
static int vault_put_sessions(const char *obj, size_t n) {
    vault_t v;
    if (vault_open(&v, 0, 0)) return -1;
    jv add; if (json_parse(obj, n, &add) || add.t != J_OBJ) { vault_free(&v); return slim_seterr("sessions must be an object"); }
    jv cr, se; get_parts(&v, &cr, &se);
    sbuf so = {0}; sb_putc(&so, '{'); int sn = 0; size_t sp = 0; jv sk, sv;
    while (json_next(se, &sp, &sk, &sv)) {
        char *d = json_str(sk); int dup = d && json_get(add, d, NULL); free(d);
        if (dup) continue;
        if (sn++) sb_putc(&so, ',');
        sb_add(&so, sk.p, sk.n); sb_putc(&so, ':'); sb_add(&so, sv.p, sv.n);
    }
    sp = 0;
    while (json_next(add, &sp, &sk, &sv)) {
        if (sn++) sb_putc(&so, ',');
        sb_add(&so, sk.p, sk.n); sb_putc(&so, ':'); sb_add(&so, sv.p, sv.n);
    }
    sb_putc(&so, '}');
    sbuf b = {0}; build_plain(&b, cr.p, cr.n, so.p, so.n);
    sc_wipe(so.p, so.n); sb_free(&so);
    vault_set_plain(&v, &b);
    int r = vault_write(&v);
    vault_free(&v);
    return r ? -1 : (int)json_len(add);
}
int slim_vault_unlocked(void) { uint8_t k[32]; int r = keycache_load(k) == 0; sc_wipe(k, sizeof k); return r; }

/* vault import < {"credentials":[...],"sessions":{...}}  (e.g. from tools/cu-vault-import.py) */
static int vault_import(ctx_t *c, int argc, char **argv) {
    if (opt_done(c, &argc, argv) || argc) return usage_err(c, "vault import  < JSON {credentials:[{domain,username,password}],sessions:{DOMAIN:{cookies,localStorage}}}");
    char *d; size_t n;
    if (read_fd_all(0, &d, &n, 64u << 20)) return -1;
    jv doc, cr, se; int nc = 0, ns = 0, r = 0;
    if (json_parse(d, n, &doc) || doc.t != J_OBJ) { sc_wipe(d, n); free(d); return slim_seterr("stdin is not a JSON object"); }
    char id[24] = "";
    if (json_get(doc, "credentials", &cr) && json_len(cr)) { nc = slim_vault_put_creds(cr.p, cr.n, id, sizeof id); if (nc < 0) r = -1; }
    if (!r && json_get(doc, "sessions", &se) && json_len(se)) { ns = vault_put_sessions(se.p, se.n); if (ns < 0) r = -1; }
    sc_wipe(d, n); free(d);
    if (r) return -1;
    out_i(c, "credentials", nc); out_i(c, "sessions", ns);
    out_t(c, "imported %d credentials and %d sessions", nc, ns);
    return 0;
}

/* Find the credential for a host (and an optional username). Returns malloc'd username/password. */
static int cred_for(vault_t *v, const char *host, const char *user, char **u_out, char **p_out, char **id_out) {
    jv cr, se; get_parts(v, &cr, &se);
    size_t pos = 0; jv it; int hits = 0;
    while (json_next(cr, &pos, NULL, &it)) {
        char *d = json_get_str(it, "domain"), *u = json_get_str(it, "username");
        if (d && u && domain_match(host, d) && (!user || !strcmp(user, u))) {
            hits++;
            if (hits == 1) { *u_out = u; u = NULL; *p_out = json_get_str(it, "password"); *id_out = json_get_str(it, "id"); }
        }
        free(d); free(u);
    }
    if (!hits) return slim_seterr("no credential stored for %s", host);
    if (hits > 1 && !user) {
        sc_wipe(*p_out, strlen(*p_out)); free(*p_out); free(*u_out); free(*id_out);
        return slim_seterr("%d credentials for %s: pass --user", hits, host);
    }
    return 0;
}

/* Fill the login form of the current page. The password travels CDP Input.insertText only. */
static const char FIND_FIELDS_JS[] =
"(function(us,ps){function vis(e){var r=e.getBoundingClientRect();return r.width>0&&r.height>0&&getComputedStyle(e).visibility!=='hidden'}"
"function all(s){var a=[...document.querySelectorAll(s)];document.querySelectorAll('*').forEach(function(h){if(h.shadowRoot)a=a.concat([...h.shadowRoot.querySelectorAll(s)])});return a.filter(vis)}"
"var p=ps?all(ps)[0]:all('input[type=password]')[0],u=null;"
"if(us)u=all(us)[0];else{var cand=all('input[autocomplete=username],input[type=email],input[name*=user i],input[name*=login i],input[id*=user i],input[id*=email i],input[type=text],input:not([type])');"
"u=cand.find(function(e){return !p||(e.compareDocumentPosition(p)&Node.DOCUMENT_POSITION_FOLLOWING)})||cand[0]||null}"
"if(u)u.setAttribute('data-slim-vault','user');if(p)p.setAttribute('data-slim-vault','pass');return [!!u,!!p]})";

static int vault_fill(ctx_t *c, int argc, char **argv) {
    const char *user = opt_val(c, &argc, argv, "--user");
    const char *uf = opt_val(c, &argc, argv, "--user-field");
    const char *pf = opt_val(c, &argc, argv, "--pass-field");
    int submit = opt_flag(&argc, argv, "--submit");
    if (opt_done(c, &argc, argv) || argc > 1) return usage_err(c, "vault fill [DOMAIN] [--user U] [--user-field SEL] [--pass-field SEL] [--submit]");
    if (ctx_page(c)) return -1;
    char *host = argc ? xstrdup(argv[0]) : current_host(c);
    if (!host) return slim_seterr("the current page has no host; pass DOMAIN");
    vault_t v;
    if (vault_open(&v, 0, 0)) { free(host); return -1; }
    char *u = NULL, *p = NULL, *id = NULL;
    int r = cred_for(&v, host, user, &u, &p, &id);
    vault_free(&v);
    if (r) { free(host); return -1; }
    sbuf js = {0};
    sb_puts(&js, FIND_FIELDS_JS); sb_putc(&js, '(');
    if (uf) sb_jstrz(&js, uf); else sb_puts(&js, "null");
    sb_putc(&js, ',');
    if (pf) sb_jstrz(&js, pf); else sb_puts(&js, "null");
    sb_putc(&js, ')');
    char *resp; jv o, val;
    r = ctx_eval(c, js.p, &resp, &o);
    sb_free(&js);
    int have_u = 0, have_p = 0;
    if (!r && json_get(o, "value", &val)) { jv x; have_u = json_get(val, "0", &x) && json_bool(x); have_p = json_get(val, "1", &x) && json_bool(x); }
    if (!r) free(resp);
    if (!r && !have_u && !have_p) r = slim_seterr("no login field found on the page (use --user-field / --pass-field)");
    /* reuse `fill` (focus, clear, Input.insertText, change event); its reply never carries a
     * password field's value */
    if (!r && have_u) { char *av[3] = {"fill", "[data-slim-vault=user]", u}; sbuf oj = c->oj; memset(&c->oj, 0, sizeof c->oj); r = cli_invoke(c, 3, av); sb_free(&c->oj); c->oj = oj; }
    if (!r && have_p) { char *av[3] = {"fill", "[data-slim-vault=pass]", p}; sbuf oj = c->oj; memset(&c->oj, 0, sizeof c->oj); r = cli_invoke(c, 3, av); sb_free(&c->oj); c->oj = oj; }
    if (!r && submit) { char *av[2] = {"press", "Enter"}; sbuf oj = c->oj; memset(&c->oj, 0, sizeof c->oj); r = cli_invoke(c, 2, av); sb_free(&c->oj); c->oj = oj; }
    jv tmp; ctx_eval(c, "document.querySelectorAll('[data-slim-vault]').forEach(function(e){e.removeAttribute('data-slim-vault')})", NULL, &tmp);
    sb_reset(&c->ot);
    if (p) { sc_wipe(p, strlen(p)); free(p); }
    if (!r) {
        out_s(c, "credential", id); out_s(c, "domain", host); out_b(c, "username_filled", have_u); out_b(c, "password_filled", have_p);
        if (submit) out_b(c, "submitted", 1);
        out_t(c, "filled %s%s%s for %s (%s)", have_u ? "username" : "", have_u && have_p ? " and " : "", have_p ? "password" : "", host, id);
    }
    free(u); free(id); free(host);
    return r;
}


static void pct(sbuf *b, const char *s) {
    for (; *s; s++) { unsigned char ch = (unsigned char)*s;
        if (isalnum(ch) || strchr("-._~", ch)) sb_putc(b, (char)ch); else sb_printf(b, "%%%02X", ch); }
}
/* HTTP basic auth: navigate once with the credential in the URL's userinfo (Chrome keeps it in
 * its auth cache for the realm, so later requests and subresources authenticate). The URL with
 * the password goes straight to Page.navigate and is never printed. */
static int vault_basic(ctx_t *c, int argc, char **argv) {
    const char *user = opt_val(c, &argc, argv, "--user");
    if (opt_done(c, &argc, argv) || argc > 1) return usage_err(c, "vault basic-auth [URL] [--user U]");
    if (ctx_page(c)) return -1;
    char *url = NULL;
    if (argc) url = xstrdup(argv[0]);
    else { char *r; jv o; if (ctx_eval(c, "location.href", &r, &o) == 0) { url = json_get_str(o, "value"); free(r); } }
    if (!url || (strncmp(url, "http://", 7) && strncmp(url, "https://", 8))) { free(url); return slim_seterr("basic-auth needs an http(s) URL"); }
    char *hs = strstr(url, "://") + 3, *he = hs + strcspn(hs, "/?#");
    char *at = memchr(hs, '@', (size_t)(he - hs));
    if (at) hs = at + 1;
    char host[256]; size_t hl = strcspn(hs, ":/?#"); if (hl >= sizeof host) hl = sizeof host - 1;
    memcpy(host, hs, hl); host[hl] = 0;
    vault_t v;
    if (vault_open(&v, 0, 0)) { free(url); return -1; }
    char *u = NULL, *p = NULL, *id = NULL;
    int r = cred_for(&v, host, user, &u, &p, &id);
    vault_free(&v);
    if (r) { free(url); return -1; }
    sbuf nu = {0};
    sb_add(&nu, url, (size_t)(strstr(url, "://") + 3 - url));
    pct(&nu, u); sb_putc(&nu, ':'); pct(&nu, p); sb_putc(&nu, '@'); sb_puts(&nu, hs);
    sbuf prm = {0}; sb_puts(&prm, "{\"url\":"); sb_jstrz(&prm, nu.p); sb_putc(&prm, '}');
    char *resp; jv res;
    r = ctx_call(c, 1, "Page.navigate", prm.p, &resp, &res);
    sc_wipe(nu.p, nu.n); sb_free(&nu); sc_wipe(prm.p, prm.n); sb_free(&prm);
    sc_wipe(p, strlen(p)); free(p);
    if (!r) {
        char *e = json_get_str(res, "errorText"); free(resp);
        if (e && *e) { r = slim_seterr("navigation failed: %s", e); }
        free(e);
    }
    if (!r) {
        ctx_wait_load(c, "Page.loadEventFired", c->timeout_set ? c->timeout : 15000);
        char *r2; jv o; int status = 0;
        if (ctx_eval(c, "(performance.getEntriesByType('navigation')[0]||{}).responseStatus||0", &r2, &o) == 0) { status = (int)json_get_num(o, "value", 0); free(r2); }
        out_s(c, "credential", id); out_s(c, "host", host); if (status) out_i(c, "status", status);
        out_t(c, "basic auth for %s as %s (%s)%s", host, u, id, status == 401 ? ": the server still says 401" : "");
        if (status == 401) r = slim_seterr("the server rejected the vault credential for %s (401)", host);
    }
    free(u); free(id); free(url);
    return r;
}

/* sessions: cookies of the domain + localStorage of the current origin, encrypted in the vault */
static int vault_session(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "vault session save [DOMAIN] | load DOMAIN | list | rm DOMAIN");
    const char *sub = argv[0]; argc--; argv++;
    if (opt_done(c, &argc, argv)) return -1;
    vault_t v;
    if (!strcmp(sub, "list")) {
        if (vault_open(&v, 0, 0)) return -1;
        jv cr, se; get_parts(&v, &cr, &se);
        size_t pos = 0; jv k, it; int n = 0;
        sb_puts(&c->oj, ",\"sessions\":[");
        while (json_next(se, &pos, &k, &it)) {
            char *d = json_str(k);
            if (n++) sb_putc(&c->oj, ',');
            sb_puts(&c->oj, "{\"domain\":"); sb_jstrz(&c->oj, d);
            jv ck; size_t nc = json_get(it, "cookies", &ck) ? json_len(ck) : 0;
            sb_printf(&c->oj, ",\"cookies\":%zu,\"saved\":%.0f}", nc, json_get_num(it, "saved", 0));
            out_t(c, "%s%s\t%zu cookies", n > 1 ? "\n" : "", d, nc);
            free(d);
        }
        sb_putc(&c->oj, ']'); out_i(c, "count", n);
        if (!n) out_t(c, "no saved sessions");
        vault_free(&v);
        return 0;
    }
    if (!strcmp(sub, "save")) {
        if (argc > 1) return usage_err(c, "vault session save [DOMAIN]");
        if (ctx_page(c)) return -1;
        char *host = argc ? xstrdup(argv[0]) : current_host(c);
        if (!host) return slim_seterr("the current page has no host; pass DOMAIN");
        if (vault_open(&v, 0, 0)) { free(host); return -1; }
        char *resp; jv res, cookies;
        if (ctx_call(c, 0, "Storage.getCookies", NULL, &resp, &res) || !json_get(res, "cookies", &cookies)) { vault_free(&v); free(host); return slim_seterr("could not read cookies"); }
        sbuf keep = {0}; sb_putc(&keep, '['); size_t pos = 0; jv ck; int k = 0;
        while (json_next(cookies, &pos, NULL, &ck)) {
            char *d = json_get_str(ck, "domain"); const char *dd = d ? (d[0] == '.' ? d + 1 : d) : "";
            int mine = d && (domain_match(dd, host) || domain_match(host, dd));
            free(d);
            if (!mine) continue;
            if (k++) sb_putc(&keep, ',');
            sb_add(&keep, ck.p, ck.n);
        }
        sb_putc(&keep, ']');
        char *ls = NULL, *origin = NULL;
        { char *r2; jv o2;
          if (ctx_eval(c, "JSON.stringify({o:location.origin,ls:(function(){try{return Object.assign({},localStorage)}catch(e){return {}}})()})", &r2, &o2) == 0) {
              char *s = json_get_str(o2, "value"); jv d2, l2;
              if (s && json_parse(s, strlen(s), &d2) == 0) { origin = json_get_str(d2, "o"); if (json_get(d2, "ls", &l2)) ls = xstrndup(l2.p, l2.n); }
              if (s) { sc_wipe(s, strlen(s)); free(s); }
              free(r2);
          } }
        jv cr, se; get_parts(&v, &cr, &se);
        sbuf so = {0}; sb_putc(&so, '{'); size_t sp = 0; jv sk, sv; int sn = 0;
        while (json_next(se, &sp, &sk, &sv)) {
            if (json_str_eq(sk, host)) continue;
            if (sn++) sb_putc(&so, ',');
            sb_add(&so, sk.p, sk.n); sb_putc(&so, ':'); sb_add(&so, sv.p, sv.n);
        }
        if (sn) sb_putc(&so, ',');
        sb_jstrz(&so, host);
        sb_printf(&so, ":{\"saved\":%lld,\"origin\":", (long long)time(NULL)); sb_jstrz(&so, origin ? origin : "");
        sb_puts(&so, ",\"cookies\":"); sb_add(&so, keep.p, keep.n);
        sb_puts(&so, ",\"localStorage\":"); sb_puts(&so, ls ? ls : "{}"); sb_puts(&so, "}}");
        sbuf b = {0}; build_plain(&b, cr.p, cr.n, so.p, so.n);
        vault_set_plain(&v, &b);
        int r = vault_write(&v);
        out_s(c, "domain", host); out_i(c, "cookies", k);
        out_t(c, "saved the session of %s (%d cookies%s) in the vault", host, k, ls && strcmp(ls, "{}") ? ", localStorage" : "");
        sc_wipe(keep.p, keep.n); sb_free(&keep); sc_wipe(so.p, so.n); sb_free(&so);
        if (ls) { sc_wipe(ls, strlen(ls)); free(ls); }
        free(origin); free(resp); free(host); vault_free(&v);
        return r;
    }
    if (!strcmp(sub, "load") || !strcmp(sub, "rm")) {
        if (argc != 1) return usage_err(c, "vault session %s DOMAIN", sub);
        if (vault_open(&v, 0, 0)) return -1;
        jv cr, se, it; get_parts(&v, &cr, &se);
        size_t sp = 0; jv sk, sv; int found = 0;
        sbuf so = {0}; sb_putc(&so, '{'); int sn = 0;
        while (json_next(se, &sp, &sk, &sv)) {
            if (json_str_eq(sk, argv[0])) { found = 1; it = sv; if (!strcmp(sub, "rm")) continue; }
            if (sn++) sb_putc(&so, ',');
            sb_add(&so, sk.p, sk.n); sb_putc(&so, ':'); sb_add(&so, sv.p, sv.n);
        }
        sb_putc(&so, '}');
        if (!found) { sb_free(&so); vault_free(&v); return slim_seterr("no saved session for %s", argv[0]); }
        int r = 0;
        if (!strcmp(sub, "rm")) {
            sbuf b = {0}; build_plain(&b, cr.p, cr.n, so.p, so.n); vault_set_plain(&v, &b);
            r = vault_write(&v);
            if (!r) { out_s(c, "removed", argv[0]); out_t(c, "removed the session of %s", argv[0]); }
        } else {
            jv ck, ls;
            if (json_get(it, "cookies", &ck) && json_len(ck)) {
                sbuf p = {0}; sb_puts(&p, "{\"cookies\":"); sb_add(&p, ck.p, ck.n); sb_putc(&p, '}');
                r = ctx_call(c, 0, "Storage.setCookies", p.p, NULL, NULL);
                sc_wipe(p.p, p.n); sb_free(&p);
            }
            char *origin = json_get_str(it, "origin");
            if (!r && json_get(it, "localStorage", &ls) && ls.t == J_OBJ && json_len(ls) && origin && *origin) {
                /* localStorage belongs to an origin: write it there, then come back */
                char *nav_av[3] = {"nav", origin, NULL};
                if (cli_invoke(c, 2, nav_av) == 0) {
                    sbuf js = {0};
                    sb_puts(&js, "(function(d){try{Object.keys(d).forEach(function(k){localStorage.setItem(k,d[k])})}catch(e){}return 1})(");
                    sb_add(&js, ls.p, ls.n); sb_putc(&js, ')');
                    jv tmp; ctx_eval(c, js.p, NULL, &tmp);
                    sc_wipe(js.p, js.n); sb_free(&js);
                    char *rl[2] = {"reload", NULL}; cli_invoke(c, 1, rl);
                }
                sb_reset(&c->oj); sb_reset(&c->ot);
            }
            free(origin);
            if (!r) { out_s(c, "domain", argv[0]); out_i(c, "cookies", ck.t == J_ARR ? (long long)json_len(ck) : 0); out_t(c, "loaded the session of %s from the vault", argv[0]); }
        }
        sc_wipe(so.p, so.n); sb_free(&so); vault_free(&v);
        return r;
    }
    return usage_err(c, "unknown vault session subcommand '%s' (save|load|list|rm)", sub);
}

static int cmd_vault(ctx_t *c, int argc, char **argv) {
    if (argc < 1) return usage_err(c, "vault init|unlock|lock|status|passwd|cred|fill|session|selftest");
    const char *sub = argv[0];
    if (!strcmp(sub, "init")) return vault_init(c, argc - 1, argv + 1);
    if (!strcmp(sub, "unlock")) return vault_unlock(c, argc - 1, argv + 1);
    if (!strcmp(sub, "lock")) return vault_lock(c, argc - 1, argv + 1);
    if (!strcmp(sub, "status")) return vault_status(c, argc - 1, argv + 1);
    if (!strcmp(sub, "passwd")) return vault_passwd(c, argc - 1, argv + 1);
    if (!strcmp(sub, "cred") || !strcmp(sub, "creds")) return vault_cred(c, argc - 1, argv + 1);
    if (!strcmp(sub, "fill")) return vault_fill(c, argc - 1, argv + 1);
    if (!strcmp(sub, "session") || !strcmp(sub, "sessions")) return vault_session(c, argc - 1, argv + 1);
    if (!strcmp(sub, "basic-auth")) return vault_basic(c, argc - 1, argv + 1);
    if (!strcmp(sub, "import")) return vault_import(c, argc - 1, argv + 1);
    if (!strcmp(sub, "selftest")) {
        char why[200]; int r = sc_selftest(why, sizeof why);
        out_t(c, "%s", why); out_b(c, "passed", !r);
        return r ? slim_seterr("crypto self-test failed: %s", why) : 0;
    }
    return usage_err(c, "unknown vault subcommand '%s'", sub);
}

static const cmd_def VAULT_COMMANDS[] = {
    {"vault", cmd_vault, 0, "init|unlock [--ttl S]|lock|status|passwd|cred add|list|rm|import|fill [DOMAIN] [--submit]|basic-auth [URL]|session save|load|list|rm  encrypted credentials and sessions"},
};
const cmd_def *slim_vault_commands(size_t *count) {
    *count = sizeof VAULT_COMMANDS / sizeof VAULT_COMMANDS[0];
    return VAULT_COMMANDS;
}
