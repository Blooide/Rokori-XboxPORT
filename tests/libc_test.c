// Runs inside the Android C library on the host layer. t_run returns the number of failures.
#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <semaphore.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/stat.h>
#include <sys/timerfd.h>
#include <time.h>
#include <unistd.h>
int __android_log_print(int, const char *, const char *, ...); int __cxa_thread_atexit_impl(void (*)(void *), void *, void *); extern char __sF[3][152];
static int bad; static void ck(int ok, const char *w) { if (!ok) ++bad; __android_log_print(ok ? 4 : 6, "test", "%s %s", ok ? "PASS" : "FAIL", w); }
static double since(struct timespec a) { struct timespec b; clock_gettime(CLOCK_MONOTONIC, &b); return (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6; }

static union { int w[10]; pthread_mutex_t m; } rec = {{0x4000}}; // Android's static recursive initialiser
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t cv = PTHREAD_COND_INITIALIZER; static long total, nested; static int turn; static pthread_key_t key; static int dtors, objs; static sem_t sem;
static void key_done(void *p) { __atomic_fetch_add(&dtors, 1, 5); } static void obj_done(void *p) { __atomic_fetch_add(&objs, 1, 5); }
static void *adder(void *p) {
    long id = (long)p; volatile char big[200000]; big[0] = big[199999] = 1; pthread_setspecific(key, big); __cxa_thread_atexit_impl(obj_done, p, 0); errno = 100 + id;
    for (int i = 0; i < 20000; ++i) { pthread_mutex_lock(&mu); ++total; pthread_mutex_unlock(&mu); }
    pthread_mutex_lock(&rec.m); pthread_mutex_lock(&rec.m); ++nested; pthread_mutex_unlock(&rec.m); pthread_mutex_unlock(&rec.m);
    pthread_mutex_lock(&mu); while (turn != id) pthread_cond_wait(&cv, &mu); ++turn; pthread_cond_broadcast(&cv); pthread_mutex_unlock(&mu);
    sem_post(&sem); if (id & 1) pthread_exit((void *)(errno == 100 + id ? id : -1)); return (void *)(errno == 100 + id ? id : -1);
}
// Pairs of threads hand a turn to and fro, half of the waits short enough to time out on the way. A lost wake-up shows as a wait of a second.
static pthread_mutex_t pp_m[4]; static pthread_cond_t pp_c[4]; static int pp_turn[4];
static void *pingpong(void *p) {
    long id = (long)p, k = id / 2, me = id % 2, good = 0; if (0) return 0;
    for (int i = 0; i < 400; ++i) { pthread_mutex_lock(&pp_m[k]); struct timespec b; clock_gettime(CLOCK_REALTIME, &b); int bad = 0; while (pp_turn[k] % 2 != me) { struct timespec e; clock_gettime(CLOCK_REALTIME, &e); if ((e.tv_sec - b.tv_sec) * 1000 + (e.tv_nsec - b.tv_nsec) / 1000000 > 1000) { bad = 1; break; } e.tv_nsec += i % 2 ? 300000 : 900000000; if (e.tv_nsec >= 1000000000) { e.tv_nsec -= 1000000000; ++e.tv_sec; } pthread_cond_timedwait(&pp_c[k], &pp_m[k], &e); } if (!bad) { ++pp_turn[k]; ++good; } pthread_cond_signal(&pp_c[k]); pthread_mutex_unlock(&pp_m[k]); if (bad) break; }
    return (void *)good;
}

static void *late(void *p) { struct timespec t = {0, 20000000}; nanosleep(&t, 0); uint64_t v = 7; write((int)(long)p, &v, 8); return 0; }

// What a game with voice chat does to the network code: many threads wait, each for connections of its own, while small packets come in for one of them and
// other threads signal each other. How late do the packets arrive, and what do they cost?
static volatile int nw_stop, nw_ready; static int nw_port; static double nw_late[4096]; static volatile int nw_got; static volatile long nw_beats;
static double nw_now(void) { struct timespec a; clock_gettime(CLOCK_MONOTONIC, &a); return a.tv_sec * 1e3 + a.tv_nsec / 1e6; }
static int nw_udp(int *port) { struct sockaddr_in a = {AF_INET, 0, {htonl(INADDR_LOOPBACK)}}; socklen_t l = sizeof a; int s = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0); bind(s, (void *)&a, sizeof a); getsockname(s, (void *)&a, &l); if (port) *port = ntohs(a.sin_port); return s; }
static void *nw_idle(void *p) { // waits for four connections that stay silent, and now and then for a signal
    int ep = epoll_create1(0), s[4], ev = eventfd(0, EFD_NONBLOCK); struct epoll_event e = {EPOLLIN, {.u64 = 9}}, got[8]; for (int i = 0; i < 4; ++i) { s[i] = nw_udp(0); epoll_ctl(ep, EPOLL_CTL_ADD, s[i], &e); } epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e); __sync_fetch_and_add(&nw_ready, 1);
    while (!nw_stop) epoll_wait(ep, got, 8, 50); for (int i = 0; i < 4; ++i) close(s[i]); close(ev); close(ep); return 0;
}
static void *nw_pair(void *p) { // two threads that wake each other in turn, as the engine's do with messages
    int *q = p; uint64_t v = 1; struct pollfd w = {q[0], POLLIN}; while (!nw_stop) { if (poll(&w, 1, 50) > 0 && read(q[0], &v, 8) == 8) { __sync_fetch_and_add(&nw_beats, 1); usleep(500); v = 1; write(q[1], &v, 8); } } return 0;
}
static void *nw_voice(void *p) { int s = nw_udp(&nw_port), ep = epoll_create1(0); struct epoll_event e = {EPOLLIN, {.u64 = 1}}, got[4]; epoll_ctl(ep, EPOLL_CTL_ADD, s, &e); __sync_fetch_and_add(&nw_ready, 1); double b[32]; while (!nw_stop) { if (epoll_wait(ep, got, 4, 50) <= 0) continue; while (recv(s, b, sizeof b, 0) > 0) { if (nw_got < 4096) nw_late[nw_got] = nw_now() - b[0]; ++nw_got; } } close(s); close(ep); return 0; }
static int nw_less(const void *a, const void *b) { double x = *(const double *)a, y = *(const double *)b; return x < y ? -1 : x > y; }
// A voice connection as WebRTC makes it: first without an answer, then through a relay, as on the console. Only by host_test, which makes the patience short
// (0.5 s). Whatever happens to it, the list of connections must stay as it was: shown before the engine is loaded, hidden after.
#include <ifaddrs.h>
static int listed(void) { struct ifaddrs *a = 0; int r = !getifaddrs(&a) && a; if (r) freeifaddrs(a); return r; }
__attribute__((visibility("default"))) int t_voice(int hidden) {
    int bad = 0; struct sockaddr_in me = {AF_INET}, you = {AF_INET}; socklen_t n = sizeof me; me.sin_addr.s_addr = you.sin_addr.s_addr = htonl(INADDR_LOOPBACK); int a = socket(AF_INET, SOCK_DGRAM, 0), b = socket(AF_INET, SOCK_DGRAM, 0); bind(a, (void *)&me, sizeof me); bind(b, (void *)&you, sizeof you); getsockname(a, (void *)&me, &n); getsockname(b, (void *)&you, &n);
    unsigned char q[20] = {0, 1, 0, 0, 0x21, 0x12, 0xA4, 0x42}, in[2000], keys[64] = {64, 1, 0, 60, 22, 254, 253}, sound[94] = {64, 1, 0, 90, 128, 111}; bad |= listed() == hidden; for (int i = 0; i < 8; ++i) { sendto(a, q, 20, 0, (void *)&you, sizeof you); usleep(100000); } bad |= (listed() == hidden) << 1;
    usleep(700000); q[1] = 3; sendto(a, q, 20, 0, (void *)&you, sizeof you); q[0] = 1; sendto(b, q, 20, 0, (void *)&me, sizeof me); recv(a, in, sizeof in, 0); bad |= (in[0] != 1) << 2; sendto(a, keys, 64, 0, (void *)&you, sizeof you); sendto(b, keys, 64, 0, (void *)&me, sizeof me); recv(a, in, sizeof in, 0);
    for (int i = 0; i < 40; ++i) { sendto(a, sound, 94, 0, (void *)&you, sizeof you); sendto(b, sound, 94, 0, (void *)&me, sizeof me); recv(a, in, sizeof in, 0); usleep(50000); } bad |= (listed() == hidden) << 3; close(a); close(b); return bad; }
