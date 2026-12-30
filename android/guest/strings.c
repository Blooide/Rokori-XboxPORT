/* Text and number basics for the Xbox's processors. musl looks at one byte at a time, or takes numbers apart bit by bit; these take sixteen bytes, or the one
   instruction there is for it. Results are the same, which tests/basics.c checks. Reads stay within the 16 bytes, or the page, that the text itself is in. */
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
typedef __m128i v16; typedef struct { uint64_t v; } __attribute__((packed, may_alias)) q8; typedef struct { uint32_t v; } __attribute__((packed, may_alias)) q4;
#define L(p) _mm_loadu_si128((const v16 *)(p))
#define A(p) _mm_load_si128((const v16 *)(p))
#define SAME(a, b) ((unsigned)_mm_movemask_epi8(_mm_cmpeq_epi8(a, b)))
#define HIDDEN __attribute__((visibility("hidden")))
int memcmp(const void *va, const void *vb, size_t n) {
    const unsigned char *a = va, *b = vb;
    if (n >= 16) { size_t i = 0; for (;; i += 16) { if (i + 16 > n) { if (i == n) return 0; i = n - 16; } unsigned m = SAME(L(a + i), L(b + i)) ^ 0xFFFF; if (m) { i += __builtin_ctz(m); return a[i] - b[i]; } if (i + 16 == n) return 0; } }
    if (n >= 8) { uint64_t x = ((q8 *)a)->v, y = ((q8 *)b)->v; if (x == y) { x = ((q8 *)(a + n - 8))->v; y = ((q8 *)(b + n - 8))->v; if (x == y) return 0; } x = __builtin_bswap64(x); y = __builtin_bswap64(y); return x < y ? -1 : 1; }
    if (n >= 4) { uint32_t x = ((q4 *)a)->v, y = ((q4 *)b)->v; if (x == y) { x = ((q4 *)(a + n - 4))->v; y = ((q4 *)(b + n - 4))->v; if (x == y) return 0; } x = __builtin_bswap32(x); y = __builtin_bswap32(y); return x < y ? -1 : 1; }
    for (; n; --n, ++a, ++b) if (*a != *b) return *a - *b; return 0;
}
size_t strlen(const char *s) {
    const v16 z = _mm_setzero_si128(); const char *p = (const char *)((uintptr_t)s & ~(uintptr_t)15); unsigned m = SAME(A(p), z) >> ((uintptr_t)s & 15); if (m) return __builtin_ctz(m);
    for (;;) { p += 16; m = SAME(A(p), z); if (m) return p + __builtin_ctz(m) - s; }
}
void *memchr(const void *s, int c, size_t n) {
    if (!n) return 0; const v16 w = _mm_set1_epi8((char)c); const char *p = (const char *)((uintptr_t)s & ~(uintptr_t)15), *q = s, *end = (uintptr_t)q + n < (uintptr_t)q ? (const char *)UINTPTR_MAX : q + n; unsigned m = SAME(A(p), w) >> ((uintptr_t)s & 15);
    if (m) { q += __builtin_ctz(m); return q < end ? (void *)q : 0; } for (p += 16; p < end; p += 16) { m = SAME(A(p), w); if (m) { q = p + __builtin_ctz(m); return q < end ? (void *)q : 0; } if ((uintptr_t)p > UINTPTR_MAX - 16) break; } return 0;
}
HIDDEN char *__strchrnul(const char *s, int c) {
    const v16 z = _mm_setzero_si128(), w = _mm_set1_epi8((char)c); const char *p = (const char *)((uintptr_t)s & ~(uintptr_t)15); v16 v = A(p); unsigned m = (SAME(v, z) | SAME(v, w)) >> ((uintptr_t)s & 15); if (m) return (char *)s + __builtin_ctz(m);
    for (;;) { p += 16; v = A(p); m = SAME(v, z) | SAME(v, w); if (m) return (char *)p + __builtin_ctz(m); }
}
char *strchrnul(const char *, int) __attribute__((weak, alias("__strchrnul")));
int strncmp(const char *va, const char *vb, size_t n) {
    const unsigned char *a = (const unsigned char *)va, *b = (const unsigned char *)vb; const v16 z = _mm_setzero_si128();
    while (n) {
        if (((uintptr_t)a & 4095) <= 4080 && ((uintptr_t)b & 4095) <= 4080) { v16 x = L(a); unsigned m = (SAME(x, L(b)) ^ 0xFFFF) | SAME(x, z); if (m) { unsigned i = __builtin_ctz(m); return i < n ? a[i] - b[i] : 0; } if (n <= 16) return 0; a += 16; b += 16; n -= 16; }
        else { if (*a != *b || !*a) return *a - *b; ++a; ++b; --n; }
    } return 0;
}
int strcmp(const char *a, const char *b) { return strncmp(a, b, SIZE_MAX); }
__attribute__((target("sse4.1"))) float floorf(float x) { __m128 v = _mm_set_ss(x); return _mm_cvtss_f32(_mm_floor_ss(v, v)); }
__attribute__((target("sse4.1"))) float ceilf(float x) { __m128 v = _mm_set_ss(x); return _mm_cvtss_f32(_mm_ceil_ss(v, v)); }
__attribute__((target("sse4.1"))) double round(double x) { /* halves go away from zero */
    const __m128d v = _mm_set_sd(x), sign = _mm_set_sd(-0.0), h = _mm_or_pd(_mm_and_pd(v, sign), _mm_set_sd(0.49999999999999994)); return _mm_cvtsd_f64(_mm_round_sd(v, _mm_add_sd(v, h), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC));
}
