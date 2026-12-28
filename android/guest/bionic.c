// Differences between musl and Android's C library ("bionic"). Names starting with bx_ take priority over musl's.
#define _GNU_SOURCE
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <link.h>
#include <malloc.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <poll.h>
#include <semaphore.h>
#include <stdarg.h>
#include <string.h>
#include <unistd.h>
#include <wchar.h>
#include <sys/random.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include "stdio_impl.h"
#include "pthread_impl.h"
#include "libc.h"
#include "rx_quad.h"
#include <math.h>

#define X __attribute__((visibility("default")))
long (*rx_host_syscall)(long, long, long, long, long, long, long);
unsigned long rx_tp_offset;

// ---- start-up and threads ----
int __set_thread_area(void *p) { __asm__ volatile("fninit"); return rx_syscall(RX_SET_TP, (long)p, 0, 0, 0, 0, 0); } // fninit: Windows starts threads with 53-bit x87 precision
static int thread_start(int (*fn)(void *), void *arg) { __asm__ volatile("fninit"); pthread_t t = __pthread_self(); rx_syscall(RX_STACK, (long)&t->stack, (long)&t->stack_size, 0, 0, 0, 0); return fn(arg); }
int __clone(int (*fn)(void *), void *stack, int flags, void *arg, ...) {
    va_list ap; va_start(ap, arg); int *ptid = va_arg(ap, int *); void *tp = va_arg(ap, void *); int *ctid = va_arg(ap, int *); va_end(ap);
    if (!(flags & CLONE_THREAD)) return -ENOSYS; // no new processes on Xbox
    long req[7] = {(long)thread_start, (long)fn, (long)arg, (long)tp, (long)ctid, (long)((pthread_t)tp)->stack_size, (long)ptid};
    return rx_syscall(RX_THREAD_CREATE, (long)req, 0, 0, 0, 0, 0);
}
_Noreturn void __unmapself(void *base, size_t size) { __syscall(SYS_munmap, base, size); for (;;) __syscall(SYS_exit, 0); }
void __synccall(void (*f)(void *), void *x) { a_crash(); }

static pthread_t first_thread;
X void rx_init(void **block, void *host_syscall, unsigned long tp_offset) { // block: environment strings, NULL, then auxv pairs
    rx_host_syscall = host_syscall; rx_tp_offset = tp_offset;
    __default_stacksize = 1 << 20; // bionic's default; musl's is 128 KiB
    __init_libc((char **)block, "rokori"); libc.need_locks = 1;
    pthread_t t = first_thread = __pthread_self(); rx_syscall(RX_STACK, (long)&t->stack, (long)&t->stack_size, 0, 0, 0, 0);
}
// Gives a thread made by the host (audio, window) what Android code expects. Returns a handle for rx_detach_thread.
X void *rx_attach_thread(void) {
    unsigned char *mem = __mmap(0, 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANON, -1, 0); if (mem == MAP_FAILED) return 0;
    pthread_t t = __copy_tls(mem); t->self = t; t->map_base = mem; t->map_size = 65536; t->detach_state = DT_DETACHED; t->locale = &libc.global_locale;
    t->robust_list.head = &t->robust_list.head; t->tsd = (void **)(mem + 32768); t->next = t->prev = t;
    __set_thread_area(t); t->tid = __syscall(SYS_gettid); rx_syscall(RX_STACK, (long)&t->stack, (long)&t->stack_size, 0, 0, 0, 0);
    libc.threaded = 1; __tl_lock(); libc.threads_minus_1++; libc.need_locks = 1;
    pthread_t m = first_thread; t->next = m->next; t->prev = m; t->next->prev = t; m->next = t; __tl_unlock();
    return t;
}
X void rx_detach_thread(void *h) {
    pthread_t t = h; __pthread_tsd_run_dtors(); __do_orphaned_stdio_locks();
    __tl_lock(); libc.threads_minus_1--; t->next->prev = t->prev; t->prev->next = t->next; __tl_unlock();
    rx_syscall(RX_SET_TP, 0, 0, 0, 0, 0, 0); __syscall(SYS_munmap, t->map_base, t->map_size);
}
X int *__errno(void) { return __errno_location(); }

