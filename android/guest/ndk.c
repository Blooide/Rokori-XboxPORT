// Android's NDK functions the engine uses: event loops, assets, screen facts, the window. Media codecs report failure.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include "rx.h"
#define X __attribute__((visibility("default")))
static void note(const char *s) { rx_syscall(RX_LOG, 5, (long)"ndk", (long)s, 0, 0, 0); }

// ---- ALooper: one per thread, over epoll ----
typedef int (*looper_cb)(int fd, int events, void *data);
struct reg { struct reg *next; int fd, ident; looper_cb cb; void *data; };
struct looper { int refs, ep, wake; pthread_mutex_t m; struct reg *regs; int idle; };
static pthread_key_t lkey; static pthread_once_t lonce;
X void ALooper_release(struct looper *l) { if (l && __atomic_sub_fetch(&l->refs, 1, 5) == 0) { close(l->ep); close(l->wake); for (struct reg *r = l->regs, *n; r; r = n) { n = r->next; free(r); } free(l); } }
static void lkey_make(void) { pthread_key_create(&lkey, (void (*)(void *))ALooper_release); }
X struct looper *ALooper_forThread(void) { pthread_once(&lonce, lkey_make); return pthread_getspecific(lkey); }
X struct looper *ALooper_prepare(int opts) {
    struct looper *l = ALooper_forThread(); if (l) return l;
    l = calloc(1, sizeof *l); if (!l) return 0;
    l->refs = 1; l->ep = epoll_create1(0); l->wake = eventfd(0, EFD_NONBLOCK); struct epoll_event e = {EPOLLIN, {.fd = l->wake}}; epoll_ctl(l->ep, EPOLL_CTL_ADD, l->wake, &e); pthread_setspecific(lkey, l); return l;
}
X void ALooper_acquire(struct looper *l) { if (l) __atomic_add_fetch(&l->refs, 1, 5); }
X void ALooper_wake(struct looper *l) { uint64_t v = 1; if (l) write(l->wake, &v, 8); }
X int ALooper_removeFd(struct looper *l, int fd) {
    if (!l) return -1; int found = 0; pthread_mutex_lock(&l->m);
    for (struct reg **p = &l->regs; *p; p = &(*p)->next) if ((*p)->fd == fd) { struct reg *r = *p; *p = r->next; free(r); found = 1; break; }
    pthread_mutex_unlock(&l->m); if (found) epoll_ctl(l->ep, EPOLL_CTL_DEL, fd, 0); return found;
}
X int ALooper_addFd(struct looper *l, int fd, int ident, int events, looper_cb cb, void *data) { // looper bits: 1 input, 2 output, 4 error, 8 hang-up
    if (!l) return -1; ALooper_removeFd(l, fd); struct reg *r = malloc(sizeof *r); if (!r) return -1;
    pthread_mutex_lock(&l->m); *r = (struct reg){l->regs, fd, cb ? -2 : ident, cb, data}; l->regs = r; pthread_mutex_unlock(&l->m);
    struct epoll_event e = {(events & 1 ? EPOLLIN : 0) | (events & 2 ? EPOLLOUT : 0), {.fd = fd}}; if (!epoll_ctl(l->ep, EPOLL_CTL_ADD, fd, &e)) return 1; ALooper_removeFd(l, fd); return -1;
}
X int ALooper_pollOnce(int ms, int *ofd, int *oev, void **odata) {
    struct looper *l = ALooper_forThread(); if (!l) return -4;
    if (ofd) *ofd = 0; if (oev) *oev = 0; if (odata) *odata = 0;
    // The engine's activity loop polls without waiting, millions of times a second, once it is running. Each poll takes the lock that all
    // pipes, events and sockets share. So from the second empty poll in a row, rest up to 2 ms; anything that arrives still ends it at once.
    if (ms == 0 && l->idle) ms = 2;
    struct epoll_event e[16]; int n = epoll_wait(l->ep, e, 16, ms); l->idle = !n; if (n < 0) return errno == EINTR ? -1 : -4; if (!n) return -3; int res = -1;
    for (int i = 0; i < n; ++i) {
        int fd = e[i].data.fd, ev = (e[i].events & EPOLLIN ? 1 : 0) | (e[i].events & EPOLLOUT ? 2 : 0) | (e[i].events & EPOLLERR ? 4 : 0) | (e[i].events & EPOLLHUP ? 8 : 0);
        if (fd == l->wake) { uint64_t v; read(fd, &v, 8); continue; }
        struct reg r = {0}; pthread_mutex_lock(&l->m); for (struct reg *q = l->regs; q; q = q->next) if (q->fd == fd) { r = *q; break; } pthread_mutex_unlock(&l->m);
        if (!r.fd && !r.cb) continue;
        if (r.cb) { if (!r.cb(fd, ev, r.data)) ALooper_removeFd(l, fd); res = -2; } else if (res < 0) { res = r.ident; if (ofd) *ofd = fd; if (oev) *oev = ev; if (odata) *odata = r.data; }
    }
    return res;
}

