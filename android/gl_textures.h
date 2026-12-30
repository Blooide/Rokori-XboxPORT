// ETC2 textures become BC7 on their way to the graphics chip: see etc2bc.h for why. Part of gl.cpp, after gl_buffers.h.
#include "etc2bc.h"
// A few helpers for large pictures. The caller works too, so a busy machine only makes it slower, never stuck.
struct Helpers {
    SRWLOCK one = SRWLOCK_INIT; volatile long round = 0, left = 0; std::atomic<size_t> next{0}; std::atomic<int> inside{0}; size_t blocks = 0; const uint8_t* from = nullptr; uint8_t* to = nullptr; etc2bc::Kind kind{}; int count = 0; static constexpr size_t kPiece = 192;
    void work() { const size_t size = kind == etc2bc::Rgba ? 16 : 8; for (size_t i; (i = next.fetch_add(kPiece)) < blocks;) { const size_t n = (std::min)(kPiece, blocks - i); etc2bc::convert(kind, from + i * size, to + i * 16, n); if (InterlockedExchangeAdd(&left, -long(n)) == long(n)) WakeByAddressAll(const_cast<long*>(&left)); } }
    static DWORD WINAPI main(void* p) { auto& h = *static_cast<Helpers*>(p); long seen = 0; for (;;) { while (h.round == seen) WaitOnAddress(&h.round, &seen, sizeof seen, INFINITE); seen = h.round; ++h.inside; if (h.left > 0) h.work(); --h.inside; } }
    void run(etc2bc::Kind k, const uint8_t* a, uint8_t* b, size_t n) {
        if (n <= kPiece * 2) { etc2bc::convert(k, a, b, n); return; } AcquireSRWLockExclusive(&one);
        if (!count) { count = (std::max)(1, (std::min)(5, rx::core_count() - 2)); for (int i = 0; i < count; ++i) if (HANDLE t = CreateThread(nullptr, 0, main, this, 0, nullptr)) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(t); } }
        while (inside) SwitchToThread(); // a helper of the last picture that was late must not see this one half set
        kind = k; from = a; to = b; blocks = n; next = 0; InterlockedExchange(&left, long(n)); /* last: a helper that wakes late starts on seeing it */ InterlockedIncrement(&round); WakeByAddressAll(const_cast<long*>(&round)); work(); for (long v; (v = left) > 0;) WaitOnAddress(&left, &v, sizeof v, INFINITE); ReleaseSRWLockExclusive(&one);
    }
};
Helpers& helpers() { static auto* h = new Helpers; return *h; }
bool etc2(GLenum f, etc2bc::Kind& k, GLenum& bc7) {
    switch (f) { case GL_COMPRESSED_RGB8_ETC2: k = etc2bc::Rgb; bc7 = 0x8E8C; return true; case GL_COMPRESSED_SRGB8_ETC2: k = etc2bc::Rgb; bc7 = 0x8E8D; return true; case GL_COMPRESSED_RGB8_PUNCHTHROUGH_ALPHA1_ETC2: k = etc2bc::RgbA1; bc7 = 0x8E8C; return true;
        case GL_COMPRESSED_SRGB8_PUNCHTHROUGH_ALPHA1_ETC2: k = etc2bc::RgbA1; bc7 = 0x8E8D; return true; case GL_COMPRESSED_RGBA8_ETC2_EAC: k = etc2bc::Rgba; bc7 = 0x8E8C; return true; case GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC: k = etc2bc::Rgba; bc7 = 0x8E8D; return true; default: return false; }
}
GLuint texture_on(GLenum t) { GLint n = 0; p_glGetIntegerv(t == GL_TEXTURE_2D ? GL_TEXTURE_BINDING_2D : t == GL_TEXTURE_2D_ARRAY ? GL_TEXTURE_BINDING_2D_ARRAY : t == GL_TEXTURE_3D ? GL_TEXTURE_BINDING_3D : GL_TEXTURE_BINDING_CUBE_MAP, &n); return GLuint(n); }
Buffers* converting() { Buffers* b = here(); return b && b->bc7 && !g_plainBuffers ? b : nullptr; }
// How many levels a new texture gets as BC7; 0: it stays as it was. Direct3D takes block-compressed pictures only in whole blocks of 4x4, and quietly drops
// what is written to the smallest levels, 2x2 and 1x1. So those are left out: nobody sees the difference to 4x4. Sizes for which that would leave out more
// than specks keep the old way. Only for textures made with glTexStorage, as the engine makes them: there the number of levels is settled at once.
int bc7_levels(GLsizei levels, GLsizei w, GLsizei h) { int n = 0; while (n < levels && !((w >> n) & 3) && !((h >> n) & 3) && w >> n && h >> n) ++n; return n == levels || (n && (std::max)(w, h) >> (n - 1) <= 16) ? n : 0; }
int adopt(Buffers& b, GLenum target, GLenum f, GLsizei levels, GLsizei w, GLsizei h, GLenum& bc7) { etc2bc::Kind k; const GLuint id = texture_on(target); const int n = id && etc2(f, k, bc7) && w > 0 && h > 0 && levels > 0 && levels < 32 ? bc7_levels(levels, w, h) : 0; if (n) b.bc7s[id] = n; else b.bc7s.erase(id); return n; }
template <class Up> bool converted(GLenum target, GLint level, GLenum f, GLsizei w, GLsizei h, GLsizei d, GLsizei size, const void* data, Up up) {
    Buffers* b = converting(); etc2bc::Kind k; GLenum bc7; if (!b || b->bc7s.empty() || !etc2(f, k, bc7)) return false; const auto it = b->bc7s.find(texture_on(target)); if (it == b->bc7s.end()) return false;
    const size_t n = size_t((w + 3) / 4) * size_t((h + 3) / 4) * size_t(d); if (w <= 0 || h <= 0 || d <= 0 || size_t(size) != n * (k == etc2bc::Rgba ? 16 : 8)) return false; /* wrong anyway: ANGLE says so */ if (level >= it->second && level < 32) return true; // left out
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0); static thread_local std::vector<uint8_t> room; if (room.size() < n * 16) room.resize(n * 16);
    GLint from = 0; p_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &from); if (from) { data = p_glMapBufferRange(GL_PIXEL_UNPACK_BUFFER, GLintptr(data), size, GL_MAP_READ_BIT); if (!data) return false; }
    if (data) helpers().run(k, static_cast<const uint8_t*>(data), room.data(), n); if (from) { p_glUnmapBuffer(GL_PIXEL_UNPACK_BUFFER); p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); }
    up(bc7, GLsizei(n * 16), data ? room.data() : nullptr); if (from) p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, GLuint(from)); if (room.size() > 8 << 20) std::vector<uint8_t>().swap(room);
    QueryPerformanceCounter(&t1); g_texTime += t1.QuadPart - t0.QuadPart; g_texTotal += t1.QuadPart - t0.QuadPart; g_texBlocks += (long long)(n); return true;
}
// These run on the drawing thread: see gl_front.h.
struct TextureClock { LARGE_INTEGER a; size_t n; TextureClock(size_t blocks) : n(blocks * 4) { QueryPerformanceCounter(&a); } ~TextureClock() { LARGE_INTEGER b; QueryPerformanceCounter(&b); g_texTime += b.QuadPart - a.QuadPart; g_texTotal += b.QuadPart - a.QuadPart; g_texBlocks += (long long)(n); } }; // blocks of 4x4 at 32 bits a pixel
void storage_2d(GLenum t, GLsizei levels, GLenum f, GLsizei w, GLsizei h) { GLenum bc7; Buffers* b = converting(); const int n = b ? adopt(*b, t, f, levels, w, h, bc7) : 0; p_glTexStorage2D(t, n ? n : levels, n ? bc7 : f, w, h); }
void storage_3d(GLenum t, GLsizei levels, GLenum f, GLsizei w, GLsizei h, GLsizei d) { GLenum bc7; Buffers* b = t == GL_TEXTURE_2D_ARRAY ? converting() : nullptr; const int n = b ? adopt(*b, t, f, levels, w, h, bc7) : 0; p_glTexStorage3D(t, n ? n : levels, n ? bc7 : f, w, h, d); }
void compressed_2d(GLenum t, GLint level, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei n, const void* p) { if (!converted(t, level, f, w, h, 1, n, p, [&](GLenum g, GLsizei m, const void* q) { p_glCompressedTexSubImage2D(t, level, x, y, w, h, g, m, q); })) p_glCompressedTexSubImage2D(t, level, x, y, w, h, f, n, p); }
void compressed_3d(GLenum t, GLint level, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLsizei n, const void* p) { if (!converted(t, level, f, w, h, d, n, p, [&](GLenum g, GLsizei m, const void* q) { p_glCompressedTexSubImage3D(t, level, x, y, z, w, h, d, g, m, q); })) p_glCompressedTexSubImage3D(t, level, x, y, z, w, h, d, f, n, p); }
void delete_textures(GLsizei n, const GLuint* ids) { if (Buffers* b = here(); b && !b->bc7s.empty()) for (GLsizei i = 0; ids && i < n; ++i) b->bc7s.erase(ids[i]); p_glDeleteTextures(n, ids); }