// Static initialisers differ: bionic keeps the mutex type in bits 14-15 of the first word.
static inline pthread_mutex_t *mx(pthread_mutex_t *m) { int t = m->_m_type; if (__builtin_expect(t & 0xC000, 0)) a_cas((volatile int *)&m->_m_type, t, t >> 14 & 3); return m; }
X int bx_pthread_mutex_lock(pthread_mutex_t *m) { return pthread_mutex_lock(mx(m)); }
X int bx_pthread_mutex_trylock(pthread_mutex_t *m) { return pthread_mutex_trylock(mx(m)); }
X int bx_pthread_mutex_unlock(pthread_mutex_t *m) { return pthread_mutex_unlock(mx(m)); }
X int bx_pthread_cond_wait(pthread_cond_t *c, pthread_mutex_t *m) { return pthread_cond_wait(c, mx(m)); }
X int bx_pthread_cond_timedwait(pthread_cond_t *c, pthread_mutex_t *m, const struct timespec *t) { return pthread_cond_timedwait(c, mx(m), t); }
X int __register_atfork(void (*a)(void), void (*b)(void), void (*c)(void), void *dso) { return 0; } // fork always fails here, so handlers can never be due

struct tdtor { struct tdtor *next; void (*fn)(void *); void *obj; };
static pthread_key_t tkey; static pthread_once_t tonce;
static void run_tdtors(void *p) { for (struct tdtor *d = p, *n; d; d = n) { n = d->next; d->fn(d->obj); free(d); } }
static void make_tkey(void) { pthread_key_create(&tkey, run_tdtors); }
X int __cxa_thread_atexit_impl(void (*fn)(void *), void *obj, void *dso) {
    pthread_once(&tonce, make_tkey); struct tdtor *d = malloc(sizeof *d); if (!d) return -1;
    *d = (struct tdtor){pthread_getspecific(tkey), fn, obj}; return pthread_setspecific(tkey, d);
}

// ---- signals: bionic's 64-bit sigset_t is 8 bytes and its sigaction is laid out differently ----
struct bsigaction { int flags; void *handler; unsigned long mask; void (*restorer)(void); };
X int bx_sigemptyset(unsigned long *s) { *s = 0; return 0; }
X int bx_sigfillset(unsigned long *s) { *s = ~0ul; return 0; }
X int bx_pthread_sigmask(int how, const unsigned long *s, unsigned long *o) { return -__syscall(SYS_rt_sigprocmask, how, s, o, 8); }
X int bx_sigaction(int sig, const struct bsigaction *a, struct bsigaction *o) {
    struct { void *h; unsigned long flags; void *r; unsigned long mask; } k, ko = {0};
    if (a) { k.h = a->handler; k.flags = a->flags; k.r = 0; k.mask = a->mask; }
    long r = __syscall_ret(__syscall(SYS_rt_sigaction, sig, a ? &k : 0, &ko, 8));
    if (!r && o) *o = (struct bsigaction){ko.flags, ko.h, ko.mask, 0}; return r;
}
X void *bx_signal(int sig, void *h) { struct bsigaction a = {0, h, 0, 0}, o; return bx_sigaction(sig, &a, &o) ? (void *)-1 : o.handler; }

