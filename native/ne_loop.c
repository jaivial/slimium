/* One poll(2) loop: fd watches and one-shot timers. */
#include "ne.h"
#include <errno.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct { int fd; short ev; ne_io_cb cb; void *ud; } watch_t;
typedef struct { long h; long long due; ne_timer_cb cb; void *ud; long id; } tmr_t;

static watch_t *W; static int nw, cw;
static tmr_t *T; static int nt, ct;
static long next_h = 1;
int ne_quit;

long long ne_now_ms(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
double ne_now_hr(void) {
    struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

void loop_watch(int fd, short events, ne_io_cb cb, void *ud) {
    for (int i = 0; i < nw; i++)
        if (W[i].fd == fd) { W[i].ev = events; W[i].cb = cb; W[i].ud = ud; return; }
    if (nw == cw) { cw = cw ? cw * 2 : 16; W = xrealloc(W, sizeof *W * (size_t)cw); }
    W[nw++] = (watch_t){fd, events, cb, ud};
}
void loop_unwatch(int fd) {
    for (int i = 0; i < nw; i++)
        if (W[i].fd == fd) { W[i] = W[--nw]; return; }
}

long loop_timer(int ms, ne_timer_cb cb, void *ud, long id) {
    if (ms < 0) ms = 0;
    if (nt == ct) { ct = ct ? ct * 2 : 32; T = xrealloc(T, sizeof *T * (size_t)ct); }
    long h = next_h++;
    T[nt++] = (tmr_t){h, ne_now_ms() + ms, cb, ud, id};
    return h;
}
void loop_cancel(long h) {
    for (int i = 0; i < nt; i++)
        if (T[i].h == h) { T[i] = T[--nt]; return; }
}
void loop_cancel_ud(void *ud) {
    for (int i = 0; i < nt;)
        if (T[i].ud == ud) T[i] = T[--nt]; else i++;
}

int loop_run_once(int max_ms) {
    long long now = ne_now_ms();
    /* due timers first, earliest first, a bounded batch so I/O is never starved */
    for (int batch = 0; batch < 64; batch++) {
        int bi = -1;
        for (int i = 0; i < nt; i++)
            if (T[i].due <= now && (bi < 0 || T[i].due < T[bi].due || (T[i].due == T[bi].due && T[i].h < T[bi].h))) bi = i;
        if (bi < 0) break;
        tmr_t t = T[bi];
        T[bi] = T[--nt];
        t.cb(t.ud, t.id);
        if (ne_quit) return 0;
    }
    int wait = max_ms;
    now = ne_now_ms();
    for (int i = 0; i < nt; i++) {
        long long d = T[i].due - now;
        if (d < 0) d = 0;
        if (wait < 0 || d < wait) wait = (int)d;
    }
    static struct pollfd *P; static int cp;
    if (cp < nw) { cp = nw + 16; P = xrealloc(P, sizeof *P * (size_t)cp); }
    int n = nw;
    for (int i = 0; i < n; i++) P[i] = (struct pollfd){W[i].fd, W[i].ev, 0};
    int r = poll(P, (nfds_t)n, wait);
    if (r < 0) return errno == EINTR ? 0 : -1;
    for (int i = 0; i < n && r > 0; i++) {
        if (!P[i].revents) continue;
        r--;
        /* the watch may have been removed or replaced by an earlier callback */
        for (int k = 0; k < nw; k++)
            if (W[k].fd == P[i].fd) { watch_t w = W[k]; w.cb(w.ud, w.fd, P[i].revents); break; }
        if (ne_quit) return 0;
    }
    return 0;
}
