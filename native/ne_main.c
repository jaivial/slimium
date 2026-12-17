/* slimium-native entry: Chromium-compatible switches (unknown ones are ignored), DevTools
 * listener, initial tab, main loop. */
#include "ne.h"
#include <errno.h>
#ifdef __GLIBC__
#include <malloc.h>
#endif
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- SHA-1 (WebSocket accept keys, crypto.subtle SHA-1) ---- */
typedef struct { uint32_t h[5]; uint64_t len; unsigned char buf[64]; size_t n; } sha1_t;
static uint32_t rol(uint32_t x, int k) { return x << k | x >> (32 - k); }
static void sha1_block(sha1_t *s, const unsigned char *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (int i = 16; i < 80; i++) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    uint32_t a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}
static void sha1_up(sha1_t *s, const unsigned char *p, size_t n) {
    s->len += n;
    while (n--) { s->buf[s->n++] = *p++; if (s->n == 64) { sha1_block(s, s->buf); s->n = 0; } }
}
void sha1(const void *d, size_t n, unsigned char out[20]) {
    sha1_t s = {{0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0}, 0, {0}, 0};
    sha1_up(&s, d, n);
    uint64_t bits = s.len * 8;
    unsigned char pad = 0x80, z = 0;
    sha1_up(&s, &pad, 1);
    while (s.n != 56) sha1_up(&s, &z, 1);
    unsigned char lb[8];
    for (int i = 0; i < 8; i++) lb[i] = (unsigned char)(bits >> (56 - 8 * i));
    sha1_up(&s, lb, 8);
    for (int i = 0; i < 5; i++) { out[4 * i] = (unsigned char)(s.h[i] >> 24); out[4 * i + 1] = (unsigned char)(s.h[i] >> 16); out[4 * i + 2] = (unsigned char)(s.h[i] >> 8); out[4 * i + 3] = (unsigned char)s.h[i]; }
}

/* /json/protocol: the methods this engine answers (others return a clear error) */
const char *ne_protocol_json(void) {
    return "{\"version\":{\"major\":\"1\",\"minor\":\"3\"},\"domains\":["
           "{\"domain\":\"Browser\",\"commands\":[{\"name\":\"getVersion\"},{\"name\":\"close\"},{\"name\":\"setDownloadBehavior\"},{\"name\":\"grantPermissions\"},{\"name\":\"resetPermissions\"},{\"name\":\"getWindowForTarget\"},{\"name\":\"setWindowBounds\"}],\"events\":[]},"
           "{\"domain\":\"Target\",\"commands\":[{\"name\":\"getTargets\"},{\"name\":\"createTarget\"},{\"name\":\"closeTarget\"},{\"name\":\"attachToTarget\"},{\"name\":\"detachFromTarget\"},{\"name\":\"setDiscoverTargets\"},{\"name\":\"setAutoAttach\"},{\"name\":\"getTargetInfo\"},{\"name\":\"activateTarget\"},{\"name\":\"createBrowserContext\"},{\"name\":\"disposeBrowserContext\"},{\"name\":\"getBrowserContexts\"}],\"events\":[{\"name\":\"targetCreated\"},{\"name\":\"targetDestroyed\"},{\"name\":\"targetInfoChanged\"},{\"name\":\"attachedToTarget\"},{\"name\":\"detachedFromTarget\"}]},"
           "{\"domain\":\"Page\",\"commands\":[{\"name\":\"enable\"},{\"name\":\"disable\"},{\"name\":\"navigate\"},{\"name\":\"reload\"},{\"name\":\"getNavigationHistory\"},{\"name\":\"navigateToHistoryEntry\"},{\"name\":\"getFrameTree\"},{\"name\":\"addScriptToEvaluateOnNewDocument\"},{\"name\":\"removeScriptToEvaluateOnNewDocument\"},{\"name\":\"getLayoutMetrics\"},{\"name\":\"handleJavaScriptDialog\"},{\"name\":\"bringToFront\"},{\"name\":\"setLifecycleEventsEnabled\"},{\"name\":\"stopLoading\"}],\"events\":[{\"name\":\"loadEventFired\"},{\"name\":\"domContentEventFired\"},{\"name\":\"frameNavigated\"},{\"name\":\"navigatedWithinDocument\"},{\"name\":\"frameStartedLoading\"},{\"name\":\"frameStoppedLoading\"},{\"name\":\"lifecycleEvent\"},{\"name\":\"javascriptDialogOpening\"},{\"name\":\"javascriptDialogClosed\"}]},"
           "{\"domain\":\"Runtime\",\"commands\":[{\"name\":\"enable\"},{\"name\":\"disable\"},{\"name\":\"evaluate\"},{\"name\":\"callFunctionOn\"},{\"name\":\"getProperties\"},{\"name\":\"releaseObject\"},{\"name\":\"releaseObjectGroup\"},{\"name\":\"getHeapUsage\"},{\"name\":\"runIfWaitingForDebugger\"},{\"name\":\"awaitPromise\"},{\"name\":\"addBinding\"}],\"events\":[{\"name\":\"consoleAPICalled\"},{\"name\":\"exceptionThrown\"},{\"name\":\"executionContextCreated\"},{\"name\":\"executionContextDestroyed\"},{\"name\":\"executionContextsCleared\"},{\"name\":\"bindingCalled\"}]},"
           "{\"domain\":\"Network\",\"commands\":[{\"name\":\"enable\"},{\"name\":\"disable\"},{\"name\":\"setBlockedURLs\"},{\"name\":\"emulateNetworkConditions\"},{\"name\":\"getCookies\"},{\"name\":\"getAllCookies\"},{\"name\":\"setCookie\"},{\"name\":\"setCookies\"},{\"name\":\"deleteCookies\"},{\"name\":\"clearBrowserCookies\"},{\"name\":\"setUserAgentOverride\"},{\"name\":\"setCacheDisabled\"},{\"name\":\"clearBrowserCache\"}],\"events\":[{\"name\":\"requestWillBeSent\"},{\"name\":\"responseReceived\"},{\"name\":\"loadingFinished\"},{\"name\":\"loadingFailed\"},{\"name\":\"webSocketCreated\"},{\"name\":\"webSocketClosed\"}]},"
           "{\"domain\":\"Input\",\"commands\":[{\"name\":\"dispatchMouseEvent\"},{\"name\":\"dispatchKeyEvent\"},{\"name\":\"insertText\"},{\"name\":\"dispatchTouchEvent\"}],\"events\":[]},"
           "{\"domain\":\"DOM\",\"commands\":[{\"name\":\"getDocument\"},{\"name\":\"querySelector\"},{\"name\":\"querySelectorAll\"},{\"name\":\"getOuterHTML\"},{\"name\":\"resolveNode\"},{\"name\":\"describeNode\"},{\"name\":\"getBoxModel\"},{\"name\":\"focus\"},{\"name\":\"requestNode\"}],\"events\":[]},"
           "{\"domain\":\"Storage\",\"commands\":[{\"name\":\"getCookies\"},{\"name\":\"setCookies\"},{\"name\":\"clearCookies\"},{\"name\":\"clearDataForOrigin\"}],\"events\":[]},"
           "{\"domain\":\"Emulation\",\"commands\":[{\"name\":\"setDeviceMetricsOverride\"},{\"name\":\"clearDeviceMetricsOverride\"},{\"name\":\"setUserAgentOverride\"},{\"name\":\"setTouchEmulationEnabled\"},{\"name\":\"setGeolocationOverride\"},{\"name\":\"setTimezoneOverride\"},{\"name\":\"setLocaleOverride\"},{\"name\":\"setEmulatedMedia\"}],\"events\":[]},"
           "{\"domain\":\"HeapProfiler\",\"commands\":[{\"name\":\"collectGarbage\"}],\"events\":[]},"
           "{\"domain\":\"Memory\",\"commands\":[{\"name\":\"simulatePressureNotification\"}],\"events\":[]}"
           "]}";
}