// ---- stdio: older Android code reaches the standard streams through the array __sF ----
X char bx___sF[3][152];
static inline FILE *fm(FILE *f) { unsigned long d = (char *)f - bx___sF[0]; return d >= sizeof bx___sF ? f : d < 152 ? stdin : d < 304 ? stdout : stderr; }
X int bx_fprintf(FILE *f, const char *s, ...) { va_list a; va_start(a, s); int r = vfprintf(fm(f), s, a); va_end(a); return r; }
X int bx_fscanf(FILE *f, const char *s, ...) { va_list a; va_start(a, s); int r = vfscanf(fm(f), s, a); va_end(a); return r; }
X int bx_vfprintf(FILE *f, const char *s, va_list a) { return vfprintf(fm(f), s, a); }
X size_t bx_fwrite(const void *p, size_t s, size_t n, FILE *f) { return fwrite(p, s, n, fm(f)); }
X size_t bx_fread(void *p, size_t s, size_t n, FILE *f) { return fread(p, s, n, fm(f)); }
X int bx_fputs(const char *s, FILE *f) { return fputs(s, fm(f)); }
X int bx_fputc(int c, FILE *f) { return fputc(c, fm(f)); }
X wint_t bx_fputwc(wchar_t c, FILE *f) { return fputwc(c, fm(f)); }
X char *bx_fgets(char *s, int n, FILE *f) { return fgets(s, n, fm(f)); }
X ssize_t bx_pread64(int f, void *p, size_t n, off_t o) { return pread(f, p, n, o); }
X long long bx_strtoll_l(const char *s, char **e, int b, locale_t l) { return strtoll(s, e, b); }
X unsigned long long bx_strtoull_l(const char *s, char **e, int b, locale_t l) { return strtoull(s, e, b); }
X __float128 bx_strtold_l(const char *s, char **e, locale_t l) { return rx_to_quad(strtold(s, e)); }
X __float128 bx_fmal(__float128 a, __float128 b, __float128 c) { return rx_to_quad(fmal(rx_from_quad(a), rx_from_quad(b), rx_from_quad(c))); }
X __float128 bx_powl(__float128 a, __float128 b) { return rx_to_quad(powl(rx_from_quad(a), rx_from_quad(b))); }
X int bx_getc(FILE *f) { return getc(fm(f)); }
X wint_t bx_getwc(FILE *f) { return getwc(fm(f)); }
X int bx_ungetc(int c, FILE *f) { return ungetc(c, fm(f)); }
X wint_t bx_ungetwc(wint_t c, FILE *f) { return ungetwc(c, fm(f)); }
X int bx_fflush(FILE *f) { return fflush(f ? fm(f) : 0); }
X int bx_fileno(FILE *f) { return fileno(fm(f)); }
X int bx_feof(FILE *f) { return feof(fm(f)); }
X int bx_ferror(FILE *f) { return ferror(fm(f)); }
X void bx_clearerr(FILE *f) { clearerr(fm(f)); }
X int bx_fclose(FILE *f) { return fclose(fm(f)); }
X int bx_setvbuf(FILE *f, char *b, int m, size_t n) { return setvbuf(fm(f), b, m, n); }