#include <net/if.h>
#include <sys/ioctl.h>
static void connections(void) {
    struct ifaddrs *all = 0; int four = 0, six = 0, up = 0, home = 0, named = 1; ck(!getifaddrs(&all), "list of network connections"); for (struct ifaddrs *i = all; i; i = i->ifa_next) { if (!i->ifa_addr) continue; int f = i->ifa_addr->sa_family; if (f != AF_INET && f != AF_INET6) continue; f == AF_INET ? ++four : ++six; up += !!(i->ifa_flags & IFF_UP); named &= i->ifa_name && *i->ifa_name; if (f == AF_INET && ((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK)) { ++home; ck(i->ifa_netmask && ((struct sockaddr_in *)i->ifa_netmask)->sin_addr.s_addr == htonl(0xFF000000u) && (i->ifa_flags & IFF_LOOPBACK), "the loopback's mask and flags"); } } if (all) freeifaddrs(all);
    ck(four > 0 && up == four + six && named, "addresses with names, all up"); int fd = socket(AF_NETLINK, SOCK_RAW, 0), got = 0, done = 0, right = 1; struct { unsigned len; unsigned short type, flags; unsigned seq, pid; unsigned char family, prefix, f, scope; unsigned index; } q = {24, 22, 0x101, 7, 0}; ck(fd >= 0 && send(fd, &q, 24, 0) == 24, "netlink question");
    char b[1024]; for (int k = 0; k < 40 && !done; ++k) { int n = (int)recv(fd, b, sizeof b, 0); if (n <= 0) break; for (int at = 0; at + 16 <= n;) { unsigned len; unsigned short type; memcpy(&len, b + at, 4); memcpy(&type, b + at + 4, 2); if (len < 16 || at + (int)len > n) { right = 0; break; } if (type == 3) { done = 1; break; } if (type == 20) { int index; memcpy(&index, b + at + 20, 4); struct ifreq r; memset(&r, 0, sizeof r); int s = socket(AF_INET, SOCK_DGRAM, 0); ++got; right &= if_indextoname(index, r.ifr_name) != 0 && !ioctl(s, SIOCGIFFLAGS, &r) && (r.ifr_flags & IFF_UP) && if_nametoindex(r.ifr_name) == (unsigned)index; close(s); } at += (len + 3) & ~3u; } }
    ck(done && right && got == four + six, "the same list as WebRTC asks for it"); ck(recv(fd, b, sizeof b, 0) == -1 && errno == EAGAIN, "netlink has no more to say"); close(fd); (void)home;
}
static void network(void) {
    enum { IDLE = 14, N = 1000 }; pthread_t th[IDLE + 3]; int q[2] = {eventfd(1, EFD_NONBLOCK), eventfd(0, EFD_NONBLOCK)}, r[2] = {q[1], q[0]}; for (int i = 0; i < IDLE; ++i) pthread_create(&th[i], 0, nw_idle, 0); pthread_create(&th[IDLE], 0, nw_voice, 0); pthread_create(&th[IDLE + 1], 0, nw_pair, q); pthread_create(&th[IDLE + 2], 0, nw_pair, r);
    while (nw_ready < IDLE + 1) usleep(1000); struct sockaddr_in a = {AF_INET, htons(nw_port), {htonl(INADDR_LOOPBACK)}}; int s = nw_udp(0); struct timespec c0, c1; clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c0); long beats = nw_beats; double t0 = nw_now();
    for (int i = 0; i < N; ++i) { double b[32] = {nw_now()}; sendto(s, b, sizeof b, 0, (void *)&a, sizeof a); usleep(1000); } double t1 = nw_now(); clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &c1); beats = nw_beats - beats; usleep(50000); nw_stop = 1; for (int i = 0; i < IDLE + 3; ++i) pthread_join(th[i], 0); close(s); close(q[0]); close(q[1]);
    int n = nw_got < 4096 ? nw_got : 4096; qsort(nw_late, n, sizeof *nw_late, nw_less); char m[200]; double cpu = (c1.tv_sec - c0.tv_sec) * 1e3 + (c1.tv_nsec - c0.tv_nsec) / 1e6; ck(nw_got >= N - 5, "packets among many waiting threads");
    snprintf(m, sizeof m, "%d of %d packets: usually %.2f ms on the way, 1%% later than %.2f, latest %.2f; %ld signals; the processor was busy %.0f%% of %.0f ms", nw_got, N, n ? nw_late[n / 2] : 0, n ? nw_late[n * 99 / 100] : 0, n ? nw_late[n - 1] : 0, beats, cpu * 100 / (t1 - t0), t1 - t0); __android_log_print(4, "test", "%s", m);
}

