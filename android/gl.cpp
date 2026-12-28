#include "gl.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <cstring>
#include <vector>
#include <string>
#include <unordered_map>
#define EGLAPI
#define GL_APICALL
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include "../loader/elf_loader.h"
#include "blob.h"
#include "kernel.h"
namespace {
struct Entry { const char *name, *symbol; void** real; void* wrapper; };
#include "gl_table.inc"
rxgl::Config g; std::unordered_map<std::string, void*> g_map; unsigned long long g_frames; EGLSurface g_surface; EGLConfig g_config; bool g_parked;
void say(std::string const& s) { if (g.log) g.log(s); }
std::string hex(int v) { char b[16]; snprintf(b, sizeof b, "0x%X", v); return b; }

SYSV EGLDisplay x_eglGetDisplay(EGLNativeDisplayType) { rx::ForeignStack fs;
    const EGLAttrib a[] = {0x3203 /* ANGLE platform type */, 0x3208 /* Direct3D 11 */, 0x3209 /* device type */, 0x320A /* hardware, never the software one */, EGL_NONE};
    EGLDisplay d = p_eglGetPlatformDisplay(0x3202 /* ANGLE */, EGL_DEFAULT_DISPLAY, a); if (!d) say("graphics: no display, error " + hex(p_eglGetError())); return d;
}
SYSV EGLSurface x_eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType, const EGLint* attr) { rx::ForeignStack fs;
    if (g_surface && g_parked) { if (c == g_config) { g_parked = false; return g_surface; } p_eglDestroySurface(d, g_surface); g_surface = EGL_NO_SURFACE; } // see x_eglDestroySurface
    EGLSurface s = EGL_NO_SURFACE; EGLint err = 0;
    auto make = [&] {
        if (g.window) s = p_eglCreateWindowSurface(d, c, static_cast<EGLNativeWindowType>(g.window), attr);
        else { const EGLint pa[] = {EGL_WIDTH, g.width, EGL_HEIGHT, g.height, EGL_NONE}; s = p_eglCreatePbufferSurface(d, c, pa); }
        if (!s) err = p_eglGetError();
    };
    for (int i = 0; !s && i < 20; ++i) { if (i) { p_glFinish(); Sleep(50); } if (g.window && g.on_window_thread) g.on_window_thread(make); else make(); } // a CoreWindow is best touched on its own thread
    say(s ? std::string("graphics: the engine has its drawing surface") : "graphics: no surface, error " + hex(err)); g_surface = s; g_config = c; g_parked = false; return s;
}
SYSV EGLBoolean x_eglChooseConfig(EGLDisplay d, const EGLint* a, EGLConfig* c, EGLint n, EGLint* got) { rx::ForeignStack fs;
    // Off screen, ask for configurations that also allow a pbuffer.
    EGLint b[64]; int k = 0; bool surface = false; for (; a && a[0] != EGL_NONE && k < 58; a += 2) { b[k++] = a[0]; b[k++] = a[0] == EGL_SURFACE_TYPE ? (surface = true, g.window ? a[1] : a[1] | EGL_PBUFFER_BIT) : a[1]; }
    if (!surface && !g.window) { b[k++] = EGL_SURFACE_TYPE; b[k++] = EGL_PBUFFER_BIT; } b[k] = EGL_NONE; return p_eglChooseConfig(d, b, c, n, got);
}
// ---- pictures drawn over the engine's own: a QR card, typed text ----
struct Picture { std::vector<unsigned char> px; int w = 0, h = 0, x = 0, y = 0; unsigned version = 0; }; Picture g_pictures[2]; SRWLOCK g_pictureLock = SRWLOCK_INIT; std::atomic<int> g_shown{0};
void overlay(EGLDisplay d, EGLSurface s) {
    if (!g_shown) return; static EGLContext made; static GLuint prog, vao, tex[2]; static GLint where, pic; static unsigned have[2]; EGLint W = 0, H = 0; p_eglQuerySurface(d, s, EGL_WIDTH, &W); p_eglQuerySurface(d, s, EGL_HEIGHT, &H); if (W <= 0 || H <= 0) return;
    // Everything touched is put back, so the engine never notices.
    GLint oProg, oVao, oTex, oUnit, oSampler, oFb, oView[4], oUnpack, oAlign, oRow, oSkipR, oSkipP, bs, bd, as, ad, ec, ea; GLboolean mask[4]; const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_RASTERIZER_DISCARD, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE}; GLboolean on[8];
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &oProg); p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oVao); p_glGetIntegerv(GL_ACTIVE_TEXTURE, &oUnit); p_glActiveTexture(GL_TEXTURE0); p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &oTex); p_glGetIntegerv(GL_SAMPLER_BINDING, &oSampler); p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oFb); p_glGetIntegerv(GL_VIEWPORT, oView);
    p_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &oUnpack); p_glGetIntegerv(GL_UNPACK_ALIGNMENT, &oAlign); p_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &oRow); p_glGetIntegerv(GL_UNPACK_SKIP_ROWS, &oSkipR); p_glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &oSkipP);
    p_glGetIntegerv(GL_BLEND_SRC_RGB, &bs); p_glGetIntegerv(GL_BLEND_DST_RGB, &bd); p_glGetIntegerv(GL_BLEND_SRC_ALPHA, &as); p_glGetIntegerv(GL_BLEND_DST_ALPHA, &ad); p_glGetIntegerv(GL_BLEND_EQUATION_RGB, &ec); p_glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &ea); p_glGetBooleanv(GL_COLOR_WRITEMASK, mask); for (int i = 0; i < 8; ++i) on[i] = p_glIsEnabled(caps[i]);
    if (EGLContext c = p_eglGetCurrentContext(); c != made) { // the engine may start over with a new context, which holds none of our objects
        made = c; have[0] = have[1] = 0; auto shader = [](GLenum t, const char* src) { GLuint x = p_glCreateShader(t); p_glShaderSource(x, 1, &src, nullptr); p_glCompileShader(x); return x; };
        prog = p_glCreateProgram(); p_glAttachShader(prog, shader(GL_VERTEX_SHADER, "#version 300 es\nuniform vec4 r; out vec2 t; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); t = p; gl_Position = vec4(mix(r.xy, r.zw, p), 0.0, 1.0); }"));
        p_glAttachShader(prog, shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float; uniform sampler2D p; in vec2 t; out vec4 c; void main() { c = texture(p, t); }")); p_glLinkProgram(prog); GLint ok = 0; p_glGetProgramiv(prog, GL_LINK_STATUS, &ok); if (!ok) say("graphics: the overlay cannot be drawn");
        where = p_glGetUniformLocation(prog, "r"); pic = p_glGetUniformLocation(prog, "p"); p_glGenVertexArrays(1, &vao); p_glGenTextures(2, tex);
    }
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); p_glViewport(0, 0, W, H); for (GLenum c : caps) p_glDisable(c); p_glEnable(GL_BLEND); p_glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); p_glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD); p_glColorMask(1, 1, 1, 1); p_glUseProgram(prog); p_glUniform1i(pic, 0); p_glBindVertexArray(vao); p_glBindSampler(0, 0);
    AcquireSRWLockExclusive(&g_pictureLock);
    for (int i = 0; i < 2; ++i) { Picture& q = g_pictures[i]; if (!q.w) continue; p_glBindTexture(GL_TEXTURE_2D, tex[i]);
        if (have[i] != q.version) { have[i] = q.version; p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1); p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); p_glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, q.w, q.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, q.px.data()); }
        p_glUniform4f(where, 2.0f * q.x / W - 1, 1 - 2.0f * q.y / H, 2.0f * (q.x + q.w) / W - 1, 1 - 2.0f * (q.y + q.h) / H); p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
    ReleaseSRWLockExclusive(&g_pictureLock);
    for (int i = 0; i < 8; ++i) (on[i] ? p_glEnable : p_glDisable)(caps[i]); p_glBlendFuncSeparate(bs, bd, as, ad); p_glBlendEquationSeparate(ec, ea); p_glColorMask(mask[0], mask[1], mask[2], mask[3]); p_glBindTexture(GL_TEXTURE_2D, oTex); p_glBindSampler(0, oSampler); p_glActiveTexture(oUnit); p_glBindVertexArray(oVao); p_glUseProgram(oProg); p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oFb); p_glViewport(oView[0], oView[1], oView[2], oView[3]);
    p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, oUnpack); p_glPixelStorei(GL_UNPACK_ALIGNMENT, oAlign); p_glPixelStorei(GL_UNPACK_ROW_LENGTH, oRow); p_glPixelStorei(GL_UNPACK_SKIP_ROWS, oSkipR); p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, oSkipP);
}
#ifdef RX_STATS // measuring builds only: calls that hold a drawing thread for 4 ms or more, which is where shaders get compiled
std::atomic<int> g_slow; std::atomic<long long> g_slowUs; struct Slow { LARGE_INTEGER a; Slow() { QueryPerformanceCounter(&a); } ~Slow() { LARGE_INTEGER b, q; QueryPerformanceCounter(&b); QueryPerformanceFrequency(&q); const long long us = (b.QuadPart - a.QuadPart) * 1000000 / q.QuadPart; if (us >= 4000) { ++g_slow; g_slowUs += us; } } };
SYSV void s_link(GLuint p) { rx::ForeignStack fs; Slow s; p_glLinkProgram(p); } SYSV void s_compile(GLuint p) { rx::ForeignStack fs; Slow s; p_glCompileShader(p); } SYSV void s_getp(GLuint p, GLenum n, GLint* v) { rx::ForeignStack fs; Slow s; p_glGetProgramiv(p, n, v); } SYSV void s_gets(GLuint p, GLenum n, GLint* v) { rx::ForeignStack fs; Slow s; p_glGetShaderiv(p, n, v); }
SYSV void s_de(GLenum m, GLsizei n, GLenum t, const void* i) { rx::ForeignStack fs; Slow s; p_glDrawElements(m, n, t, i); } SYSV void s_dei(GLenum m, GLsizei n, GLenum t, const void* i, GLsizei c) { rx::ForeignStack fs; Slow s; p_glDrawElementsInstanced(m, n, t, i, c); } SYSV void s_da(GLenum m, GLint f, GLsizei n) { rx::ForeignStack fs; Slow s; p_glDrawArrays(m, f, n); } SYSV void s_use(GLuint p) { rx::ForeignStack fs; Slow s; p_glUseProgram(p); }
#endif
// Says once which graphics processor Rokori's drawing really runs on, as Direct3D itself reports it.
void name_gpu(EGLDisplay d) {
    static bool done; if (done) return; done = true; auto s = [](GLenum n) { auto* p = reinterpret_cast<const char*>(p_glGetString(n)); return std::string(p ? p : "?"); }; say("graphics: Rokori sees " + s(GL_VENDOR) + ", " + s(GL_RENDERER) + ", " + s(GL_VERSION));
    EGLAttrib v = 0, dev = 0; if (!p_eglQueryDisplayAttribEXT || !p_eglQueryDeviceAttribEXT || !p_eglQueryDisplayAttribEXT(d, 0x322C /* its device */, &v) || !p_eglQueryDeviceAttribEXT(reinterpret_cast<EGLDeviceEXT>(v), 0x33A1 /* as ID3D11Device */, &dev) || !dev) { say("graphics: the device could not be asked for its name"); return; }
    auto* d3 = reinterpret_cast<ID3D11Device*>(dev); IDXGIDevice* x = nullptr; IDXGIAdapter* a = nullptr; IDXGIAdapter1* a1 = nullptr; DXGI_ADAPTER_DESC1 i{}; if (SUCCEEDED(d3->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x)))) { if (SUCCEEDED(x->GetAdapter(&a))) { if (SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a1)))) { a1->GetDesc1(&i); a1->Release(); } a->Release(); } x->Release(); }
    char n[256] = ""; WideCharToMultiByte(CP_UTF8, 0, i.Description, -1, n, sizeof n, nullptr, nullptr); const bool soft = i.Flags & 2 || (i.VendorId == 0x1414 && i.DeviceId == 0x8C); say(std::string("graphics: hardware acceleration ") + (soft ? "NO, this is Windows' software renderer: " : "yes: ") + n + ", vendor " + hex(int(i.VendorId)) + ", device " + hex(int(i.DeviceId)) + ", feature level " + hex(int(d3->GetFeatureLevel())) + ", memory " + std::to_string(i.DedicatedVideoMemory >> 20) + " + " + std::to_string(i.SharedSystemMemory >> 20) + " MB");
}
// How evenly frames arrive, which an average hides. Only while something moves: an idle menu redraws once a second by itself.
void pacing(unsigned long long before, unsigned long long after) {
    static unsigned long long last, hz; static float gap[600], held[600]; static int n, told; if (!hz) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); hz = f.QuadPart; } auto ms = [](unsigned long long t) { return float(t * 1000.0 / hz); };
    if (last) { const float g = ms(after - last); if (g > 500) n = 0; else { gap[n] = g; held[n++] = ms(after - before); } } last = after; if (n < 600) return; n = 0; float sum = 0, wait = 0, prev = gap[0], uneven = 0; int late = 0; for (int i = 0; i < 600; ++i) { sum += gap[i]; wait += held[i]; uneven += fabsf(gap[i] - prev); prev = gap[i]; }
    std::sort(gap, gap + 600); const float mid = gap[300]; for (float g : gap) late += g > mid * 1.5f; if (sum > 30000 || told++ > 60) return; int found, missed, added; rx::blob_counts(found, missed, added); static int before_; const int fresh = missed - before_; before_ = missed; char b[240]; snprintf(b, sizeof b, "pacing: %.1f FPS, usual %.1f ms, 1%% slowest %.1f, worst %.1f, late %d of 600, change from frame to frame %.1f ms, waiting for the screen %.1f ms, new shaders %d", 600000 / sum, mid, gap[594], gap[599], late, uneven / 600, wait / 600, fresh); say(b);
}
SYSV EGLBoolean x_eglSwapBuffers(EGLDisplay d, EGLSurface s) { rx::ForeignStack fs;
    if (s == g_surface) { name_gpu(d); overlay(d, s); }
#ifdef RX_STATS
    static int told; if (++told % 30 == 0) { int f, m, n; rx::blob_counts(f, m, n); say("shaders: used again " + std::to_string(f) + ", not found " + std::to_string(m) + ", added " + std::to_string(n) + "; slow drawing calls " + std::to_string(g_slow) + ", " + std::to_string(g_slowUs / 1000) + " ms"); }
#endif
 if (g.frame && s == g_surface) g.frame(++g_frames);
    LARGE_INTEGER t0, t1; QueryPerformanceCounter(&t0); EGLBoolean r = p_eglSwapBuffers(d, s); QueryPerformanceCounter(&t1); if (s == g_surface) pacing(t0.QuadPart, t1.QuadPart); if (!r) { static int told; if (told++ < 5) say("graphics: a frame was not shown, error " + hex(p_eglGetError())); } return r;
}
// The engine takes the whole of its graphics down and up again whenever a game is entered or left: context, surface, eglTerminate. A phone does that
// cheaply. Here it means a new Direct3D device and a new swap chain on a window that may still be held by the old one, which Windows then refuses, and every
// compiled shader is lost. So the device and the window's surface stay, and the engine gets the same ones back. Contexts, with all they own, really go.
SYSV EGLBoolean x_eglDestroySurface(EGLDisplay d, EGLSurface s) { rx::ForeignStack fs; if (s && s == g_surface) { g_parked = true; return EGL_TRUE; } return p_eglDestroySurface(d, s); }
SYSV EGLBoolean x_eglTerminate(EGLDisplay) { return EGL_TRUE; }
void EGLAPIENTRY keep_blob(const void* k, EGLsizeiANDROID ks, const void* v, EGLsizeiANDROID vs) { rx::blob_set(k, ks, v, vs); }
EGLsizeiANDROID EGLAPIENTRY find_blob(const void* k, EGLsizeiANDROID ks, void* v, EGLsizeiANDROID vs) { return EGLsizeiANDROID(rx::blob_get(k, ks, v, vs)); }
// Rokori marks every shader as one it will keep itself, so that ANGLE does not; then it keeps one or two. Without the mark ANGLE hands us all of them.
SYSV void x_glProgramParameteri(GLuint p, GLenum n, GLint v) { rx::ForeignStack fs; if (n != GL_PROGRAM_BINARY_RETRIEVABLE_HINT) p_glProgramParameteri(p, n, v); }
SYSV EGLBoolean x_eglInitialize(EGLDisplay d, EGLint* a, EGLint* b) { rx::ForeignStack fs;
    const EGLBoolean r = p_eglInitialize(d, a, b); static bool once; if (r && !once) { once = true;
#ifdef RX_STATS
        if (auto* q = reinterpret_cast<const char* (*)(EGLDisplay, EGLint, EGLint)>(GetProcAddress(static_cast<HMODULE>(g.angle), "EGL_QueryStringiANGLE"))) { EGLAttrib n = 0; p_eglQueryDisplayAttribEXT(d, 0x3465, &n); std::string on; for (int i = 0; i < int(n); ++i) { const char *k = q(d, 0x3460, i), *v = q(d, 0x3464, i); if (k && v && !strcmp(v, "enabled")) on += std::string(k) + " "; } say("features on (of " + std::to_string(n) + "): " + on); }
#endif
        const char* x = p_eglQueryString(d, EGL_EXTENSIONS); if (x && strstr(x, "EGL_ANDROID_blob_cache") && p_eglSetBlobCacheFuncsANDROID) { rx::blob_open(rx::host_file("/data/cache/compiled-shaders.bin"), g.log); p_eglSetBlobCacheFuncsANDROID(d, keep_blob, find_blob); } else say("shaders: ANGLE offers no way to keep them"); } return r;
}
SYSV void* x_eglGetProcAddress(const char* n) { rx::ForeignStack fs; void* p = rxgl::resolve(n); if (!p) say(std::string("graphics: ") + n + " is not offered"); return p; }
}
namespace rxgl {
bool start(Config const& c, std::string& err) {
    g = c; if (!c.angle) { err = "ANGLE is not loaded"; return false; }
    for (auto& e : kTable) { *e.real = reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(c.angle), e.symbol)); if (*e.real) g_map[e.name] = e.wrapper; }
    if (!p_eglGetPlatformDisplay || !p_eglSwapBuffers) { err = "ANGLE lacks a function"; return false; }
    g_map["eglGetDisplay"] = reinterpret_cast<void*>(&x_eglGetDisplay); g_map["eglCreateWindowSurface"] = reinterpret_cast<void*>(&x_eglCreateWindowSurface);
    g_map["eglChooseConfig"] = reinterpret_cast<void*>(&x_eglChooseConfig); g_map["eglDestroySurface"] = reinterpret_cast<void*>(&x_eglDestroySurface); g_map["glProgramParameteri"] = reinterpret_cast<void*>(&x_glProgramParameteri); g_map["eglTerminate"] = reinterpret_cast<void*>(&x_eglTerminate); g_map["eglInitialize"] = reinterpret_cast<void*>(&x_eglInitialize);
    g_map["eglSwapBuffers"] = reinterpret_cast<void*>(&x_eglSwapBuffers); g_map["eglGetProcAddress"] = reinterpret_cast<void*>(&x_eglGetProcAddress);