// ---- compiler-checked variants: stop when a buffer would overflow, as Android does ----
_Noreturn static void overflow(const char *fn) { rx_syscall(RX_LOG, 7, (long)"libc", (long)fn, 0, 0, 0); abort(); }
#define NEED(ok) do { if (__builtin_expect(!(ok), 0)) overflow(__func__); } while (0)
X void *__memcpy_chk(void *d, const void *s, size_t n, size_t dn) { NEED(n <= dn); return memcpy(d, s, n); }
X void *__memmove_chk(void *d, const void *s, size_t n, size_t dn) { NEED(n <= dn); return memmove(d, s, n); }
X void *__memset_chk(void *d, int c, size_t n, size_t dn) { NEED(n <= dn); return memset(d, c, n); }
X char *__strcpy_chk(char *d, const char *s, size_t dn) { NEED(strlen(s) < dn); return strcpy(d, s); }
X char *__strcat_chk(char *d, const char *s, size_t dn) { NEED(strlen(d) + strlen(s) < dn); return strcat(d, s); }
X char *__strncpy_chk(char *d, const char *s, size_t n, size_t dn) { NEED(n <= dn); return strncpy(d, s, n); }
X char *__strncpy_chk2(char *d, const char *s, size_t n, size_t dn, size_t sn) { NEED(n <= dn && strnlen(s, n) <= sn); return strncpy(d, s, n); }
X size_t __strlen_chk(const char *s, size_t n) { size_t l = strlen(s); NEED(l < n); return l; }
X char *__strchr_chk(const char *s, int c, size_t n) { NEED(strlen(s) < n); return strchr(s, c); }
X int __vsnprintf_chk(char *d, size_t n, int f, size_t dn, const char *s, va_list a) { NEED(n <= dn); return vsnprintf(d, n, s, a); }
X int __vsprintf_chk(char *d, int f, size_t dn, const char *s, va_list a) { int r = vsnprintf(d, dn > 0x7fffffff ? 0x7fffffff : dn, s, a); NEED(r < 0 || (size_t)r < dn); return r; }
X size_t __fread_chk(void *p, size_t s, size_t n, FILE *f, size_t dn) { NEED(!s || n <= dn / s); return bx_fread(p, s, n, f); }
X size_t __fwrite_chk(const void *p, size_t s, size_t n, FILE *f, size_t dn) { NEED(!s || n <= dn / s); return bx_fwrite(p, s, n, f); }
X ssize_t __read_chk(int fd, void *p, size_t n, size_t dn) { NEED(n <= dn); return read(fd, p, n); }
X ssize_t __write_chk(int fd, const void *p, size_t n, size_t dn) { NEED(n <= dn); return write(fd, p, n); }
X ssize_t __readlink_chk(const char *f, char *p, size_t n, size_t dn) { NEED(n <= dn); return readlink(f, p, n); }
X ssize_t __sendto_chk(int fd, const void *p, size_t n, size_t dn, int fl, const struct sockaddr *a, socklen_t l) { NEED(n <= dn); return sendto(fd, p, n, fl, a, l); }
X void __FD_SET_chk(int fd, fd_set *s, size_t n) { NEED(fd >= 0 && fd < FD_SETSIZE && n >= sizeof *s); FD_SET(fd, s); }
X void __FD_CLR_chk(int fd, fd_set *s, size_t n) { NEED(fd >= 0 && fd < FD_SETSIZE && n >= sizeof *s); FD_CLR(fd, s); }
X int __FD_ISSET_chk(int fd, const fd_set *s, size_t n) { NEED(fd >= 0 && fd < FD_SETSIZE && n >= sizeof *s); return FD_ISSET(fd, s); }
X int __open_2(const char *p, int f) { NEED(!(f & O_CREAT)); return open(p, f); }
X struct cmsghdr *__cmsg_nxthdr(struct msghdr *m, struct cmsghdr *c) { return CMSG_NXTHDR(m, c); }
X char *__gnu_strerror_r(int e, char *b, size_t n) { strerror_r(e, b, n); return b; }
X _Noreturn void bx___stack_chk_fail(void) { overflow("stack guard failure"); }
X uintptr_t bx___stack_chk_guard; // set by the host to the same value as each thread's guard
X _Noreturn void __assert(const char *f, int l, const char *m) { char b[512]; snprintf(b, sizeof b, "%s:%d: assertion \"%s\" failed", f, l, m); overflow(b); }

// ---- constants and structures that differ ----
X long bx_sysconf(int n) {
    switch (n) { // bionic's numbers
        case 0x00: return sysconf(_SC_ARG_MAX);       case 0x06: return sysconf(_SC_CLK_TCK);
        case 0x0b: return sysconf(_SC_OPEN_MAX);      case 0x27: case 0x28: return 4096;
        case 0x60: return sysconf(_SC_NPROCESSORS_CONF); case 0x61: return sysconf(_SC_NPROCESSORS_ONLN);
        case 0x62: return sysconf(_SC_PHYS_PAGES);    case 0x63: return sysconf(_SC_AVPHYS_PAGES);
    }
    char b[48]; snprintf(b, sizeof b, "sysconf(0x%x) not known", n); rx_syscall(RX_LOG, 5, (long)"libc", (long)b, 0, 0, 0);
    errno = EINVAL; return -1;
}
struct baddrinfo { int flags, family, type, proto; socklen_t len; char *canon; struct sockaddr *addr; struct baddrinfo *next; };
static int eai(int e) { switch (e) { case 0: return 0; case EAI_BADFLAGS: return 3; case EAI_NONAME: return 8; case EAI_AGAIN: return 2; case EAI_FAIL: return 4;
    case EAI_FAMILY: return 5; case EAI_SOCKTYPE: return 10; case EAI_SERVICE: return 9; case EAI_MEMORY: return 6; case EAI_SYSTEM: return 11; case EAI_OVERFLOW: return 14; case EAI_NODATA: return 7; } return 4; }