// Memory as the engine's allocator uses it: six threads, each with its own part of one large piece, change what may be done with pages, give them back, map
// them anew and unmap them in any order, while a note of what each page must hold is kept beside it.
enum { MM = 4096, MMT = 6 }; static unsigned char *mm; static volatile int mm_bad; static int mm_rounds = 400; static struct { unsigned char may, id; } mm_is[MM * MMT];
static void *mm_run(void *p) {
    const int t = (int)(long)p; unsigned r = 12345 + 777 * t; unsigned char *base = mm + (size_t)t * MM * 4096; typeof(&mm_is[0]) is = mm_is + t * MM;
    #define RND (r ^= r << 13, r ^= r >> 17, r ^= r << 5)
    for (int k = 0; k < mm_rounds; ++k) {
        int from = RND % MM, n = RND % 10 < 8 ? 1 + RND % 32 : 1 + RND % 400, what = RND % 16; if (from + n > MM) n = MM - from; unsigned char *a = base + (size_t)from * 4096; const size_t size = (size_t)n * 4096; int bad = 0;
        for (int i = from; i < from + n; ++i) if (is[i].may) { const unsigned long *w = (const unsigned long *)(base + (size_t)i * 4096), want = is[i].id * 0x0101010101010101ul; bad |= w[0] != want || w[511] != want || w[RND % 512] != want; }
        if (what < 5) { bad |= mprotect(a, size, PROT_READ | PROT_WRITE); for (int i = from; i < from + n; ++i) { is[i].may = 3; if (RND % 3) { is[i].id = RND; memset(base + (size_t)i * 4096, is[i].id, 4096); } } }
        else if (what < 12) { bad |= madvise(a, size, MADV_DONTNEED); for (int i = from; i < from + n; ++i) is[i].id = 0; }
        else if (what < 13) { bad |= mprotect(a, size, PROT_READ); for (int i = from; i < from + n; ++i) is[i].may = 1; }
        else if (what < 14) { bad |= mprotect(a, size, PROT_NONE); for (int i = from; i < from + n; ++i) is[i].may = 0; }
        else { const int none = what == 14; if (none) bad |= munmap(a, size); bad |= mmap(a, size, none ? PROT_NONE : PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) != a; for (int i = from; i < from + n; ++i) is[i].may = none ? 0 : 3, is[i].id = 0; }
        if (!(k % 8)) { unsigned char *o = mmap(0, 65536 * (1 + RND % 4), PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); if (o == MAP_FAILED) bad = 1; else { bad |= o[65535]; memset(o, 1, 65536); bad |= munmap(o, 65536); } } /* and pieces of their own, sometimes with a rest left over */
        if (bad) { ++mm_bad; return 0; }
    } return 0;
}
static void memory_model(void);
__attribute__((visibility("default"))) int t_memory(int rounds) {
    if (!rounds) { // as when a big game is left: a gigabyte in one piece, given back 64 KB at a time
        const size_t all = 1ul << 30; unsigned char *m = mmap(0, all, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); for (size_t i = 0; i < all; i += 4096) m[i] = 1; struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); int n = 0; for (size_t i = 0; i < all; i += 131072) n += !madvise(m + i, 65536, MADV_DONTNEED); const double ms = since(t); int k = 0; for (size_t i = 0; i < all; i += 65536) k += m[i] == !!(i & 65536); __android_log_print(4, "test", "a gigabyte: %d pieces given back in %.0f ms, %d of 16384 right", n, ms, k); munmap(m, all); return 0; }
    mm_rounds = rounds; memory_model(); return bad;
} // a long run of it, on the test machine only
static void memory_model(void) {
    memset(mm_is, 0, sizeof mm_is); const size_t size = (size_t)MM * MMT * 4096; mm = mmap(0, size, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0); if (mm == MAP_FAILED) { ck(0, "memory in every order: no room"); return; }
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); pthread_t th[MMT]; for (long i = 0; i < MMT; ++i) pthread_create(&th[i], 0, mm_run, (void *)i); for (int i = 0; i < MMT; ++i) pthread_join(th[i], 0); ck(!mm_bad, "memory in every order, by six threads"); __android_log_print(4, "test", "%d changes took %.0f ms", mm_rounds * MMT, since(t)); ck(!munmap(mm, size), "all of it unmapped");
    // two pieces of their own that lie side by side: Windows does nothing for both in one call
    unsigned char *m = mmap(0, 1 << 20, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); munmap(m, 1 << 20); unsigned char *x = mmap(m, 1 << 19, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), *y = mmap(m + (1 << 19), 1 << 19, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (x == m && y == m + (1 << 19)) { int ok = !mprotect(m, 1 << 20, PROT_READ | PROT_WRITE); if (ok) { memset(m, 7, 1 << 20); ok = !madvise(m, 1 << 20, MADV_DONTNEED) && !m[0] && !m[(1 << 19) - 1] && !m[1 << 19] && !m[(1 << 20) - 1] && !mprotect(m, 1 << 20, PROT_READ) && !m[1 << 19] && !munmap(m + 4096, (1 << 20) - 8192) && !m[0] && !m[(1 << 20) - 1]; } ck(ok && !munmap(m, 1 << 20), "two pieces side by side"); }
}
int t_run(void) {
    char b[256]; bad = 0; jmp_buf j;
    snprintf(b, sizeof b, "%d %s %.3f %g %Lf %lld %zu %x %5.1e", -5, "abc", 3.14159, 1e100, 2.5L, 1ll << 60, (size_t)9, 255, 12345.678); ck(!strcmp(b, "-5 abc 3.142 1e+100 2.500000 1152921504606846976 9 ff 1.2e+04"), "printing");
    snprintf(b, sizeof b, "%.17g %.20f", 0.1, 0.1); ck(!strcmp(b, "0.10000000000000001 0.10000000000000000555"), "exact decimal output"); ck(strtod("1.7976931348623157e308", 0) == 1.7976931348623157e308 && strtod("4.9e-324", 0) > 0, "exact decimal input");
    int x; float f; char w[16]; long double q = 0; ck(sscanf("2.5", "%Lf", &q) == 1 && (snprintf(b, sizeof b, "%.2Lf", q), !strcmp(b, "2.50")), "long double"); ck(sscanf("42 2.5 word", "%d %f %15s", &x, &f, w) == 3 && x == 42 && f == 2.5f && !strcmp(w, "word"), "scanning");
    ck(fabs(sin(1) - 0.8414709848078965) < 1e-15 && fabs(pow(2, 0.5) - M_SQRT2) < 1e-15 && lround(2.5) == 3 && fmodf(7, 4) == 3, "maths"); ck(memcmp("abc", "abd", 3) < 0 && !strcasecmp("ABC", "abc") && strstr("hello", "ll"), "strings");
    volatile int hops = 0; int r = setjmp(j); if (r < 3) { ++hops; longjmp(j, r + 1); } ck(hops == 3, "setjmp");
    struct tm tm; time_t tt = 86400 * 365; gmtime_r(&tt, &tm); strftime(b, sizeof b, "%Y-%m-%d", &tm); ck(!strcmp(b, "1971-01-01"), "calendar"); ck(time(0) > 1700000000, "wall clock");
    ck(sysconf(0x27) == 4096 && sysconf(0x61) >= 1 && getenv("HOME"), "system facts");
    // threads
    pthread_t t[12]; pthread_attr_t at; pthread_attr_init(&at); pthread_attr_setstacksize(&at, 512 << 10); pthread_key_create(&key, key_done); sem_init(&sem, 0, 0); long sum = 0; turn = 0; total = nested = 0; dtors = objs = 0; pthread_condattr_t ca; pthread_condattr_init(&ca);
    for (long i = 0; i < 12; ++i) ck(!pthread_create(&t[i], &at, adder, (void *)i), "thread starts"); for (int i = 0; i < 12; ++i) { void *v; pthread_join(t[i], &v); sum += (long)v; sem_wait(&sem); }
    ck(sum == 66, "thread results and errno"); ck(total == 12 * 20000 && nested == 12, "mutexes"); ck(turn == 12, "condition variable"); ck(dtors == 12 && objs == 12, "per-thread clean-up");
    struct timespec s, d = {0, 5000000}; clock_gettime(CLOCK_MONOTONIC, &s); for (int i = 0; i < 20; ++i) nanosleep(&d, 0); double ms = since(s); ck(ms >= 100, "sleep is not short"); __android_log_print(4, "test", "20 sleeps of 5 ms took %.1f ms", ms);
    { // timed waits: frame pacing stands on them
        pthread_mutex_t m3 = PTHREAD_MUTEX_INITIALIZER; pthread_cond_t c3; pthread_condattr_t a3; pthread_condattr_init(&a3); pthread_condattr_setclock(&a3, CLOCK_MONOTONIC); pthread_cond_init(&c3, &a3); double w = 0, wm = 0, p = 0, pm = 0; int out = 0;
        pthread_mutex_lock(&m3); for (int i = 0; i < 20; ++i) { struct timespec b, e; clock_gettime(CLOCK_MONOTONIC, &b); e = b; e.tv_nsec += 5000000; if (e.tv_nsec >= 1000000000) { e.tv_nsec -= 1000000000; ++e.tv_sec; } int r; while (!(r = pthread_cond_timedwait(&c3, &m3, &e))) ; out += r == ETIMEDOUT; double x = since(b); w += x; if (x > wm) wm = x; if (x < 4.99) out = -99; } pthread_mutex_unlock(&m3);
        int fd[2]; pipe(fd); struct pollfd q = {fd[0], POLLIN, 0}; for (int i = 0; i < 20; ++i) { struct timespec b; clock_gettime(CLOCK_MONOTONIC, &b); poll(&q, 1, 5); double x = since(b); p += x; if (x > pm) pm = x; } close(fd[0]); close(fd[1]);
        ck(out == 20, "timed waits end by themselves, never early"); __android_log_print(4, "test", "20 timed waits of 5 ms took %.1f ms, longest %.1f; 20 polls took %.1f ms, longest %.1f", w, wm, p, pm);
        pthread_t th[8]; for (long i = 0; i < 8; ++i) pthread_create(&th[i], 0, pingpong, (void *)i); long good = 0; for (int i = 0; i < 8; ++i) { void *v; pthread_join(th[i], &v); good += (long)v; } ck(good == 8 * 400, "timed waits under load: nothing lost");
    }
    pthread_cond_t c2; pthread_condattr_setclock(&ca, CLOCK_MONOTONIC); pthread_cond_init(&c2, &ca); clock_gettime(CLOCK_MONOTONIC, &s); d = s; d.tv_nsec += 30000000; if (d.tv_nsec > 999999999) { d.tv_nsec -= 1000000000; ++d.tv_sec; }
    pthread_mutex_lock(&mu); r = pthread_cond_timedwait(&c2, &mu, &d); pthread_mutex_unlock(&mu); ck(r == ETIMEDOUT && since(s) >= 29, "timed wait");
    pthread_getattr_np(pthread_self(), &at); void *lo; size_t sz; pthread_attr_getstack(&at, &lo, &sz); ck((char *)&at > (char *)lo && (char *)&at < (char *)lo + sz, "stack bounds");
    // memory
    char *m = mmap(0, 1 << 20, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); ck(m != MAP_FAILED && !mprotect(m + 4096, 8192, PROT_READ | PROT_WRITE), "reserve then commit"); m[4096] = 5; ck(!madvise(m + 4096, 4096, MADV_DONTNEED) && m[4096] == 0, "returned pages read as zero"); m[8192] = 6;
    ck(!munmap(m, 8192) && m[8192] == 6 && !munmap(m + 8192, (1 << 20) - 8192), "partial unmap"); m = mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); memset(m, 1, 65536);
    ck(mmap(m + 4096, 4096, PROT_READ | PROT_WRITE, MAP_FIXED | MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == m + 4096 && !m[4096] && m[8192] == 1, "fixed mapping"); m = mremap(m, 65536, 1 << 20, MREMAP_MAYMOVE); ck(m != MAP_FAILED && m[8192] == 1 && !m[70000], "grow a mapping"); munmap(m, 1 << 20);
    ck(mmap(0, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0) == MAP_FAILED, "writable code is refused"); m = mmap(0, 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); memcpy(m, "\xb8\x2a\0\0\0\xc3", 6); ck(!mprotect(m, 4096, PROT_READ | PROT_EXEC) && ((int (*)(void))m)() == 42, "generated code");
    memory_model(); void *h = malloc(100000); h = realloc(h, 300000); ck(h != 0, "heap"); free(h);
    // files
    mkdir("/data", 0700); mkdir("/data/t", 0700); FILE *o = fopen("/data/t/a:b.txt", "w"); ck(o != 0, "create a file"); if (o) { fprintf(o, "line %d\n", 1); fputs("line 2\n", o); fclose(o); } o = fopen("/data/t/a:b.txt", "a"); if (o) { fputs("line 3\n", o); fclose(o); }
    o = fopen("/data/t/../t/a:b.txt", "r"); int n = 0; if (o) { while (fgets(b, sizeof b, o)) ++n; fseek(o, 5, SEEK_SET); fscanf(o, "%d", &x); fclose(o); } ck(n == 3 && x == 1, "read it back"); struct stat st; ck(!stat("/data/t/a:b.txt", &st) && st.st_size == 21 && S_ISREG(st.st_mode) && st.st_mtime > 1700000000, "file details"); ck(stat("/data/none", &st) == -1 && errno == ENOENT, "missing file");
    int fd = open("/data/t/a:b.txt", O_RDWR); ck(pread(fd, b, 4, 7) == 4 && !memcmp(b, "line", 4) && lseek(fd, 0, SEEK_CUR) == 0 && !ftruncate(fd, 3) && !fstat(fd, &st) && st.st_size == 3, "positioned read, resize"); m = mmap(0, 4096, PROT_READ, MAP_PRIVATE, fd, 0); ck(m != MAP_FAILED && !memcmp(m, "lin\0", 4), "file mapping"); { char w[4] = ""; ftruncate(fd, 5000); char* q = mmap(0, 5000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0); int ok = q != MAP_FAILED; if (ok) { memcpy(q + 4100, "abc", 3); ok = !memcmp(q, "lin\0", 4) && !munmap(q, 5000) && pread(fd, w, 3, 4100) == 3 && !memcmp(w, "abc", 3); } ck(ok, "shared file mapping"); ftruncate(fd, 3); } close(fd);
    ck(!rename("/data/t/a:b.txt", "/data/t/c"), "rename"); DIR *dir = opendir("/data/t"); n = 0; if (dir) { struct dirent *e; while ((e = readdir(dir))) n += !strcmp(e->d_name, "c") ? 10 : 1; closedir(dir); } ck(n == 12, "list a folder"); ck(realpath("/data/../data/t/c", b) && !strcmp(b, "/data/t/c"), "real path"); ck(rmdir("/data/t") == -1 && errno == ENOTEMPTY && !unlink("/data/t/c") && !rmdir("/data/t"), "delete");
    ck(open("/../../../../etc/passwd", O_RDONLY) == -1, "no way out of the app's folder");
    // events
    int p[2]; pipe(p); int ev = eventfd(0, EFD_NONBLOCK), tf = timerfd_create(CLOCK_MONOTONIC, 0), ep = epoll_create1(0); uint64_t v; ck(read(ev, &v, 8) == -1 && errno == EAGAIN, "empty event"); struct epoll_event e = {EPOLLIN, {.u64 = 11}}, got[4]; epoll_ctl(ep, EPOLL_CTL_ADD, ev, &e); e.data.u64 = 22; epoll_ctl(ep, EPOLL_CTL_ADD, tf, &e); e.data.u64 = 33; e.events = EPOLLIN | EPOLLET; epoll_ctl(ep, EPOLL_CTL_ADD, p[0], &e);
    ck(epoll_wait(ep, got, 4, 0) == 0, "nothing ready"); pthread_t th; pthread_create(&th, 0, late, (void *)(long)ev); ck(epoll_wait(ep, got, 4, 2000) == 1 && got[0].data.u64 == 11, "woken by another thread"); pthread_join(th, 0); ck(read(ev, &v, 8) == 8 && v == 7, "event value");
    write(p[1], "xy", 2); ck(epoll_wait(ep, got, 4, 0) == 1 && got[0].data.u64 == 33 && epoll_wait(ep, got, 4, 0) == 0, "edge trigger fires once"); ck(read(p[0], b, 10) == 2, "pipe"); struct itimerspec its = {{0, 0}, {0, 20000000}}; clock_gettime(CLOCK_MONOTONIC, &s); timerfd_settime(tf, 0, &its, 0); ck(epoll_wait(ep, got, 4, 2000) == 1 && got[0].data.u64 == 22 && since(s) >= 19, "timer"); read(tf, &v, 8);
    { // network, on this machine only
        int l = socket(AF_INET, SOCK_STREAM, 0), one = 1; struct sockaddr_in sa = {AF_INET, 0, {htonl(INADDR_LOOPBACK)}}; socklen_t sl = sizeof sa; setsockopt(l, SOL_SOCKET, SO_REUSEADDR, &one, 4); ck(l >= 0 && !bind(l, (void *)&sa, sl) && !listen(l, 4) && !getsockname(l, (void *)&sa, &sl) && sa.sin_port, "listening socket");
        int k = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0); int cr = connect(k, (void *)&sa, sl); struct pollfd q = {k, POLLOUT}; ck((cr == 0 || errno == EINPROGRESS) && poll(&q, 1, 3000) == 1 && (q.revents & POLLOUT), "connect without blocking"); int er = 1; sl = 4; getsockopt(k, SOL_SOCKET, SO_ERROR, &er, &sl); ck(!er, "connect result");
        int s2 = accept(l, 0, 0); ck(s2 >= 0 && send(s2, "hello", 5, MSG_NOSIGNAL) == 5, "accept and send"); e.events = EPOLLIN; e.data.u64 = 44; epoll_ctl(ep, EPOLL_CTL_ADD, k, &e); ck(epoll_wait(ep, got, 4, 3000) == 1 && got[0].data.u64 == 44 && recv(k, b, 9, 0) == 5 && !memcmp(b, "hello", 5), "receive through epoll"); ck(recv(k, b, 9, 0) == -1 && errno == EAGAIN, "nothing more to receive");
        close(s2); ck(epoll_wait(ep, got, 4, 3000) == 1 && recv(k, b, 9, 0) == 0, "other side closed"); epoll_ctl(ep, EPOLL_CTL_DEL, k, 0); close(k); close(l);
        k = socket(AF_INET, SOCK_STREAM, 0); sa.sin_port = htons(1); ck(connect(k, (void *)&sa, sizeof sa) == -1 && errno == ECONNREFUSED, "refused connection"); close(k);
        int u = socket(AF_INET, SOCK_DGRAM, 0), u2 = socket(AF_INET, SOCK_DGRAM, 0); sa.sin_port = 0; bind(u, (void *)&sa, sizeof sa); sl = sizeof sa; getsockname(u, (void *)&sa, &sl); sendto(u2, "dg", 2, 0, (void *)&sa, sl); ck(recvfrom(u, b, 9, 0, (void *)&sa, &sl) == 2 && sa.sin_family == AF_INET && sa.sin_port, "datagrams"); close(u); close(u2);
        int sp[2]; ck(!socketpair(AF_UNIX, SOCK_STREAM, 0, sp) && write(sp[0], "z", 1) == 1 && read(sp[1], b, 1) == 1 && b[0] == 'z', "socket pair"); close(sp[0]); close(sp[1]); void *ai = 0; ck(!getaddrinfo("localhost", "80", 0, (void *)&ai) && ai, "name lookup");
    }
    struct pollfd pf[2] = {{p[0], POLLIN}, {p[1], POLLOUT}}; ck(poll(pf, 2, 0) == 1 && pf[1].revents == POLLOUT, "poll"); close(p[1]); ck(poll(pf, 1, 0) == 1 && (pf[0].revents & POLLHUP) && read(p[0], b, 4) == 0, "closed pipe"); fprintf((FILE *)__sF[2], "written through the old stderr\n"); ck(fork() == -1, "no new processes"); connections(); network(); return bad;
}

#include "net_diff.h"
static void nd_say(const char *s) { __android_log_print(4, "diff", "%s", s); }
__attribute__((visibility("default"))) void t_diff(int seed, int steps) { net_diff((unsigned)seed, steps, nd_say); }
