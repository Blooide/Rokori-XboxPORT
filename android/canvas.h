// A small picture to draw on: rounded boxes and text. Used for everything the app draws itself.
#pragma once
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "kernel.h"
#define STB_TRUETYPE_IMPLEMENTATION
#define STBTT_STATIC
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#include "../third_party/stb/stb_truetype.h"
#pragma clang diagnostic pop
namespace rx { extern std::wstring font_dir; } // where Roboto is; empty: in Rokori's own files
namespace {
struct FontLock { SRWLOCK& l; explicit FontLock(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~FontLock() { ReleaseSRWLockExclusive(&l); } };
struct Font { std::string data; stbtt_fontinfo info{}; bool ok = false; };
Font& font(bool bold) {
    static Font f[2]; static SRWLOCK m = SRWLOCK_INIT; FontLock l(m); Font& x = f[bold]; if (!x.data.empty()) return x;
    HANDLE h = CreateFile2((rx::font_dir.empty() ? rx::host_file(bold ? "/data/assets/content/fonts/Roboto-Bold.ttf" : "/data/assets/content/fonts/Roboto-Regular.ttf") : rx::font_dir + (bold ? L"\\Roboto-Bold.ttf" : L"\\Roboto-Regular.ttf")).c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); LARGE_INTEGER n{};
    if (h != INVALID_HANDLE_VALUE) { if (GetFileSizeEx(h, &n) && n.QuadPart < 8 << 20) { x.data.resize(size_t(n.QuadPart)); DWORD got = 0; if (!ReadFile(h, x.data.data(), DWORD(x.data.size()), &got, nullptr) || got != x.data.size()) x.data.clear(); } CloseHandle(h); }
    if (!x.data.empty()) x.ok = stbtt_InitFont(&x.info, reinterpret_cast<const unsigned char*>(x.data.data()), 0) != 0; if (x.data.empty()) x.data = " "; return x;
}
std::vector<int> letters(const std::string& s) { std::vector<int> v; for (size_t i = 0; i < s.size();) { unsigned char c = s[i++]; int n = c < 0x80 ? 0 : c < 0xE0 ? 1 : c < 0xF0 ? 2 : 3, v1 = n ? c & (0x3F >> n) : c; while (n-- && i < s.size()) v1 = v1 << 6 | (s[i++] & 63); v.push_back(v1); } return v; }
struct Canvas {
    int w, h; std::vector<unsigned char> px; Canvas(int a, int b) : w(a), h(b), px(size_t(a) * b * 4) {}
    void dot(int x, int y, unsigned c, float a) { // colours are 0xRRGGBB, stored multiplied by their opacity
        if (x < 0 || y < 0 || x >= w || y >= h || a <= 0) return; unsigned char* p = &px[(size_t(y) * w + x) * 4]; a = (std::min)(a, 1.0f); const float k = 1 - a;
        p[0] = (unsigned char)(p[0] * k + (c >> 16 & 255) * a + .5f); p[1] = (unsigned char)(p[1] * k + (c >> 8 & 255) * a + .5f); p[2] = (unsigned char)(p[2] * k + (c & 255) * a + .5f); p[3] = (unsigned char)(p[3] * k + 255 * a + .5f);
    }
    void box(float x0, float y0, float x1, float y1, float r, unsigned c, float a = 1) {
        for (int y = int(y0); y < int(ceilf(y1)); ++y) for (int x = int(x0); x < int(ceilf(x1)); ++x) { const float cx = x + .5f, cy = y + .5f, dx = (std::max)({x0 + r - cx, cx - (x1 - r), 0.0f}), dy = (std::max)({y0 + r - cy, cy - (y1 - r), 0.0f}); dot(x, y, c, a * (std::min)(1.0f, (std::max)(0.0f, r - sqrtf(dx * dx + dy * dy) + .5f))); }
    }
    float width(const std::string& s, float size, bool bold) { Font& f = font(bold); if (!f.ok) return 0; const float k = stbtt_ScaleForMappingEmToPixels(&f.info, size); float x = 0; for (int c : letters(s)) { int a, b; stbtt_GetCodepointHMetrics(&f.info, c, &a, &b); x += a * k; } return x; }
    void text(const std::string& s, float x, float base, float size, bool bold, unsigned c) {
        Font& f = font(bold); if (!f.ok) return; const float k = stbtt_ScaleForMappingEmToPixels(&f.info, size);
        for (int ch : letters(s)) { int adv, lsb, bw, bh, ox, oy; stbtt_GetCodepointHMetrics(&f.info, ch, &adv, &lsb); const float fx = x - floorf(x);
            if (unsigned char* b = stbtt_GetCodepointBitmapSubpixel(&f.info, k, k, fx, 0, ch, &bw, &bh, &ox, &oy)) { for (int j = 0; j < bh; ++j) for (int i = 0; i < bw; ++i) dot(int(floorf(x)) + ox + i, int(base) + oy + j, c, b[j * bw + i] / 255.0f); stbtt_FreeBitmap(b, nullptr); }
            x += adv * k; }
    }
};
}