#ifdef RX_STATS
    g_map["glLinkProgram"] = reinterpret_cast<void*>(&s_link); g_map["glCompileShader"] = reinterpret_cast<void*>(&s_compile); g_map["glGetProgramiv"] = reinterpret_cast<void*>(&s_getp); g_map["glGetShaderiv"] = reinterpret_cast<void*>(&s_gets); g_map["glDrawElements"] = reinterpret_cast<void*>(&s_de); g_map["glDrawElementsInstanced"] = reinterpret_cast<void*>(&s_dei); g_map["glDrawArrays"] = reinterpret_cast<void*>(&s_da); g_map["glUseProgram"] = reinterpret_cast<void*>(&s_use);
#endif
    return true;
}
void* resolve(const char* n) { auto it = g_map.find(n); return it == g_map.end() ? nullptr : it->second; }
void show(int slot, const unsigned char* px, int w, int h, int x, int y) {
    AcquireSRWLockExclusive(&g_pictureLock); static unsigned version; Picture& q = g_pictures[slot]; if (px) { q.px.assign(px, px + size_t(w) * h * 4); q.w = w; q.h = h; q.x = x; q.y = y; q.version = ++version; } else { q.px.clear(); q.w = 0; } g_shown = (g_pictures[0].w != 0) + (g_pictures[1].w != 0); ReleaseSRWLockExclusive(&g_pictureLock);
}
int width() { return g.width; } int height() { return g.height; }
bool screenshot(int& w, int& h, std::string& px) {
    EGLDisplay d = p_eglGetCurrentDisplay(); if (!p_eglQuerySurface(d, g_surface, EGL_WIDTH, &w) || !p_eglQuerySurface(d, g_surface, EGL_HEIGHT, &h)) return false;
    GLint fb = 0; p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fb); p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0); px.resize(size_t(w) * h * 4); p_glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data()); p_glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(fb)); return true;
}
}
