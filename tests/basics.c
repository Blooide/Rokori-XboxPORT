/* Compares android/guest/strings.c with this machine's own library, and times both. Build and run on Linux: see tests/basics.sh. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <stdint.h>
int rx_memcmp(const void *, const void *, size_t); size_t rx_strlen(const char *); void *rx_memchr(const void *, int, size_t); char *rx___strchrnul(const char *, int); int rx_strcmp(const char *, const char *); int rx_strncmp(const char *, const char *, size_t); float rx_floorf(float), rx_ceilf(float); double rx_round(double);
static unsigned long long s = 88172645463325252ull; static unsigned long long r(void) { s ^= s << 13; s ^= s >> 7; s ^= s << 17; return s; } static int sg(int x) { return (x > 0) - (x < 0); } static double now(void) { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e9 + t.tv_nsec; }
int main(void) {
    /* two rooms that end exactly where memory ends: reading too far crashes */
    char *a = mmap(0, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), *b = mmap(0, 3 * 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); mprotect(a + 8192, 4096, PROT_NONE); mprotect(b + 8192, 4096, PROT_NONE); long bad = 0, n = 0;
    for (int i = 0; i < 3000000; ++i) { int len = r() % (i % 8 ? 70 : 700), oa = i & 1 ? 0 : r() % 64, ob = i & 2 ? 0 : r() % 64; char *x = a + 8192 - len - 1 - oa, *y = b + 8192 - len - 1 - ob; int k = r() % 3 ? 2 : 255; for (int j = 0; j < len; ++j) y[j] = x[j] = (char)(1 + r() % k); x[len] = y[len] = 0; if (len && r() % 2) y[r() % len] = (char)(r() % 3 ? 200 : r() % 256); if (len && !(r() % 4)) x[r() % len] = 0;
        size_t m = r() % (len + 2); int c = r() % 5; bad += sg(memcmp(x, y, m)) != sg(rx_memcmp(x, y, m)); bad += strlen(x) != rx_strlen(x); bad += memchr(x, c, m) != rx_memchr(x, c, m); bad += strchrnul(x, c) != rx___strchrnul(x, c); bad += sg(strcmp(x, y)) != sg(rx_strcmp(x, y)); bad += sg(strncmp(x, y, m)) != sg(rx_strncmp(x, y, m)); bad += memchr(x, 0, SIZE_MAX) != rx_memchr(x, 0, SIZE_MAX); n += 7; }
    for (long i = 0; i < 30000000; ++i) { union { float f; unsigned u; } q, u, v; q.u = (unsigned)r(); if (i & 1) q.f = (float)((int)(r() % 4001) - 2000) / 8; u.f = floorf(q.f); v.f = rx_floorf(q.f); bad += u.u != v.u && !(u.f != u.f && v.f != v.f); u.f = ceilf(q.f); v.f = rx_ceilf(q.f); bad += u.u != v.u && !(u.f != u.f && v.f != v.f); union { double f; unsigned long long u; } d, e, g; d.u = r(); if (i & 1) d.f = ((int)(r() % 4001) - 2000) / 8.0; if (i % 7 == 0) d.f = nextafter((int)(r() % 100) + .5, i & 1 ? 0 : 1000); e.f = round(d.f); g.f = rx_round(d.f); bad += e.u != g.u && !(e.f != e.f && g.f != g.f); n += 3; }
    printf("%s text and rounding basics: %ld comparisons, %ld wrong\n", bad ? "FAIL" : "PASS", n, bad); return bad != 0;
}