X void bx_freeaddrinfo(struct baddrinfo *a) { for (struct baddrinfo *n; a; a = n) { n = a->next; free(a->canon); free(a); } }
X int bx_getaddrinfo(const char *h, const char *s, const struct baddrinfo *hint, struct baddrinfo **out) {
    struct addrinfo in = {0}, *r, *p; if (hint) { in.ai_flags = hint->flags & 0x40f; in.ai_family = hint->family; in.ai_socktype = hint->type; in.ai_protocol = hint->proto; }
    // AI_PASSIVE, CANONNAME, NUMERICHOST and ADDRCONFIG match; NUMERICSERV is 8 on Android and 0x400 here
    if (hint) { in.ai_flags = (hint->flags & 7) | (hint->flags & 8 ? AI_NUMERICSERV : 0) | (hint->flags & 0x400 ? AI_ADDRCONFIG : 0) | (hint->flags & 0x800 ? AI_V4MAPPED : 0) | (hint->flags & 0x100 ? AI_ALL : 0); }
    struct baddrinfo *first = 0, **tail = &first; unsigned char rows[16][18]; long n = 1; int numeric = !h || inet_pton(AF_INET, h, rows[0]) == 1 || inet_pton(AF_INET6, h, rows[0]) == 1 || strchr(h, '%');
    if (!numeric) { if (in.ai_flags & AI_NUMERICHOST) return 8; n = rx_syscall(RX_RESOLVE, (long)h, in.ai_family, (long)rows, 16, 0, 0); if (n <= 0) return 8; } // names are looked up by Windows
    for (long i = 0; i < n; ++i) {
    char num[64]; if (!numeric) { inet_ntop(rows[i][0], rows[i] + 2, num, sizeof num); in.ai_family = rows[i][0]; in.ai_flags = (in.ai_flags | AI_NUMERICHOST) & ~(AI_ADDRCONFIG | AI_V4MAPPED); }
    int e = getaddrinfo(numeric ? h : num, s, &in, &r); if (e) { bx_freeaddrinfo(first); return eai(e); }
    for (p = r; p; p = p->ai_next) {
        struct baddrinfo *b = malloc(sizeof *b + p->ai_addrlen); if (!b) { freeaddrinfo(r); bx_freeaddrinfo(first); return 6; }
        *b = (struct baddrinfo){p->ai_flags, p->ai_family, p->ai_socktype, p->ai_protocol, p->ai_addrlen, p->ai_canonname ? strdup(p->ai_canonname) : 0, (void *)(b + 1), 0};
        memcpy(b + 1, p->ai_addr, p->ai_addrlen); *tail = b; tail = &b->next;
    }
    freeaddrinfo(r); }
    *out = first; return 0;
}
X struct hostent *bx_gethostbyname(const char *h) {
    static unsigned char rows[16][18]; static char *list[17], name[256], *none[1]; static struct hostent e; long n = rx_syscall(RX_RESOLVE, (long)h, 2, (long)rows, 16, 0, 0); if (n <= 0) { h_errno = HOST_NOT_FOUND; return 0; }
    for (long i = 0; i < n; ++i) list[i] = (char *)rows[i] + 2; list[n] = 0; snprintf(name, sizeof name, "%s", h); e = (struct hostent){name, none, AF_INET, 4, list}; return &e;
}
X const char *bx_gai_strerror(int e) { static const int m[] = {0, 0, EAI_AGAIN, EAI_BADFLAGS, EAI_FAIL, EAI_FAMILY, EAI_MEMORY, EAI_NODATA, EAI_NONAME, EAI_SERVICE, EAI_SOCKTYPE, EAI_SYSTEM}; return gai_strerror((unsigned)e < 12 ? m[e] : 1); }
X int bx_getnameinfo(const struct sockaddr *a, socklen_t l, char *h, size_t hn, char *s, size_t sn, int f) { // flag values differ
    int m = (f & 1 ? NI_NOFQDN : 0) | (f & 2 ? NI_NUMERICHOST : 0) | (f & 4 ? NI_NAMEREQD : 0) | (f & 8 ? NI_NUMERICSERV : 0) | (f & 16 ? NI_DGRAM : 0);
    return eai(getnameinfo(a, l, h, hn, s, sn, m));
}
struct bmallinfo { size_t v[10]; };
X struct bmallinfo bx_mallinfo(void) { return (struct bmallinfo){{0}}; } // figures for our small internal heap are not tracked
X void arc4random_buf(void *p, size_t n) { for (unsigned char *c = p; n;) { size_t k = n > 256 ? 256 : n; if (getentropy(c, k)) overflow("no random source"); c += k; n -= k; } }

