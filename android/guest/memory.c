/* memcpy, memmove and memset for the Xbox's processors. musl's own use "rep movsq", which costs dozens of cycles to get going there, while most of
   Rokori's copies are a few dozen bytes. Small sizes: overlapping loads, all read before anything is written, so memmove is the same code.
   Large ones: 32 bytes at a time (AVX, which every Xbox has), the ends covered by unaligned pieces. */
#include <immintrin.h>
#include <stddef.h>
#include <stdint.h>
typedef unsigned char u8; typedef __m128i v16; typedef struct { long long v; } __attribute__((packed, may_alias)) q8; typedef struct { int v; } __attribute__((packed, may_alias)) q4; typedef struct { short v; } __attribute__((packed, may_alias)) q2;
#define L(p) _mm_loadu_si128((const v16 *)(p))
#define S(p, v) _mm_storeu_si128((v16 *)(p), v)
#define L32(p) _mm256_loadu_si256((const __m256i *)(p))
#define S32(p, v) _mm256_storeu_si256((__m256i *)(p), v)
#define A32(p, v) _mm256_store_si256((__m256i *)(p), v)
#define AVX __attribute__((target("avx"), noinline))
static AVX void *large(u8 *d, const u8 *s, size_t n) {
    void *r = d; if ((uintptr_t)d - (uintptr_t)s >= n) { /* forwards; also right when the target lies below the source */
        __m256i head = L32(s), t0 = L32(s + n - 32), t1 = L32(s + n - 64), t2 = L32(s + n - 96), t3 = L32(s + n - 128); u8 *end = d + n; size_t k = 32 - ((uintptr_t)d & 31); u8 *o = d; d += k; s += k; n -= k;
        for (; n > 128; n -= 128, d += 128, s += 128) { __m256i a = L32(s), b = L32(s + 32), c = L32(s + 64), e = L32(s + 96); A32(d, a); A32(d + 32, b); A32(d + 64, c); A32(d + 96, e); }
        S32(end - 128, t3); S32(end - 96, t2); S32(end - 64, t1); S32(end - 32, t0); S32(o, head);
    } else {
        __m256i tail = L32(s + n - 32), h0 = L32(s), h1 = L32(s + 32), h2 = L32(s + 64), h3 = L32(s + 96); u8 *end = d + n, *e = end; const u8 *q = s + n; size_t k = (uintptr_t)e & 31; e -= k; q -= k; n -= k;
        for (; n > 128; n -= 128) { e -= 128; q -= 128; __m256i a = L32(q + 96), b = L32(q + 64), c = L32(q + 32), f = L32(q); A32(e + 96, a); A32(e + 64, b); A32(e + 32, c); A32(e, f); }
        S32(d + 96, h3); S32(d + 64, h2); S32(d + 32, h1); S32(d, h0); S32(end - 32, tail);
    }
    _mm256_zeroupper(); return r;
}
void *memmove(void *dd, const void *ss, size_t n) {
    u8 *d = dd; const u8 *s = ss;
    if (n <= 16) { if (n >= 8) { long long a = ((q8 *)s)->v, b = ((q8 *)(s + n - 8))->v; ((q8 *)d)->v = a; ((q8 *)(d + n - 8))->v = b; } else if (n >= 4) { int a = ((q4 *)s)->v, b = ((q4 *)(s + n - 4))->v; ((q4 *)d)->v = a; ((q4 *)(d + n - 4))->v = b; } else if (n >= 2) { short a = ((q2 *)s)->v, b = ((q2 *)(s + n - 2))->v; ((q2 *)d)->v = a; ((q2 *)(d + n - 2))->v = b; } else if (n) *d = *s; return dd; }
    if (n <= 32) { v16 a = L(s), b = L(s + n - 16); S(d, a); S(d + n - 16, b); return dd; }
    if (n <= 64) { v16 a = L(s), b = L(s + 16), c = L(s + n - 32), e = L(s + n - 16); S(d, a); S(d + 16, b); S(d + n - 32, c); S(d + n - 16, e); return dd; }
    if (n <= 128) { v16 a = L(s), b = L(s + 16), c = L(s + 32), e = L(s + 48), f = L(s + n - 64), g = L(s + n - 48), h = L(s + n - 32), i = L(s + n - 16); S(d, a); S(d + 16, b); S(d + 32, c); S(d + 48, e); S(d + n - 64, f); S(d + n - 48, g); S(d + n - 32, h); S(d + n - 16, i); return dd; }
    return large(d, s, n);
}
void *memcpy(void *restrict d, const void *restrict s, size_t n) { return memmove(d, s, n); } /* one jump */
static AVX void *fill(u8 *d, int c, size_t n) { u8 *o = d, *end = d + n; __m256i v = _mm256_set1_epi8((char)c); S32(d, v); d += 32 - ((uintptr_t)d & 31); for (; end - d > 128; d += 128) { A32(d, v); A32(d + 32, v); A32(d + 64, v); A32(d + 96, v); } S32(end - 128, v); S32(end - 96, v); S32(end - 64, v); S32(end - 32, v); _mm256_zeroupper(); return o; }
void *memset(void *dd, int c, size_t n) {
    u8 *d = dd; if (n < 16) { unsigned long long w = 0x0101010101010101ull * (u8)c; if (n >= 8) { ((q8 *)d)->v = (long long)w; ((q8 *)(d + n - 8))->v = (long long)w; } else if (n >= 4) { ((q4 *)d)->v = (int)w; ((q4 *)(d + n - 4))->v = (int)w; } else if (n >= 2) { ((q2 *)d)->v = (short)w; ((q2 *)(d + n - 2))->v = (short)w; } else if (n) *d = (u8)c; return dd; }
    if (n > 160) return fill(d, c, n); v16 v = _mm_set1_epi8((char)c); S(d, v); S(d + n - 16, v); if (n <= 32) return dd; S(d + 16, v); S(d + n - 32, v); if (n <= 64) return dd; S(d + 32, v); S(d + 48, v); S(d + n - 64, v); S(d + n - 48, v); if (n <= 128) return dd; S(d + 64, v); S(d + 80, v); return dd;
}
