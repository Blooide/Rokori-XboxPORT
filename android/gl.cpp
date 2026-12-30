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
#include <memory>
#include <unordered_map>
#include <unordered_set>
#include <type_traits>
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
#include "page.h"
#include "cores.h"
#include "direct12.h"
namespace {
struct Entry { const char *name, *symbol; void **real, **used; void *wrapper, *queued; }; // see gl_stream.h: used is real, or queued
#ifdef RX_STATS // measuring builds only: how often each function is called, and how long it holds the caller
struct GlTime { static inline std::atomic<long long> n[1400], t[1400]; int k; LARGE_INTEGER a; GlTime(int i) : k(i) { QueryPerformanceCounter(&a); } ~GlTime() { LARGE_INTEGER b; QueryPerformanceCounter(&b); ++n[k]; t[k] += b.QuadPart - a.QuadPart; } };
#define RXGL(i) GlTime rxgl(i)
#else
#define RXGL(i)
#endif
#include "gl_stream.h"
#include "gl_table.inc"
rxgl::Config g; std::unordered_map<std::string, void*> g_map; unsigned long long g_frames; EGLSurface g_surface; EGLConfig g_config; bool g_parked;
void say(std::string const& s) { if (g.log) g.log(s); }
std::string hex(int v) { char b[16]; snprintf(b, sizeof b, "0x%X", v); return b; }

// Whether ANGLE draws on our own small Direct3D 11 (see direct12.h) or on Windows' one, as before. The new way is taken back by itself: a start that never got
// as far as 300 frames counts as failed, and after two such starts, or one lost device, this version of the app keeps to the old way. Once it has worked
// here, such a start is more likely the player leaving early, and it takes five in a row. A trial of a new Rokori does not count: that has its own notes.
bool g_on12; int g_interval = 1; std::wstring note_file() { return rx::host_file("/data/cache/direct12.txt"); } const char kTry[] = "1.0.3"; std::atomic<unsigned long long> g_trouble{0}; // since when the graphics failed and nothing was drawn; // the layer's version, not the app's: change it when the layer changes
struct Note { int failed = 0; bool worked = false, any = false; int most() const { return worked ? 5 : 2; } };
Note note_read() { char b[64] = ""; HANDLE h = CreateFile2(note_file().c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); if (h == INVALID_HANDLE_VALUE) return {}; DWORD n = 0; ReadFile(h, b, sizeof b - 1, &n, nullptr); CloseHandle(h); char v[32] = ""; int k = 0, w = 0; const int got = sscanf_s(b, "%31s %d %d", v, 32u, &k, &w); if (got < 2 || strcmp(v, kTry)) return {}; return {k, w == 1 || k == 0, true}; }
void note_write(int k, bool worked) { HANDLE h = CreateFile2(note_file().c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (h == INVALID_HANDLE_VALUE) return; const std::string t = std::string(kTry) + " " + std::to_string(k) + (worked ? " 1\n" : " 0\n"); DWORD n; WriteFile(h, t.data(), DWORD(t.size()), &n, nullptr); CloseHandle(h); }
EGLDisplay display12() {
    static EGLDisplay d; static bool tried; if (tried) return d; tried = true; if (!g.direct12) { say("graphics: the old way over Direct3D 11, as chosen"); return EGL_NO_DISPLAY; } const Note was = g.direct12 < 0 ? note_read() : Note{}; if (was.failed >= was.most()) { say("graphics: Direct3D 12 failed before, so the old way over Direct3D 11"); return EGL_NO_DISPLAY; }
    if (g.direct12 < 0 && !g.trial) note_write(was.failed + 1, was.worked); std::string err; rx12::Setup s; s.window = g.window; s.width = g.width; s.height = g.height; s.on_window_thread = g.on_window_thread; s.log = g.log;
    if (!rx12::start(s, err)) { say("graphics: Direct3D 12 cannot be used (" + err + "), so the old way over Direct3D 11"); if (g.direct12 < 0) note_write(9, false); /* it would fail again */ g_trouble = GetTickCount64(); return EGL_NO_DISPLAY; }
    const EGLDeviceEXT e = p_eglCreateDeviceANGLE ? p_eglCreateDeviceANGLE(0x33A1 /* a Direct3D 11 device */, rx12::device(), nullptr) : nullptr; d = e ? p_eglGetPlatformDisplay(0x313F /* that device */, e, nullptr) : EGL_NO_DISPLAY; if (!d) { say("graphics: ANGLE does not take our device, error " + hex(p_eglGetError())); if (g.direct12 < 0) note_write(9, false); g_trouble = GetTickCount64(); return d; } g_on12 = true; return d;
}
SYSV EGLDisplay x_eglGetDisplay(EGLNativeDisplayType) { rx::ForeignStack fs; if (EGLDisplay own = display12()) return own;
    const EGLAttrib a[] = {0x3203 /* ANGLE platform type */, 0x3208 /* Direct3D 11 */, 0x3209 /* device type */, 0x320A /* hardware, never the software one */, EGL_NONE};
    EGLDisplay d = p_eglGetPlatformDisplay(0x3202 /* ANGLE */, EGL_DEFAULT_DISPLAY, a); if (!d) say("graphics: no display, error " + hex(p_eglGetError())); return d;
}
SYSV EGLSurface x_eglCreateWindowSurface(EGLDisplay d, EGLConfig c, EGLNativeWindowType, const EGLint* attr) { rx::ForeignStack fs;
    if (g_surface && g_parked) { if (c == g_config) { g_parked = false; return g_surface; } p_eglDestroySurface(d, g_surface); g_surface = EGL_NO_SURFACE; } // see x_eglDestroySurface
    EGLSurface s = EGL_NO_SURFACE; EGLint err = 0;
    auto make = [&] {
        if (g_on12) { const EGLint none[] = {EGL_NONE}; s = p_eglCreatePbufferFromClientBuffer(d, 0x33A3 /* a Direct3D texture */, reinterpret_cast<EGLClientBuffer>(rx12::surface()), c, none); }
        else if (g.window) s = p_eglCreateWindowSurface(d, c, static_cast<EGLNativeWindowType>(g.window), attr);
        else { const EGLint pa[] = {EGL_WIDTH, g.width, EGL_HEIGHT, g.height, EGL_NONE}; s = p_eglCreatePbufferSurface(d, c, pa); }
        if (!s) err = p_eglGetError();
    };
    for (int i = 0; !s && i < 20; ++i) { if (i) { p_glFinish(); Sleep(50); } if (g.window && g.on_window_thread && !g_on12) g.on_window_thread(make); else make(); } // a CoreWindow is best touched on its own thread
    say(s ? std::string("graphics: the engine has its drawing surface") : "graphics: no surface, error " + hex(err)); g_surface = s; g_config = c; g_parked = false; return s;
}
SYSV EGLBoolean x_eglChooseConfig(EGLDisplay d, const EGLint* a, EGLConfig* c, EGLint n, EGLint* got) { rx::ForeignStack fs;
    // Off screen, ask for configurations that also allow a pbuffer.
    EGLint b[64]; int k = 0; bool surface = false; for (; a && a[0] != EGL_NONE && k < 58; a += 2) { b[k++] = a[0]; b[k++] = a[0] == EGL_SURFACE_TYPE ? (surface = true, g.window && !g_on12 ? a[1] : a[1] | EGL_PBUFFER_BIT) : a[1]; }
    if (!surface && (!g.window || g_on12)) { b[k++] = EGL_SURFACE_TYPE; b[k++] = EGL_PBUFFER_BIT; } b[k] = EGL_NONE; return p_eglChooseConfig(d, b, c, n, got);
}
#include "gl_buffers.h"
#include "gl_textures.h"
// ---- frames, across the two threads ----
unsigned long long g_sent; std::atomic<unsigned long long> g_shownFrames{0}; bool g_deep; // frames handed over (the engine's side) and shown; whether the engine may be a frame ahead
bool wait_shown(unsigned long long n, unsigned long long ns) { const unsigned long long end = GetTickCount64() + (std::min)(ns / 1000000, 60000ull); if (stream::mine()) { close_block(); stream::publish(); } rx::Waits waits; for (unsigned long long v; (v = g_shownFrames.load()) < n;) { if (GetTickCount64() > end) return false; WaitOnAddress(&g_shownFrames, &v, 8, 100); } return true; }
#include "gl_front.h"
// ---- pictures drawn over the engine's own: a QR card, typed text ----
struct Picture { std::vector<unsigned char> px; int w = 0, h = 0, x = 0, y = 0; unsigned version = 0; }; const int kPictures = 3; Picture g_pictures[kPictures]; SRWLOCK g_pictureLock = SRWLOCK_INIT; std::atomic<int> g_shown{0}; std::atomic<bool> g_counting{false};
void count_pictures() { int n = 0; for (auto& q : g_pictures) n += q.w != 0; g_shown = n; }
void overlay(EGLDisplay d, EGLSurface s) {
    if (!g_shown) return; static EGLContext made; static GLuint prog, vao, tex[kPictures]; static GLint where, pic; static unsigned have[kPictures]; EGLint W = 0, H = 0; p_eglQuerySurface(d, s, EGL_WIDTH, &W); p_eglQuerySurface(d, s, EGL_HEIGHT, &H); if (W <= 0 || H <= 0) return;
    // Everything touched is put back, so the engine never notices.
    GLint oProg, oVao, oTex, oUnit, oSampler, oFb, oView[4], oUnpack, oAlign, oRow, oSkipR, oSkipP, bs, bd, as, ad, ec, ea; GLboolean mask[4]; const GLenum caps[] = {GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_SCISSOR_TEST, GL_STENCIL_TEST, GL_RASTERIZER_DISCARD, GL_SAMPLE_ALPHA_TO_COVERAGE, GL_SAMPLE_COVERAGE}; GLboolean on[8];
    p_glGetIntegerv(GL_CURRENT_PROGRAM, &oProg); p_glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &oVao); p_glGetIntegerv(GL_ACTIVE_TEXTURE, &oUnit); p_glActiveTexture(GL_TEXTURE0); p_glGetIntegerv(GL_TEXTURE_BINDING_2D, &oTex); p_glGetIntegerv(GL_SAMPLER_BINDING, &oSampler); p_glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &oFb); p_glGetIntegerv(GL_VIEWPORT, oView);
    p_glGetIntegerv(GL_PIXEL_UNPACK_BUFFER_BINDING, &oUnpack); p_glGetIntegerv(GL_UNPACK_ALIGNMENT, &oAlign); p_glGetIntegerv(GL_UNPACK_ROW_LENGTH, &oRow); p_glGetIntegerv(GL_UNPACK_SKIP_ROWS, &oSkipR); p_glGetIntegerv(GL_UNPACK_SKIP_PIXELS, &oSkipP);
    p_glGetIntegerv(GL_BLEND_SRC_RGB, &bs); p_glGetIntegerv(GL_BLEND_DST_RGB, &bd); p_glGetIntegerv(GL_BLEND_SRC_ALPHA, &as); p_glGetIntegerv(GL_BLEND_DST_ALPHA, &ad); p_glGetIntegerv(GL_BLEND_EQUATION_RGB, &ec); p_glGetIntegerv(GL_BLEND_EQUATION_ALPHA, &ea); p_glGetBooleanv(GL_COLOR_WRITEMASK, mask); for (int i = 0; i < 8; ++i) on[i] = p_glIsEnabled(caps[i]);
    if (EGLContext c = p_eglGetCurrentContext(); c != made) { // the engine may start over with a new context, which holds none of our objects
        made = c; for (unsigned& v : have) v = 0; auto shader = [](GLenum t, const char* src) { GLuint x = p_glCreateShader(t); p_glShaderSource(x, 1, &src, nullptr); p_glCompileShader(x); return x; };
        prog = p_glCreateProgram(); p_glAttachShader(prog, shader(GL_VERTEX_SHADER, "#version 300 es\nuniform vec4 r; out vec2 t; void main() { vec2 p = vec2(gl_VertexID & 1, gl_VertexID >> 1); t = p; gl_Position = vec4(mix(r.xy, r.zw, p), 0.0, 1.0); }"));
        p_glAttachShader(prog, shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float; uniform sampler2D p; in vec2 t; out vec4 c; void main() { c = texture(p, t); }")); p_glLinkProgram(prog); GLint ok = 0; p_glGetProgramiv(prog, GL_LINK_STATUS, &ok); if (!ok) say("graphics: the overlay cannot be drawn");
        where = p_glGetUniformLocation(prog, "r"); pic = p_glGetUniformLocation(prog, "p"); p_glGenVertexArrays(1, &vao); p_glGenTextures(kPictures, tex);
    }
    p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0); p_glViewport(0, 0, W, H); for (GLenum c : caps) p_glDisable(c); p_glEnable(GL_BLEND); p_glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); p_glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD); p_glColorMask(1, 1, 1, 1); p_glUseProgram(prog); p_glUniform1i(pic, 0); p_glBindVertexArray(vao); p_glBindSampler(0, 0);
    AcquireSRWLockExclusive(&g_pictureLock);
    for (int i = 0; i < kPictures; ++i) { Picture& q = g_pictures[i]; if (!q.w) continue; p_glBindTexture(GL_TEXTURE_2D, tex[i]);
        if (have[i] != q.version) { have[i] = q.version; p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, 0); p_glPixelStorei(GL_UNPACK_ALIGNMENT, 1); p_glPixelStorei(GL_UNPACK_ROW_LENGTH, 0); p_glPixelStorei(GL_UNPACK_SKIP_ROWS, 0); p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
            p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); p_glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE); p_glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, q.w, q.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, q.px.data()); }
        p_glUniform4f(where, 2.0f * q.x / W - 1, 1 - 2.0f * q.y / H, 2.0f * (q.x + q.w) / W - 1, 1 - 2.0f * (q.y + q.h) / H); p_glDrawArrays(GL_TRIANGLE_STRIP, 0, 4); }
    ReleaseSRWLockExclusive(&g_pictureLock);
    for (int i = 0; i < 8; ++i) (on[i] ? p_glEnable : p_glDisable)(caps[i]); p_glBlendFuncSeparate(bs, bd, as, ad); p_glBlendEquationSeparate(ec, ea); p_glColorMask(mask[0], mask[1], mask[2], mask[3]); p_glBindTexture(GL_TEXTURE_2D, oTex); p_glBindSampler(0, oSampler); p_glActiveTexture(oUnit); p_glBindVertexArray(oVao); p_glUseProgram(oProg); p_glBindFramebuffer(GL_DRAW_FRAMEBUFFER, oFb); p_glViewport(oView[0], oView[1], oView[2], oView[3]);
    p_glBindBuffer(GL_PIXEL_UNPACK_BUFFER, oUnpack); p_glPixelStorei(GL_UNPACK_ALIGNMENT, oAlign); p_glPixelStorei(GL_UNPACK_ROW_LENGTH, oRow); p_glPixelStorei(GL_UNPACK_SKIP_ROWS, oSkipR); p_glPixelStorei(GL_UNPACK_SKIP_PIXELS, oSkipP);
}
ID3D11Device* d3d(EGLDisplay d) { EGLAttrib v = 0, dev = 0; return p_eglQueryDisplayAttribEXT && p_eglQueryDeviceAttribEXT && p_eglQueryDisplayAttribEXT(d, 0x322C /* its device */, &v) && p_eglQueryDeviceAttribEXT(reinterpret_cast<EGLDeviceEXT>(v), 0x33A1 /* as ID3D11Device */, &dev) ? reinterpret_cast<ID3D11Device*>(dev) : nullptr; }
void ask_offsets(EGLDisplay d) { static bool done; if (done) return; done = true; D3D11_FEATURE_DATA_D3D11_OPTIONS o{}; auto* x = d3d(d); const bool yes = x && SUCCEEDED(x->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) && o.ConstantBufferOffsetting; g_canOffset = g.blocks < 0 ? yes : g.blocks != 0; say(std::string("graphics: parts of buffers can") + (yes ? "" : "not") + " be bound" + (g_canOffset == yes ? "" : g_canOffset ? ", used all the same" : ", not used")); }
// Says once which graphics processor Rokori's drawing really runs on, as Direct3D itself reports it.
void name_gpu(EGLDisplay d) {
    static bool done; if (done) return; done = true; auto s = [](GLenum n) { auto* p = reinterpret_cast<const char*>(p_glGetString(n)); return std::string(p ? p : "?"); }; say("graphics: Rokori sees " + s(GL_VENDOR) + ", " + s(GL_RENDERER) + ", " + s(GL_VERSION));
    EGLAttrib v = 0, dev = 0; if (!p_eglQueryDisplayAttribEXT || !p_eglQueryDeviceAttribEXT || !p_eglQueryDisplayAttribEXT(d, 0x322C /* its device */, &v) || !p_eglQueryDeviceAttribEXT(reinterpret_cast<EGLDeviceEXT>(v), 0x33A1 /* as ID3D11Device */, &dev) || !dev) { say("graphics: the device could not be asked for its name"); return; }
    auto* d3 = reinterpret_cast<ID3D11Device*>(dev); IDXGIDevice* x = nullptr; IDXGIAdapter* a = nullptr; IDXGIAdapter1* a1 = nullptr; DXGI_ADAPTER_DESC1 i{}; if (SUCCEEDED(d3->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&x)))) { if (SUCCEEDED(x->GetAdapter(&a))) { if (SUCCEEDED(a->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a1)))) { a1->GetDesc1(&i); a1->Release(); } a->Release(); } x->Release(); }
    char n[256] = ""; WideCharToMultiByte(CP_UTF8, 0, i.Description, -1, n, sizeof n, nullptr, nullptr); const bool soft = i.Flags & 2 || (i.VendorId == 0x1414 && i.DeviceId == 0x8C); say(std::string("graphics: hardware acceleration ") + (soft ? "NO, this is Windows' software renderer: " : "yes: ") + n + ", vendor " + hex(int(i.VendorId)) + ", device " + hex(int(i.DeviceId)) + ", feature level " + hex(int(d3->GetFeatureLevel())) + ", memory " + std::to_string(i.DedicatedVideoMemory >> 20) + " + " + std::to_string(i.SharedSystemMemory >> 20) + " MB");
}
struct Long { int n = 0; double all = 0, tex = 0, shader = 0; long long wasTex = 0, wasShader = 0; } g_long;
// How evenly frames arrive, which an average hides. Only while something moves: an idle menu redraws once a second by itself.
void pacing(unsigned long long before, unsigned long long after) {
    static unsigned long long last, hz; static float gap[600], held[600]; static int n, told; if (!hz) { LARGE_INTEGER f; QueryPerformanceFrequency(&f); hz = f.QuadPart; } auto ms = [](unsigned long long t) { return float(t * 1000.0 / hz); };
    { const long long t = g_texTotal, s = g_shaderTime; if (last && after > last) { const double g = ms(after - last); if (g > 40 && g <= 500) { ++g_long.n; g_long.all += g; g_long.tex += double(t - g_long.wasTex) * 1000 / double(hz); g_long.shader += double(s - g_long.wasShader) * 1000 / double(hz); } } g_long.wasTex = t; g_long.wasShader = s; }
    if (last) { const float g = ms(after - last); if (g > 500) n = 0; else { gap[n] = g; held[n++] = ms(after - before); } } last = after; if (n < 600) return; n = 0; float sum = 0, wait = 0, prev = gap[0], uneven = 0; int late = 0; for (int i = 0; i < 600; ++i) { sum += gap[i]; wait += held[i]; uneven += fabsf(gap[i] - prev); prev = gap[i]; }
    std::sort(gap, gap + 600); const float mid = gap[300]; for (float g : gap) late += g > mid * 1.5f; if (sum > 30000 || told++ > 60) return; int found, missed, added; rx::blob_counts(found, missed, added); static int before_; const int fresh = missed - before_; before_ = missed; char b[520]; snprintf(b, sizeof b, "pacing: %.1f FPS, usual %.1f ms, 1%% slowest %.1f, worst %.1f, late %d of 600, change from frame to frame %.1f ms, waiting for the screen %.1f ms and for the graphics chip %.1f ms, slow buffers %.1f, new shaders %d, textures %.1f MB in %.0f ms; %d long frames of %.0f ms together: textures %.0f, shaders %.0f", 600000 / sum, mid, gap[594], gap[599], late, uneven / 600, wait / 600, ms((unsigned long long)(g_chipWait.exchange(0))) / 600, g_slowMaps.exchange(0) / 600.0, fresh, double(g_texBlocks.exchange(0)) / 65536, double(ms((unsigned long long)(g_texTime.exchange(0)))), g_long.n, g_long.all, g_long.tex, g_long.shader); g_long.n = 0; g_long.all = g_long.tex = g_long.shader = 0; say(b);
}
// The counter the player asked for: frames really handed to the screen, twice a second, and the longest wait between two of them.
void count_frames() {
    static LARGE_INTEGER hz, from, last; static int n; static float worst; static bool was; LARGE_INTEGER t; QueryPerformanceCounter(&t); if (!hz.QuadPart) QueryPerformanceFrequency(&hz);
    if (!g_counting) { was = false; return; } if (!was) { was = true; from = last = t; n = 0; worst = 0; rx::draw_counter(-1, 0); return; }
    const float gap = float((t.QuadPart - last.QuadPart) * 1000.0 / hz.QuadPart), all = float((t.QuadPart - from.QuadPart) * 1000.0 / hz.QuadPart); last = t; ++n; worst = (std::max)(worst, gap); if (all < 500) return; rx::draw_counter(n * 1000 / all, worst); from = t; n = 0; worst = 0;
}
// Where the time of a frame goes, for the report, every ten seconds or so of drawing.
struct Spent { unsigned frames = 0, objects = 0; double engine = 0, held = 0, drawing = 0, longest = 0; unsigned long long syncs = 0, busy = 0; } g_spent; // engine: the engine's own work; held: it waited for the drawing thread
void spent(double engine, double held) { // on the engine's thread, once a frame
    static LARGE_INTEGER hz, t0; static unsigned long long c0, calls[1500], time[1500], by[1500]; LARGE_INTEGER t; QueryPerformanceCounter(&t); if (!hz.QuadPart) { QueryPerformanceFrequency(&hz); t0 = t; c0 = __rdtsc(); }
    ++g_spent.frames; g_spent.objects += g_draws.exchange(0); g_spent.engine += engine; g_spent.held += held; g_spent.longest = (std::max)(g_spent.longest, engine); static int told; const double ms = (t.QuadPart - t0.QuadPart) * 1e3 / hz.QuadPart; if (g_spent.frames < 60 || ms < (told < 30 ? 10000 : 30000)) return; const double tick = ms / double(__rdtsc() - c0); const double n = g_spent.frames;
    if (told++ < 120) { std::vector<std::pair<unsigned long long, int>> v, w; unsigned long long all = 0, busy = 0; for (int i = 0; i < int(std::size(kTable)); ++i) { const auto c = stream::g_calls[i] - calls[i], x = stream::g_time[i] - time[i], y = stream::g_syncBy[i] - by[i]; all += c; if (i != i_eglSwapBuffers) busy += x; if (x && i != i_eglSwapBuffers) v.push_back({x, i}); if (y) w.push_back({y, i}); } std::sort(v.rbegin(), v.rend()); std::sort(w.rbegin(), w.rend());
        char b[260]; snprintf(b, sizeof b, "drawing: %.0f FPS, %.0f objects and %.0f calls a frame; the engine's own work %.1f ms (longest %.0f), waiting for the drawing thread %.1f ms; the drawing thread %.1f ms, waited for in %.1f calls%s:", n * 1000 / ms, g_spent.objects / n, all / n, g_spent.engine / n, g_spent.longest, g_spent.held / n, busy * tick / n, (stream::g_syncs - g_spent.syncs) / n, g_deep ? ", a frame ahead" : "");
        std::string s = b; for (size_t i = 0; i < v.size() && i < 9; ++i) { snprintf(b, sizeof b, " %s %.2f ms in %.0f", kTable[v[i].second].name, v[i].first * tick / n, (stream::g_calls[v[i].second] - calls[v[i].second]) / n); s += b; } s += "; waited:"; for (size_t i = 0; i < w.size() && i < 5; ++i) { snprintf(b, sizeof b, " %s %.2f", kTable[w[i].second].name, w[i].first / n); s += b; } say(s);
        if (g_on12) { const auto f = rx12::figures(); const double k = f.frames ? f.frames : 1; snprintf(b, sizeof b, "direct12: a frame takes the graphics chip %.1f ms; %.0f drawing calls, %.1f times sent off, %.1f barriers, waited %.2f times (%.2f ms); %u new pipelines in %.0f ms; %llu MB for buffers, memory made %.1f times a frame, %.0f lists", f.chip_ms, f.draws / k, f.submits / k, f.barriers / k, f.waits / k, f.wait_ms / k, f.pipelines, f.pipeline_ms, f.memory >> 20, f.made / k, f.lists / k); say(b); if (f.inside_ms) say("direct12: " + std::to_string(f.inside_ms / k) + " ms a frame in here"); } }
    { static stream::Drawn a0[64], s0[6]; std::vector<std::pair<unsigned long long, int>> v; for (int i = 0; i < 64; ++i) if (stream::g_after[i].n != a0[i].n) v.push_back({stream::g_after[i].t - a0[i].t, i}); std::sort(v.rbegin(), v.rend()); char b[120]; std::string s = "draws a frame by time:"; static const char* const kSpread[] = {"under 10 us", "to 30", "to 100", "to 300", "to 1000", "longer"}; static const char* const kBefore[] = {"program", "target", "clear", "texture upload", "buffer upload", "block"};
        for (int i = 0; i < 6; ++i) if (const unsigned c = stream::g_spread[i].n - s0[i].n) { snprintf(b, sizeof b, " %s %.1f (%.2f ms)", kSpread[i], c / n, (stream::g_spread[i].t - s0[i].t) * tick / n); s += b; } s += "; by what came before:"; for (size_t i = 0; i < v.size() && i < 7; ++i) { std::string w; for (int k = 0; k < 6; ++k) if (v[i].second >> k & 1) w += (w.empty() ? "" : "+") + std::string(kBefore[k]); snprintf(b, sizeof b, " %s %.1f (%.2f ms)", w.empty() ? "nothing" : w.c_str(), (stream::g_after[v[i].second].n - a0[v[i].second].n) / n, v[i].first * tick / n); s += b; }
        if (told <= 120 && !v.empty()) say(s); memcpy(a0, stream::g_after, sizeof a0); memcpy(s0, stream::g_spread, sizeof s0); if (tick > 0) stream::g_perUs = unsigned(1e-3 / tick); }
    memcpy(calls, stream::g_calls, sizeof calls); memcpy(time, stream::g_time, sizeof time); memcpy(by, stream::g_syncBy, sizeof by); const auto syncs = stream::g_syncs; g_spent = {}; g_spent.syncs = syncs; rx::drawing_thread = stream::g_worker.load(); ++rx::frame_blocks; t0 = t; c0 = __rdtsc();
}
std::atomic<bool> g_notShown{false}; std::atomic<long long> g_readyAt{0}, g_drawTime{0}; // when the last picture was drawn, before waiting for the screen, and how long the drawing thread worked on it
// One finished frame, on the thread that draws. Never more than one frame waits for the graphics chip, as the engine itself would see to.
bool show(EGLDisplay d, EGLSurface s, bool ours) {
    auto& last = g_lastFrame; auto& of = g_lastOf; static unsigned long long busy, own; static LARGE_INTEGER q0, hz; static unsigned long long c0; const unsigned long long c = __rdtsc(); if (ours) { LARGE_INTEGER q; QueryPerformanceCounter(&q); if (!c0) { q0 = q; c0 = c; QueryPerformanceFrequency(&hz); }
        else if (c > c0) g_drawTime = (long long)(double(stream::g_busy - busy - own) * double(q.QuadPart - q0.QuadPart) / double(c - c0)); busy = stream::g_busy; }
    if (s == g_surface) { if (!ours) head_start(); checked(); name_gpu(d); count_frames(); overlay(d, s); if (g.frame) g.frame(++g_frames); }
    LARGE_INTEGER t0, t1; if (ours) { const EGLContext now = r_eglGetCurrentContext(); if (last && of == now) { QueryPerformanceCounter(&t0); r_glClientWaitSync(last, GL_SYNC_FLUSH_COMMANDS_BIT, 1000000000); QueryPerformanceCounter(&t1); g_chipWait += t1.QuadPart - t0.QuadPart; r_glDeleteSync(last); } last = r_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); of = now; }
    QueryPerformanceCounter(&t0); g_readyAt = t0.QuadPart; const bool mine = g_on12 && s == g_surface; const EGLBoolean ok = mine ? rx12::present(g_interval) : r_eglSwapBuffers(d, s); QueryPerformanceCounter(&t1); if (mine && g.direct12 < 0) { static int shown; static bool gone; if (ok && ++shown == 300) note_write(0, true); if (!ok && !gone) { gone = true; note_write(9, false); g_trouble = GetTickCount64(); say("graphics: Direct3D 12 lost the device; the next start takes the old way"); } } if (ok) g_trouble = 0; if (s == g_surface) pacing(t0.QuadPart, t1.QuadPart); if (!ok) { static int told; if (told++ < 5) say("graphics: a frame was not shown, error " + hex(r_eglGetError())); } own = __rdtsc() - c; return ok;
}
SYSV EGLBoolean x_eglSwapBuffers(EGLDisplay d, EGLSurface s) { rx::ForeignStack fs; if (!stream::mine()) { const bool ok = show(d, s, false); if (s == g_surface) g_draws = 0; ++rx::frames_begun; return ok; }
    // The engine is let a frame ahead of the drawing thread only where that is needed: it helps when both together are too slow for one frame, and costs a
    // frame between hand and eye. So it starts when frames come late, and ends when both would easily fit into one frame again.
    static LARGE_INTEGER hz, back; static int late, seen, easy; if (!hz.QuadPart) QueryPerformanceFrequency(&hz); auto ms = [](long long t) { return double(t) * 1000 / double(hz.QuadPart); }; LARGE_INTEGER t, e; QueryPerformanceCounter(&t);
    const double all = back.QuadPart ? ms(t.QuadPart - back.QuadPart) : 0, asked = ms((long long)(stream::g_syncWait.exchange(0))), engine = (std::max)(0.0, all - asked), due = 1000 / rx::refresh_rate; const unsigned long long n = ++g_sent;
    stream::push(i_eglSwapBuffers, [d, s, n] { if (!show(d, s, true)) g_notShown = true; g_shownFrames.store(n); WakeByAddressAll(&g_shownFrames); }); wait_shown(n - (g_deep ? 1 : 0), 10000000000ull); QueryPerformanceCounter(&e); back = e;
    const double behind = (std::max)(0.0, ms(g_readyAt - t.QuadPart)), drawn = ms(g_drawTime); // what drawing still took after the engine was done, and all it took for the last frame
    if (g.ahead == 0) g_deep = false; else if (g.ahead == 1) g_deep = true; else if (all > 0 && all < 400) {
        if (!g_deep) { late += all + behind > due * .92; if (++seen == 30) { if (late >= 3) { g_deep = true; easy = 0; } seen = late = 0; } }
        else if ((easy = all + drawn < due * .7 ? easy + 1 : 0) > 180) { g_deep = false; seen = late = 0; } }
    spent(engine, asked + (g_deep ? ms(e.QuadPart - t.QuadPart) : behind)); ++rx::frames_begun; return g_notShown.exchange(false) ? EGL_FALSE : EGL_TRUE;
}
// The engine takes the whole of its graphics down and up again whenever a game is entered or left: context, surface, eglTerminate. A phone does that
// cheaply. Here it means a new Direct3D device and a new swap chain on a window that may still be held by the old one, which Windows then refuses, and every
// compiled shader is lost. So the device and the window's surface stay, and the engine gets the same ones back. Contexts, with all they own, really go.
SYSV EGLBoolean x_eglDestroySurface(EGLDisplay d, EGLSurface s) { rx::ForeignStack fs; if (s && s == g_surface) { g_parked = true; return EGL_TRUE; } return p_eglDestroySurface(d, s); }
// Rokori's terrain and grass shaders index with "(... & 255u) * 1 + 0]": unsigned times signed, which phones let pass and ANGLE, by the letter of the
// language, refuses. The same numbers written as unsigned mean the same. Without this terrain and grass are not drawn, and each start tries them all again.
bool unsigned_index(std::string& s) {
    bool any = false; auto digits = [&](size_t i) { while (i < s.size() && s[i] >= '0' && s[i] <= '9') ++i; return i; };
    for (size_t i = s.find("u) * "); i != s.npos; i = s.find("u) * ", i + 5)) {
        if (!i || s[i - 1] < '0' || s[i - 1] > '9') continue; const size_t a = i + 5, b = digits(a); if (b == a || s.compare(b, 3, " + ")) continue; const size_t c = b + 3, d = digits(c); if (d == c || d >= s.size() || s[d] != ']') continue;
        s.insert(d, 1, 'u'); s.insert(b, 1, 'u'); any = true;
    } return any;
}
SYSV void x_glShaderSource(GLuint p, GLsizei n, const GLchar* const* text, const GLint* len) {
    rx::ForeignStack fs; std::string s; for (GLsizei i = 0; text && i < n; ++i) if (text[i]) s.append(text[i], len && len[i] >= 0 ? size_t(len[i]) : strlen(text[i]));
    if (!text) { p_glShaderSource(p, n, text, len); return; } unsigned_index(s); over_data(i_glShaderSource, s.c_str(), s.size() + 1, [p](const void* q) { const GLchar* one = static_cast<const GLchar*>(q); r_glShaderSource(p, 1, &one, nullptr); });
}
// Rokori plays at 60. On a 120 Hz screen "every refresh" lets its frames appear after one, two or three of them, which is seen as stutter although 60 are
// counted. Every second refresh is an even 60. The engine is told that rate too (rx::refresh_rate).
SYSV EGLBoolean x_eglSwapInterval(EGLDisplay d, EGLint n) { rx::ForeignStack fs; const EGLBoolean r = p_eglSwapInterval(d, n > 0 ? n * g.refreshes : n); g_interval = n > 0 ? n * g.refreshes : 0; static bool told; if (!told) { told = true; say("graphics: a frame every " + std::to_string(n > 0 ? n * g.refreshes : n) + " refreshes of the screen" + (r ? "" : ", refused")); } return r; }
SYSV EGLBoolean x_eglTerminate(EGLDisplay) { return EGL_TRUE; }
void EGLAPIENTRY keep_blob(const void* k, EGLsizeiANDROID ks, const void* v, EGLsizeiANDROID vs) { rx::blob_set(k, ks, v, vs); }
EGLsizeiANDROID EGLAPIENTRY find_blob(const void* k, EGLsizeiANDROID ks, void* v, EGLsizeiANDROID vs) { return EGLsizeiANDROID(rx::blob_get(k, ks, v, vs)); }
// Rokori marks every shader as one it will keep itself, so that ANGLE does not; then it keeps one or two. Without the mark ANGLE hands us all of them.
SYSV void x_glProgramParameteri(GLuint p, GLenum n, GLint v) { rx::ForeignStack fs; if (n != GL_PROGRAM_BINARY_RETRIEVABLE_HINT) p_glProgramParameteri(p, n, v); }
SYSV EGLBoolean x_eglInitialize(EGLDisplay d, EGLint* a, EGLint* b) { rx::ForeignStack fs;
    const EGLBoolean r = p_eglInitialize(d, a, b); static bool once; if (r) ask_offsets(d); if (r && !once) { once = true;
#ifdef RX_STATS
        if (auto* q = reinterpret_cast<const char* (*)(EGLDisplay, EGLint, EGLint)>(GetProcAddress(static_cast<HMODULE>(g.angle), "EGL_QueryStringiANGLE"))) { EGLAttrib n = 0; p_eglQueryDisplayAttribEXT(d, 0x3465, &n); std::string on; for (int i = 0; i < int(n); ++i) { const char *k = q(d, 0x3460, i), *v = q(d, 0x3464, i); if (k && v && !strcmp(v, "enabled")) on += std::string(k) + " "; } say("features on (of " + std::to_string(n) + "): " + on); }
#endif
        const char* x = p_eglQueryString(d, EGL_EXTENSIONS); if (x && strstr(x, "EGL_ANDROID_blob_cache") && p_eglSetBlobCacheFuncsANDROID) { rx::blob_open(rx::host_file("/data/cache/compiled-shaders.bin"), g.log); p_eglSetBlobCacheFuncsANDROID(d, keep_blob, find_blob); } else say("shaders: ANGLE offers no way to keep them"); } return r;
}
SYSV void* x_eglGetProcAddress(const char* n) { rx::ForeignStack fs; void* p = rxgl::resolve(n); if (!p) say(std::string("graphics: ") + n + " is not offered"); return p; }
}
namespace rxgl {
bool start(Config const& c, std::string& err) {
    g = c; g_plainBuffers = c.plain_buffers; stream::g_on = c.own_thread; stream::g_beforeWait = close_block; for (int i = 0; i < int(std::size(kTable)); ++i) { const std::string n = kTable[i].name; stream::g_class[i] = n.rfind("glDraw", 0) == 0 && n != "glDrawBuffers" ? stream::Draws : n == "glUseProgram" ? stream::Program : n == "glBindFramebuffer" ? stream::Target : n.rfind("glClear", 0) == 0 && n.find("Color") == n.npos ? stream::Cleared : n.find("TexSubImage") != n.npos || n.rfind("glTexImage", 0) == 0 ? stream::Texture : n == "glBufferSubData" || n == "glBufferData" || n == "glUnmapBuffer" ? stream::Upload : 0; } if (!c.angle) { err = "ANGLE is not loaded"; return false; }
    for (auto& e : kTable) { *e.real = reinterpret_cast<void*>(GetProcAddress(static_cast<HMODULE>(c.angle), e.symbol)); *e.used = *e.real ? e.queued : nullptr; if (*e.real) g_map[e.name] = e.wrapper; }
    if (!p_eglGetPlatformDisplay || !p_eglSwapBuffers) { err = "ANGLE lacks a function"; return false; }
#define X(n) if (g_map.count(#n)) g_map[#n] = reinterpret_cast<void*>(&x_##n); for (const char* e : {"EXT", "OES", "KHR", "ANGLE", "NV"}) if (auto it = g_map.find(std::string(#n) + e); it != g_map.end()) it->second = reinterpret_cast<void*>(&x_##n);
    X(eglGetDisplay) X(eglCreateWindowSurface) X(eglChooseConfig) X(eglDestroySurface) X(eglCreateContext) X(eglMakeCurrent) X(eglDestroyContext) X(eglSwapInterval) X(eglTerminate) X(eglInitialize) X(eglSwapBuffers) X(eglGetProcAddress) X(eglGetCurrentContext) X(eglGetCurrentDisplay) X(eglGetCurrentSurface)
    X(glProgramParameteri) X(glShaderSource) X(glLinkProgram) X(glCompileShader) X(glGetProgramiv) X(glProgramBinary) X(glGetError) X(glClientWaitSync) X(glFenceSync) X(glDeleteSync) X(glWaitSync) X(glIsSync) X(glGetSynciv)
    X(glBufferData) X(glBufferSubData) X(glMapBufferRange) X(glUnmapBuffer) X(glBindBufferRange) X(glBindBufferBase) X(glBindBuffer) X(glDeleteBuffers) X(glGetIntegerv) X(glGetBufferParameteriv) X(glFlushMappedBufferRange) X(glCopyBufferSubData) X(glActiveTexture) X(glGenBuffers) X(glGenTextures) X(glGenFramebuffers) X(glGenRenderbuffers)
    X(glTexStorage2D) X(glTexStorage3D) X(glTexImage2D) X(glTexImage3D) X(glTexSubImage2D) X(glTexSubImage3D) X(glCompressedTexImage2D) X(glCompressedTexImage3D) X(glCompressedTexSubImage2D) X(glCompressedTexSubImage3D) X(glDeleteTextures) X(glPixelStorei) X(glRenderbufferStorage) X(glRenderbufferStorageMultisample)
    X(glEnableVertexAttribArray) X(glDisableVertexAttribArray) X(glVertexAttribPointer) X(glVertexAttribIPointer) X(glDrawArrays) X(glDrawArraysInstanced) X(glDrawElements) X(glDrawElementsInstanced) X(glDrawRangeElements) X(glBindVertexArray) X(glDeleteVertexArrays)
#undef X
    return true;
}
void* resolve(const char* n) { auto it = g_map.find(n); return it == g_map.end() ? nullptr : it->second; }
bool stuck() { const auto t = g_trouble.load(); return t && GetTickCount64() - t > 20000; }
bool direct12_settled() { const Note n = note_read(); return n.any && (n.worked || n.failed >= n.most()); }
void show(int slot, const unsigned char* px, int w, int h, int x, int y) {
    AcquireSRWLockExclusive(&g_pictureLock); static unsigned version; Picture& q = g_pictures[slot]; if (px) { q.px.assign(px, px + size_t(w) * h * 4); q.w = w; q.h = h; q.x = x; q.y = y; q.version = ++version; } else { q.px.clear(); q.w = 0; } count_pictures(); ReleaseSRWLockExclusive(&g_pictureLock);
}
void counter(bool on) { g_counting = on; if (!on) show(2, nullptr, 0, 0, 0, 0); } bool counter() { return g_counting; }
int width() { return g.width; } int height() { return g.height; }
bool screenshot(int& w, int& h, std::string& px) {
    EGLDisplay d = p_eglGetCurrentDisplay(); if (!p_eglQuerySurface(d, g_surface, EGL_WIDTH, &w) || !p_eglQuerySurface(d, g_surface, EGL_HEIGHT, &h)) return false;
    GLint fb = 0; p_glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &fb); p_glBindFramebuffer(GL_READ_FRAMEBUFFER, 0); px.resize(size_t(w) * h * 4); p_glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px.data()); p_glBindFramebuffer(GL_READ_FRAMEBUFFER, GLuint(fb)); return true;
}
}