static volatile sig_atomic_t got_term;
static void on_term(int s) { (void)s; got_term = 1; ne_quit = 1; }

static void usage(void) {
    fputs("usage: slimium-native [--remote-debugging-port=N] [--user-data-dir=DIR] [URL]\n"
          "  A no-render automation engine (C11 + QuickJS-ng) speaking a Chrome DevTools Protocol subset.\n"
          "  Chromium switches it does not know are accepted and ignored, so it can stand in for chromium.\n"
          "  Env: SLIM_NATIVE_UA (User-Agent), SLIM_NATIVE_JS_BUDGET_MS (max ms per JS task, default 30000),\n"
          "       SLIM_NATIVE_LIBSSL (libssl path), SLIM_NATIVE_INSECURE=1 (skip certificate checks).\n", stderr);
}

int main(int argc, char **argv) {
    int port = 9222;
    const char *url = "about:blank";
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strncmp(a, "--remote-debugging-port=", 24)) port = atoi(a + 24);
        else if (!strcmp(a, "--remote-debugging-port") && i + 1 < argc) port = atoi(argv[++i]);
        else if (!strncmp(a, "--user-data-dir=", 16)) ne_udd = xstrdup(a + 16);
        else if (!strcmp(a, "--user-data-dir") && i + 1 < argc) ne_udd = xstrdup(argv[++i]);
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { usage(); return 0; }
        else if (!strcmp(a, "--version")) { printf("%s (QuickJS-ng 0.18.0)\n", NE_PRODUCT); return 0; }
        else if (a[0] != '-') url = a;
    }
    if (ne_udd) mkdir_p(ne_udd, 0700);
#ifdef __GLIBC__
    /* big transient buffers (scripts, responses) come from mmap and go back to the kernel on free */
    mallopt(M_MMAP_THRESHOLD, 64 * 1024);
    mallopt(M_TRIM_THRESHOLD, 256 * 1024);
    mallopt(M_ARENA_MAX, 1);
#endif
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa; memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_term;
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    js_runtime_init();
    js_gc_start();
    if (cdp_listen(port)) { fprintf(stderr, "slimium-native: cannot listen on 127.0.0.1:%d: %s\n", port, strerror(errno)); return 1; }
    fprintf(stderr, "\nDevTools listening on ws://127.0.0.1:%d/devtools/browser\n", ne_port);
    page_t *p = page_new("", "about:blank");
    if (strcmp(url, "about:blank")) page_navigate(p, url, "GET", NULL, 0, NULL, 0);
    while (!ne_quit) if (loop_run_once(-1) < 0 && errno != EINTR) break;
    while (ne_pages) page_close(ne_pages);
    jar_save(page_jar(NULL));
    return 0;
}