// ---- assets: the app unpacks the APK's assets folder to /data/assets first ----
struct asset { void *map; size_t size; int fd; };
X void *AAssetManager_fromJava(void *env, void *obj) { static int one; return &one; }
X struct asset *AAssetManager_open(void *m, const char *name, int mode) {
    char p[1024]; if (!name || snprintf(p, sizeof p, "/data/assets/%s", name) >= (int)sizeof p) return 0;
    int fd = open(p, O_RDONLY | O_CLOEXEC); if (fd < 0) return 0; struct stat s; if (fstat(fd, &s) || !S_ISREG(s.st_mode)) { close(fd); return 0; }
    struct asset *a = calloc(1, sizeof *a); if (!a) { close(fd); return 0; } a->fd = fd; a->size = s.st_size; return a;
}
X const void *AAsset_getBuffer(struct asset *a) { if (!a) return 0; if (!a->map && a->size) { void *p = mmap(0, a->size, PROT_READ, MAP_PRIVATE, a->fd, 0); if (p != MAP_FAILED) a->map = p; } return a->map ? a->map : a->size ? 0 : ""; }
X long AAsset_getLength(struct asset *a) { return a ? a->size : 0; }
X int AAsset_openFileDescriptor(struct asset *a, long *start, long *len) { if (!a) return -1; *start = 0; *len = a->size; return fcntl(a->fd, F_DUPFD_CLOEXEC, 0); }
X void AAsset_close(struct asset *a) { if (a) { if (a->map) munmap(a->map, a->size); close(a->fd); free(a); } }

// ---- screen facts and the window ----
static int scr_w = 1920, scr_h = 1080;
X void bx_app_set_screen(int w, int h) { scr_w = w; scr_h = h; }
X void *AConfiguration_new(void) { return calloc(1, 16); } X void AConfiguration_delete(void *c) { free(c); } X void AConfiguration_fromAssetManager(void *c, void *m) {}
X void AConfiguration_getLanguage(void *c, char *o) { o[0] = 'e'; o[1] = 'n'; } X void AConfiguration_getCountry(void *c, char *o) { o[0] = 'U'; o[1] = 'S'; }
X int AConfiguration_getScreenWidthDp(void *c) { return scr_w; } X int AConfiguration_getScreenHeightDp(void *c) { return scr_h; }
X int AConfiguration_getScreenSize(void *c) { return 4; /* extra large */ } X int AConfiguration_getNavHidden(void *c) { return 1; }
static int the_window;
X void *ANativeWindow_fromSurface(void *env, void *surface) { return surface ? &the_window : 0; }
X void ANativeWindow_acquire(void *w) {} X void ANativeWindow_release(void *w) {} X int ANativeWindow_getWidth(void *w) { return scr_w; } X int ANativeWindow_getHeight(void *w) { return scr_h; }

// ---- video encoding and decoding: none on this host. AMEDIA_ERROR_UNSUPPORTED is -10002 ----
#define NONE(n) X long n() { note(#n ": no media codecs on this host"); return 0; }
#define FAIL(n) X int n() { return -10002; }
NONE(AMediaCodec_createDecoderByType) NONE(AMediaCodec_createEncoderByType) NONE(AMediaFormat_new)
FAIL(AMediaCodec_configure) FAIL(AMediaCodec_delete) FAIL(AMediaCodec_flush) FAIL(AMediaCodec_queueInputBuffer) FAIL(AMediaCodec_releaseOutputBuffer) FAIL(AMediaCodec_start) FAIL(AMediaCodec_stop) FAIL(AMediaFormat_delete)
X long AMediaCodec_dequeueInputBuffer() { return -1; } X long AMediaCodec_dequeueOutputBuffer() { return -1; } X void *AMediaCodec_getInputBuffer() { return 0; } X void *AMediaCodec_getOutputBuffer() { return 0; } X void *AMediaCodec_getOutputFormat() { return 0; }
X int AMediaFormat_getBuffer() { return 0; } X int AMediaFormat_getInt32() { return 0; } X void AMediaFormat_setBuffer() {} X void AMediaFormat_setFloat() {} X void AMediaFormat_setInt32() {} X void AMediaFormat_setString() {} X const char *AMediaFormat_toString() { return ""; }
