// ETC2, the one texture format phones and Rokori's Android engine share, turned into BC7, which PC graphics chips read. Both store 4x4 pixels a block, so
// blocks are turned one by one, in any order and on any number of threads. Without this ANGLE unpacks every texture to 32 bits a pixel on the drawing
// thread: 25 ms for 1024x1024 where BC7 takes 1, and four to eight times the memory. Knows nothing of Windows; tests/etc2bc.sh checks it on Linux.
#pragma once
#include <immintrin.h>
#include <cstdint>
#include <cstring>
#pragma clang attribute push(__attribute__((target("avx2,fma"))), apply_to = function) // every Xbox since the One X has them, and so does every PC of the last ten years
namespace etc2bc {
enum Kind { Rgb, RgbA1, Rgba }; // 0x9274/5, 0x9276/7, 0x9278/9; 8, 8 and 16 bytes a block. BC7 always takes 16
typedef uint8_t Pixels[16][4];  // row by row
inline uint8_t clamp8(int v) { return uint8_t(v < 0 ? 0 : v > 255 ? 255 : v); }

// ---- reading ETC2 ----
inline void read_colour(const uint8_t* b, bool a1, Pixels p) {
    static const int kMod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}}, kDist[8] = {3, 6, 11, 16, 23, 32, 41, 64};
    const uint32_t bits = uint32_t(b[4]) << 24 | uint32_t(b[5]) << 16 | uint32_t(b[6]) << 8 | b[7]; const bool second = b[3] & 2; const bool solid = !a1 || second; // with one-bit alpha the "differential" bit says instead that nothing is transparent
    auto colour = [](int r, int g, int bl) { return uint32_t(clamp8(r)) | uint32_t(clamp8(g)) << 8 | uint32_t(clamp8(bl)) << 16 | 0xFF000000u; }; auto x4 = [](int v) { return v * 17; };
    auto paint = [&](const uint32_t* one, const uint32_t* two, bool flip) { // the pixels stand column by column in the bits, and which half a pixel is in adds 4 to its number
        const __m256i set = _mm256_loadu2_m128i(reinterpret_cast<const __m128i*>(two), reinterpret_cast<const __m128i*>(one)), v = _mm256_set1_epi32(int(bits)), at = _mm256_setr_epi32(0, 4, 8, 12, 1, 5, 9, 13); const __m256i i1 = _mm256_set1_epi32(1), i2 = _mm256_set1_epi32(2);
        for (int h = 0; h < 2; ++h) { const __m256i s = _mm256_add_epi32(at, _mm256_set1_epi32(h * 2)), n = _mm256_or_si256(_mm256_and_si256(_mm256_srlv_epi32(v, s), i1), _mm256_and_si256(_mm256_srlv_epi32(v, _mm256_add_epi32(s, _mm256_set1_epi32(15))), i2));
            _mm256_storeu_si256(reinterpret_cast<__m256i*>(p[h * 8]), _mm256_permutevar8x32_epi32(set, _mm256_or_si256(n, flip ? _mm256_set1_epi32(h * 4) : _mm256_setr_epi32(0, 0, 4, 4, 0, 0, 4, 4)))); } };
    int c[2][3]; bool lines = false;
    if (!a1 && !second) { for (int k = 0; k < 3; ++k) { c[0][k] = x4(b[k] >> 4); c[1][k] = x4(b[k] & 15); } lines = true; }
    else {
        int v[3], w[3]; for (int k = 0; k < 3; ++k) { v[k] = b[k] >> 3; const int d = (b[k] & 7) - (b[k] & 4 ? 8 : 0); w[k] = v[k] + d; }
        auto out = [](int q) { return q < 0 || q > 31; };
        if (out(w[0])) { // T
            const int r1 = (b[0] >> 1 & 12) | (b[0] & 3), C1[3] = {x4(r1), x4(b[1] >> 4), x4(b[1] & 15)}, C2[3] = {x4(b[2] >> 4), x4(b[2] & 15), x4(b[3] >> 4)}, d = kDist[(b[3] >> 1 & 6) | (b[3] & 1)];
            const uint32_t q[4] = {colour(C1[0], C1[1], C1[2]), colour(C2[0] + d, C2[1] + d, C2[2] + d), solid ? colour(C2[0], C2[1], C2[2]) : 0, colour(C2[0] - d, C2[1] - d, C2[2] - d)}; paint(q, q, false); return;
        }
        if (out(w[1])) { // H
            const int r1 = b[0] >> 3 & 15, g1 = (b[0] & 7) << 1 | (b[1] >> 4 & 1), b1 = (b[1] & 8) | (b[1] & 3) << 1 | b[2] >> 7, r2 = b[2] >> 3 & 15, g2 = (b[2] & 7) << 1 | b[3] >> 7, b2 = b[3] >> 3 & 15;
            const int d = kDist[(b[3] & 4) | (b[3] & 1) << 1 | ((r1 << 8 | g1 << 4 | b1) >= (r2 << 8 | g2 << 4 | b2))], C[2][3] = {{x4(r1), x4(g1), x4(b1)}, {x4(r2), x4(g2), x4(b2)}};
            const uint32_t q[4] = {colour(C[0][0] + d, C[0][1] + d, C[0][2] + d), colour(C[0][0] - d, C[0][1] - d, C[0][2] - d), solid ? colour(C[1][0] + d, C[1][1] + d, C[1][2] + d) : 0, colour(C[1][0] - d, C[1][1] - d, C[1][2] - d)}; paint(q, q, false); return;
        }
        if (out(w[2])) { // planar
            auto s = [](int q) { return q << 2 | q >> 4; }; auto t = [](int q) { return q << 1 | q >> 6; };
            const int O[3] = {s(b[0] >> 1 & 63), t((b[0] & 1) << 6 | (b[1] >> 1 & 63)), s((b[1] & 1) << 5 | (b[2] & 24) | (b[2] & 3) << 1 | b[3] >> 7)}, H[3] = {s((b[3] >> 1 & 62) | (b[3] & 1)), t(b[4] >> 1), s((b[4] & 1) << 5 | b[5] >> 3)}, V[3] = {s((b[5] & 7) << 3 | b[6] >> 5), t((b[6] & 31) << 2 | b[7] >> 6), s(b[7] & 63)};
            for (int y = 0; y < 4; ++y) for (int x = 0; x < 4; ++x) { int q[3]; for (int k = 0; k < 3; ++k) q[k] = (x * (H[k] - O[k]) + y * (V[k] - O[k]) + 4 * O[k] + 2) >> 2; const uint32_t v = colour(q[0], q[1], q[2]); memcpy(p[y * 4 + x], &v, 4); } return;
        }
        for (int k = 0; k < 3; ++k) { c[0][k] = v[k] << 3 | v[k] >> 2; c[1][k] = w[k] << 3 | w[k] >> 2; } lines = true;
    }
    if (lines) { uint32_t q[2][4]; for (int h = 0; h < 2; ++h) { const int* m = kMod[h ? b[3] >> 2 & 7 : b[3] >> 5]; const int s = solid ? m[0] : 0, *k = c[h]; q[h][0] = colour(k[0] + s, k[1] + s, k[2] + s); q[h][1] = colour(k[0] + m[1], k[1] + m[1], k[2] + m[1]); q[h][2] = solid ? colour(k[0] - s, k[1] - s, k[2] - s) : 0; q[h][3] = colour(k[0] - m[1], k[1] - m[1], k[2] - m[1]); } paint(q[0], q[1], b[3] & 1); }
}
inline void read_alpha(const uint8_t* b, Pixels p) {
    static const int8_t kT[16][8] = {{-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12}, {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
        {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9}, {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};
    uint64_t v = 0; for (int i = 2; i < 8; ++i) v = v << 8 | b[i]; const int m = b[1] >> 4; const int8_t* t = kT[b[1] & 15]; for (int i = 0; i < 16; ++i) p[(i & 3) * 4 + (i >> 2)][3] = clamp8(b[0] + t[v >> (45 - 3 * i) & 7] * m);
}

// ---- writing BC7 ----
struct Bits { uint64_t w[2] = {0, 0}; int at = 0; void put(uint32_t v, int n) { const int k = at >> 6, s = at & 63; w[k] |= uint64_t(v) << s; if (s + n > 64) w[k + 1] |= uint64_t(v) >> (64 - s); at += n; } };
typedef float V __attribute__((vector_size(64))); // sixteen numbers at once: one channel of a block
struct Four { V c[4]; };
inline float add(V v) { const __m256 h = _mm256_add_ps((__m256)__builtin_shufflevector(v, v, 0, 1, 2, 3, 4, 5, 6, 7), (__m256)__builtin_shufflevector(v, v, 8, 9, 10, 11, 12, 13, 14, 15)); __m128 q = _mm_add_ps(_mm256_castps256_ps128(h), _mm256_extractf128_ps(h, 1)); q = _mm_add_ps(q, _mm_movehl_ps(q, q)); return _mm_cvtss_f32(_mm_add_ss(q, _mm_shuffle_ps(q, q, 1))); }
inline V each(float x) { return V{} + x; }
inline V least(V a, V b) { return a < b ? a : b; } inline V most(V a, V b) { return a > b ? a : b; }
inline float low(V v) { const __m256 h = _mm256_min_ps((__m256)__builtin_shufflevector(v, v, 0, 1, 2, 3, 4, 5, 6, 7), (__m256)__builtin_shufflevector(v, v, 8, 9, 10, 11, 12, 13, 14, 15)); __m128 q = _mm_min_ps(_mm256_castps256_ps128(h), _mm256_extractf128_ps(h, 1)); q = _mm_min_ps(q, _mm_movehl_ps(q, q)); return _mm_cvtss_f32(_mm_min_ss(q, _mm_shuffle_ps(q, q, 1))); }
// The best straight line through the pixels, by the usual way: middle, spread, and the direction in which they spread most.
struct Line { float from[4], to[4]; };
inline Line fit(const Four& f, int n) {
    float mid[4] = {}, m[4][4] = {}; V d[4]; for (int k = 0; k < n; ++k) { mid[k] = add(f.c[k]) / 16; d[k] = f.c[k] - mid[k]; } for (int a = 0; a < n; ++a) for (int b = a; b < n; ++b) m[a][b] = m[b][a] = add(d[a] * d[b]);
    Line l; for (int k = 0; k < 4; ++k) l.from[k] = l.to[k] = mid[k]; int s = 0; for (int k = 1; k < n; ++k) if (m[k][k] > m[s][s]) s = k; if (m[s][s] < 1e-4f) return l;
    float v[4]; __m128 x = _mm_div_ps(_mm_loadu_ps(m[s]), _mm_set1_ps(m[s][s])); const __m128 M[4] = {_mm_loadu_ps(m[0]), _mm_loadu_ps(m[1]), _mm_loadu_ps(m[2]), _mm_loadu_ps(m[3])}; // the same seen from both sides, so its rows are its columns
    for (int i = 0; i < 3; ++i) { __m128 w = _mm_mul_ps(M[0], _mm_permute_ps(x, 0)); w = _mm_fmadd_ps(M[1], _mm_permute_ps(x, 0x55), w); w = _mm_fmadd_ps(M[2], _mm_permute_ps(x, 0xAA), w); if (n == 4) w = _mm_fmadd_ps(M[3], _mm_permute_ps(x, 0xFF), w);
        __m128 b = _mm_andnot_ps(_mm_set1_ps(-0.f), w); b = _mm_max_ps(b, _mm_movehl_ps(b, b)); b = _mm_max_ss(b, _mm_shuffle_ps(b, b, 1)); if (_mm_cvtss_f32(b) < 1e-9f) return l; x = _mm_div_ps(w, _mm_permute_ps(b, 0)); } _mm_storeu_ps(v, x);
    float len = 0; for (int k = 0; k < n; ++k) len += v[k] * v[k]; V t{}; for (int k = 0; k < n; ++k) t += d[k] * v[k]; t /= len; const float lo = low(t), hi = -low(-t); for (int k = 0; k < n; ++k) { l.from[k] = mid[k] + v[k] * lo; l.to[k] = mid[k] + v[k] * hi; } return l;
}
// The same for the pixels as they came, all four channels, with the sums in whole numbers: exact, and three times as fast. This is most blocks.
struct Whole { __m256i c[4]; }; // sixteen numbers of 16 bits a channel, in an order of their own
inline __m128i sums(__m256i a, __m256i b, __m256i c, __m256i d) { const __m256i s = _mm256_hadd_epi32(_mm256_hadd_epi32(a, b), _mm256_hadd_epi32(c, d)); return _mm_add_epi32(_mm256_castsi256_si128(s), _mm256_extracti128_si256(s, 1)); }
inline Line fit(const Four& f, const Whole& w) {
    const __m256i one = _mm256_set1_epi16(1), &R = w.c[0], &G = w.c[1], &B = w.c[2], &A = w.c[3]; auto by = [](__m256i a, __m256i b) { return _mm256_madd_epi16(a, b); };
    const __m128 sum = _mm_cvtepi32_ps(sums(by(R, one), by(G, one), by(B, one), by(A, one))), mid = _mm_mul_ps(sum, _mm_set1_ps(1 / 16.f)); const __m128i r = sums(by(R, R), by(R, G), by(R, B), by(R, A)), g = sums(by(G, G), by(G, B), by(G, A), by(B, B)), b = sums(by(B, A), by(A, A), one, one);
    const __m128i C[4] = {r, _mm_alignr_epi8(g, _mm_shuffle_epi32(r, 0x55), 12), _mm_unpacklo_epi64(_mm_unpacklo_epi32(_mm_shuffle_epi32(r, 0xAA), _mm_shuffle_epi32(g, 0x55)), _mm_unpacklo_epi32(_mm_shuffle_epi32(g, 0xFF), b)), _mm_unpacklo_epi64(_mm_unpacklo_epi32(_mm_shuffle_epi32(r, 0xFF), _mm_shuffle_epi32(g, 0xAA)), b)};
    const __m128 M[4] = {_mm_fnmadd_ps(mid, _mm_permute_ps(sum, 0), _mm_cvtepi32_ps(C[0])), _mm_fnmadd_ps(mid, _mm_permute_ps(sum, 0x55), _mm_cvtepi32_ps(C[1])), _mm_fnmadd_ps(mid, _mm_permute_ps(sum, 0xAA), _mm_cvtepi32_ps(C[2])), _mm_fnmadd_ps(mid, _mm_permute_ps(sum, 0xFF), _mm_cvtepi32_ps(C[3]))};
    Line l; _mm_storeu_ps(l.from, mid); _mm_storeu_ps(l.to, mid); const float d[4] = {_mm_cvtss_f32(M[0]), _mm_cvtss_f32(_mm_permute_ps(M[1], 0x55)), _mm_cvtss_f32(_mm_permute_ps(M[2], 0xAA)), _mm_cvtss_f32(_mm_permute_ps(M[3], 0xFF))};
    int s = 0; for (int k = 1; k < 4; ++k) if (d[k] > d[s]) s = k; if (d[s] < 1e-2f) return l; __m128 x = M[s]; // at most 10^6, so three rounds stay far from the largest float
    for (int i = 0; i < 3; ++i) x = _mm_fmadd_ps(M[3], _mm_permute_ps(x, 0xFF), _mm_fmadd_ps(M[2], _mm_permute_ps(x, 0xAA), _mm_fmadd_ps(M[1], _mm_permute_ps(x, 0x55), _mm_mul_ps(M[0], _mm_permute_ps(x, 0)))));
    __m128 big = _mm_andnot_ps(_mm_set1_ps(-0.f), x); big = _mm_max_ps(big, _mm_movehl_ps(big, big)); big = _mm_max_ss(big, _mm_shuffle_ps(big, big, 1)); if (_mm_cvtss_f32(big) < 1e-9f) return l; x = _mm_div_ps(x, _mm_permute_ps(big, 0));
    const __m128 y = _mm_div_ps(x, _mm_dp_ps(x, x, 0xFF)); const float c = _mm_cvtss_f32(_mm_dp_ps(mid, y, 0xF1)); float v[4]; _mm_storeu_ps(v, y); const V t = f.c[0] * v[0] + f.c[1] * v[1] + f.c[2] * v[2] + f.c[3] * v[3] - c; const float lo = low(t), hi = -low(-t);
    _mm_storeu_ps(l.from, _mm_fmadd_ps(x, _mm_set1_ps(lo), mid)); _mm_storeu_ps(l.to, _mm_fmadd_ps(x, _mm_set1_ps(hi), mid)); return l;
}
// How far along the line each pixel is, in steps of the given count, and what that costs.
typedef int32_t I __attribute__((vector_size(64)));
inline void look_up(const float* weight, int count, const __m256i* q, V& g) {
    __m256 r[2]; const __m256 a = count == 4 ? _mm256_castps128_ps256(_mm_loadu_ps(weight)) : _mm256_loadu_ps(weight); if (count == 4) { r[0] = _mm256_permutevar8x32_ps(a, q[0]); r[1] = _mm256_permutevar8x32_ps(a, q[1]); }
    else { const __m256 b = _mm256_loadu_ps(weight + 8); for (int h = 0; h < 2; ++h) r[h] = _mm256_blendv_ps(_mm256_permutevar8x32_ps(a, q[h]), _mm256_permutevar8x32_ps(b, q[h]), _mm256_castsi256_ps(_mm256_slli_epi32(q[h], 28))); } memcpy(&g, r, 64);
}
inline float steps(const Four& f, int n, const float (*e)[4], const float* weight, int count, V mask, uint8_t* id) {
    float len = 0; for (int k = 0; k < n; ++k) len += (e[1][k] - e[0][k]) * (e[1][k] - e[0][k]); V t{}; if (len > 0) { for (int k = 0; k < n; ++k) t += (f.c[k] - e[0][k]) * ((e[1][k] - e[0][k]) / len); } t = least(most(t, V{}), each(1));
    const I s = __builtin_convertvector(t * float(count - 1) + .5f, I); __m256i q[2]; memcpy(q, &s, 64); V g; look_up(weight, count, q, g); const __m256i two = _mm256_permute4x64_epi64(_mm256_packs_epi32(q[0], q[1]), 0xD8); _mm_storeu_si128(reinterpret_cast<__m128i*>(id), _mm_packus_epi16(_mm256_castsi256_si128(two), _mm256_extracti128_si256(two, 1))); V err{}; for (int k = 0; k < n; ++k) { const V x = e[0][k] + g * (e[1][k] - e[0][k]) - f.c[k]; err += x * x; } return add(err * mask);
}
alignas(16) const float kF4[16] = {0, 4 / 64.f, 9 / 64.f, 13 / 64.f, 17 / 64.f, 21 / 64.f, 26 / 64.f, 30 / 64.f, 34 / 64.f, 38 / 64.f, 43 / 64.f, 47 / 64.f, 51 / 64.f, 55 / 64.f, 60 / 64.f, 1}, kF2[4] = {0, 21 / 64.f, 43 / 64.f, 1};
// Mode 6: one line through all four channels, 16 steps, ends of 7 bits and a shared last one. Returns the squared error.
inline float mode6(const Four& f, const Whole& whole, bool opaque, uint8_t* out, float give_up) {
    const int n = opaque ? 3 : 4; Line l = fit(f, whole); if (opaque) l.from[3] = l.to[3] = 255; float err = 1e30f; int be[2][4] = {}, bp[2] = {}; uint8_t best[16] = {};
    for (int pass = 0; pass < 2; ++pass) {
        int q[2][4], pb[2] = {1, 1}; float e[2][4]; for (int s = 0; s < 2; ++s) { const float* v = s ? l.to : l.from; float least_ = 1e30f; const __m128 at = _mm_loadu_ps(v), half = _mm_set1_ps(.5f); for (int b = opaque ? 1 : 0; b < 2; ++b) { __m128i y = _mm_cvttps_epi32(_mm_fmadd_ps(_mm_sub_ps(at, _mm_set1_ps(float(b))), half, half)); y = _mm_min_epi32(_mm_max_epi32(y, _mm_setzero_si128()), _mm_set1_epi32(127)); const __m128 z = _mm_cvtepi32_ps(_mm_add_epi32(_mm_add_epi32(y, y), _mm_set1_epi32(b)));
            float g[4], d = 0; _mm_storeu_ps(g, _mm_sub_ps(z, at)); for (int k = 0; k < 4; ++k) d += g[k] * g[k]; if (d < least_) { least_ = d; pb[s] = b; _mm_storeu_si128(reinterpret_cast<__m128i*>(q[s]), y); _mm_storeu_ps(e[s], z); } } }
        uint8_t id[16]; const float sum = steps(f, n, e, kF4, 16, each(1), id); if (sum < err) { err = sum; memcpy(best, id, 16); memcpy(be, q, sizeof q); memcpy(bp, pb, sizeof pb); } if (pass || err < 48) break; // one step a channel off is not worth more work
        const __m128i all = _mm_loadu_si128(reinterpret_cast<const __m128i*>(id)); const __m256i wide[2] = {_mm256_cvtepu8_epi32(all), _mm256_cvtepu8_epi32(_mm_srli_si128(all, 8))}; V b; look_up(kF4, 16, wide, b); const V a = 1 - b; const float aa = add(a * a), ab = add(a * b), bb = add(b * b), det = aa * bb - ab * ab; if (det < 1e-3f) break; // the ends that suit these steps best
        for (int k = 0; k < n; ++k) { const float x = add(a * f.c[k]), y = add(b * f.c[k]), u = (x * bb - y * ab) / det, z = (y * aa - x * ab) / det; l.from[k] = u < 0 ? 0 : u > 255 ? 255 : u; l.to[k] = z < 0 ? 0 : z > 255 ? 255 : z; }
    }
    if (err >= give_up) return err; const int s = best[0] > 7; Bits b; b.put(64, 7); for (int k = 0; k < 4; ++k) { b.put(uint32_t(be[s][k]), 7); b.put(uint32_t(be[!s][k]), 7); } b.put(uint32_t(bp[s]), 1); b.put(uint32_t(bp[!s]), 1); __m128i ids = _mm_loadu_si128(reinterpret_cast<const __m128i*>(best)); if (s) ids = _mm_sub_epi8(_mm_set1_epi8(15), ids); const __m128i pair = _mm_maddubs_epi16(ids, _mm_set1_epi16(0x1001)); const uint64_t v = uint64_t(_mm_cvtsi128_si64(_mm_packus_epi16(pair, pair))); b.w[1] |= (v & ~15ull) | (v & 7) << 1; /* the first has 3 bits only */ memcpy(out, b.w, 16); return err;
}
// Mode 5: colour and alpha on lines of their own, 4 steps each. For leaves, fences and signs, where alpha has nothing to do with colour.
inline float mode5(const Four& f, uint8_t* out, float give_up) {
    // Colour that cannot be seen does not count: such pixels take the middle of the others.
    const V seen = f.c[3] > 0 ? each(1) : V{}; const float n = add(seen); Four g; for (int k = 0; k < 3; ++k) { const V m = each(n > 0 ? add(f.c[k] * seen) / n : 0); g.c[k] = seen > 0 ? f.c[k] : m; } g.c[3] = V{};
    const Line l = fit(g, 3); int q[2][3]; float e[2][4] = {}; for (int s = 0; s < 2; ++s) for (int k = 0; k < 3; ++k) { int x = int((s ? l.to : l.from)[k] * (127 / 255.0f) + .5f); q[s][k] = x = x < 0 ? 0 : x > 127 ? 127 : x; e[s][k] = float(x << 1 | x >> 6); }
    uint8_t ci[16], ai[16]; float err = steps(g, 3, e, kF2, 4, seen, ci); const float lo = low(f.c[3]), hi = -low(-f.c[3]); Four a; a.c[0] = f.c[3]; const float ea[2][4] = {{lo}, {hi}}; err += steps(a, 1, ea, kF2, 4, each(1), ai);
    if (err >= give_up) return err; const int s = ci[0] > 1, z = ai[0] > 1; Bits b; b.put(32, 6); b.put(0, 2); for (int c = 0; c < 3; ++c) { b.put(uint32_t(q[s][c]), 7); b.put(uint32_t(q[!s][c]), 7); } b.put(uint32_t(z ? hi : lo), 8); b.put(uint32_t(z ? lo : hi), 8); for (int i = 0; i < 16; ++i) b.put(uint32_t(s ? 3 - ci[i] : ci[i]), i ? 2 : 1); for (int i = 0; i < 16; ++i) b.put(uint32_t(z ? 3 - ai[i] : ai[i]), i ? 2 : 1); memcpy(out, b.w, 16); return err;
}
inline void write_bc7(const Pixels p, uint8_t* out) {
    typedef uint32_t U __attribute__((vector_size(64))); U v; memcpy(&v, p, 64); Four f; Whole w; for (int k = 0; k < 4; ++k) { const U u = v >> uint32_t(8 * k) & 255u; f.c[k] = __builtin_convertvector((I)u, V); __m256i h[2]; memcpy(h, &u, 64); w.c[k] = _mm256_packs_epi32(h[0], h[1]); } const __m256i both = _mm256_and_si256(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(p)), _mm256_loadu_si256(reinterpret_cast<const __m256i*>(p + 8)));
    if (_mm256_testc_si256(both, _mm256_set1_epi32(int(0xFF000000u)))) mode6(f, w, true, out, 1e30f); else if (const float e = mode5(f, out, 1e30f); e > 48) mode6(f, w, false, out, e);
}
inline void convert(Kind k, const uint8_t* from, uint8_t* to, size_t blocks) {
    Pixels p; uint8_t last[16]; const size_t size = k == Rgba ? 16 : 8; bool any = false;
    for (size_t i = 0; i < blocks; ++i, from += size, to += 16) { if (any && !memcmp(last, from, size)) { memcpy(to, to - 16, 16); continue; } memcpy(last, from, size); any = true; // plain areas repeat themselves
        if (k == Rgba) { read_colour(from + 8, false, p); read_alpha(from, p); } else read_colour(from, k == RgbA1, p); write_bc7(p, to); }
}
}
#pragma clang attribute pop