// ---- Android logging and properties ----
X int __android_log_write(int pri, const char *tag, const char *msg) { return rx_syscall(RX_LOG, pri, (long)(tag ? tag : ""), (long)msg, 0, 0, 0); }
X int __android_log_buf_write(int buf, int pri, const char *tag, const char *msg) { return __android_log_write(pri, tag, msg); }
X int __android_log_print(int pri, const char *tag, const char *f, ...) { char b[1024]; va_list a; va_start(a, f); vsnprintf(b, sizeof b, f, a); va_end(a); return __android_log_write(pri, tag, b); }
X _Noreturn void __android_log_assert(const char *c, const char *tag, const char *f, ...) {
    char b[1024]; va_list a; va_start(a, f); if (f) vsnprintf(b, sizeof b, f, a); else snprintf(b, sizeof b, "assertion failed: %s", c ? c : ""); va_end(a); __android_log_write(7, tag, b); abort();
}
X void android_set_abort_message(const char *m) { __android_log_write(7, "abort", m); }
X int __system_property_get(const char *n, char *v) { char b[128]; snprintf(b, sizeof b, "property %s asked for, none set", n); __android_log_write(3, "libc", b); *v = 0; return 0; }

// ---- loaded libraries ----
static const char *volatile dlerr;
X int bx_dl_iterate_phdr(int (*cb)(struct dl_phdr_info *, size_t, void *), void *data) {
    int r = 0; for (long i = 0; !r; ++i) { struct dl_phdr_info in = {0}; if (rx_syscall(RX_DL_PHDR, i, (long)&in, 0, 0, 0, 0)) break; r = cb(&in, sizeof in, data); } return r;
}
X void *bx_dlopen(const char *n, int f) { void *h = (void *)rx_syscall(RX_DLOPEN, (long)n, f, 0, 0, 0, 0); if (!h) dlerr = "library not available on this host"; return h; }
X void *bx_dlsym(void *h, const char *n) { void *p = (void *)rx_syscall(RX_DLSYM, (long)h, (long)n, 0, 0, 0, 0); if (!p) dlerr = "symbol not available on this host"; return p; }
X int bx_dlclose(void *h) { return 0; }
X char *bx_dlerror(void) { char *e = (char *)dlerr; dlerr = 0; return e; }
X int bx_dladdr(const void *a, Dl_info *i) { return rx_syscall(RX_DLADDR, (long)a, (long)i, 0, 0, 0, 0); }
hidden pid_t _Fork(void) { errno = ENOSYS; return -1; } // no new processes on Xbox

// ---- media format names, as documented by Android ----
#define KEY(n, s) X const char *AMEDIAFORMAT_KEY_##n = s
KEY(BIT_RATE, "bitrate"); KEY(CHANNEL_COUNT, "channel-count"); KEY(COLOR_FORMAT, "color-format"); KEY(FRAME_RATE, "frame-rate"); KEY(HEIGHT, "height");
KEY(I_FRAME_INTERVAL, "i-frame-interval"); KEY(MIME, "mime"); KEY(SAMPLE_RATE, "sample-rate"); KEY(STRIDE, "stride"); KEY(WIDTH, "width");
