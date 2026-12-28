#include <windows.h>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>
#define KHRONOS_STATIC
#define EGLAPI
#define GL_APICALL
#define EGL_EGLEXT_PROTOTYPES
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl31.h>
#include "gles_test.h"

#define EGLS(F) F(GetPlatformDisplay) F(Initialize) F(ChooseConfig) F(CreateContext) F(CreateWindowSurface) F(CreatePbufferSurface) F(MakeCurrent) F(SwapBuffers) F(SwapInterval) F(DestroySurface) F(DestroyContext) F(Terminate) F(GetError) F(QuerySurface) F(QueryString)
#define GLS(F) F(GetString) F(GetIntegerv) F(GetError) F(CreateShader) F(ShaderSource) F(CompileShader) F(GetShaderiv) F(GetShaderInfoLog) F(CreateProgram) F(AttachShader) F(LinkProgram) F(GetProgramiv) F(GetProgramInfoLog) F(UseProgram) \
    F(GenBuffers) F(BindBuffer) F(BufferData) F(MapBufferRange) F(UnmapBuffer) F(BindBufferRange) F(GetUniformBlockIndex) F(UniformBlockBinding) F(GenVertexArrays) F(BindVertexArray) F(EnableVertexAttribArray) F(VertexAttribPointer) F(VertexAttribDivisor) \
    F(GenTextures) F(BindTexture) F(ActiveTexture) F(TexStorage2D) F(TexStorage3D) F(TexSubImage3D) F(TexParameteri) F(GetUniformLocation) F(Uniform1i) F(GenFramebuffers) F(BindFramebuffer) F(FramebufferTexture2D) F(CheckFramebufferStatus) F(DrawBuffers) \
    F(Viewport) F(Enable) F(ClearColor) F(Clear) F(DrawElementsInstanced) F(DrawArrays) F(ReadBuffer) F(ReadPixels) F(BlitFramebuffer) F(Finish) F(GenerateMipmap) F(DispatchCompute) F(BindImageTexture) F(MemoryBarrier) F(Disable) F(GenQueries) F(FenceSync) F(ClientWaitSync)
namespace {
#define E(n) decltype(&::egl##n) egl##n##_;
#define G(n) decltype(&::gl##n) gl##n##_;
EGLS(E) GLS(G)
#undef E
#undef G
void (*say)(std::wstring const&); int g_bad;
std::wstring W(const char* s) { std::wstring w; for (; s && *s; ++s) w += wchar_t(static_cast<unsigned char>(*s)); return w; }
void check(bool ok, const wchar_t* what, std::wstring const& more = L"") { if (!ok) ++g_bad; if (!ok || !more.empty()) say((ok ? L"[PASS] Graphics: " : L"[FAIL] Graphics: ") + std::wstring(what) + (more.empty() ? L"" : L", " + more)); }
std::wstring num(double v, int d = 1) { wchar_t b[40]; swprintf_s(b, L"%.*f", d, v); return b; }
double now() { LARGE_INTEGER c, f; QueryPerformanceCounter(&c); QueryPerformanceFrequency(&f); return 1000.0 * double(c.QuadPart) / double(f.QuadPart); }

GLuint program(const char* vs, const char* fs, GLenum first = GL_VERTEX_SHADER) {
    GLuint p = glCreateProgram_(); const char* src[] = {vs, fs}; GLenum kind[] = {first, GL_FRAGMENT_SHADER};
    for (int i = 0; i < 2; ++i) if (src[i]) {
        GLuint s = glCreateShader_(kind[i]); glShaderSource_(s, 1, &src[i], nullptr); glCompileShader_(s); GLint ok = 0; glGetShaderiv_(s, GL_COMPILE_STATUS, &ok);
        if (!ok) { char b[600] = ""; glGetShaderInfoLog_(s, 600, nullptr, b); check(false, L"shader", W(b)); return 0; } glAttachShader_(p, s);
    }
    glLinkProgram_(p); GLint ok = 0; glGetProgramiv_(p, GL_LINK_STATUS, &ok); if (!ok) { char b[600] = ""; glGetProgramInfoLog_(p, 600, nullptr, b); check(false, L"program", W(b)); return 0; } return p;
}
// Boxes lit by a uniform block, coloured from a texture array, writing two targets: the shape of a modern engine's main pass.
const char* kVs = R"(#version 300 es
layout(location=0) in vec3 pos; layout(location=1) in vec4 inst;
layout(std140) uniform Draw { vec4 shift; vec4 tint; mat4 view; }; out vec3 uv; out vec3 n; flat out int id;
void main() { vec3 p = pos * inst.w + inst.xyz + shift.xyz; gl_Position = view * vec4(p, 1.0); uv = vec3(pos.xy * 0.5 + 0.5, float(gl_InstanceID % 4)); n = pos; id = gl_InstanceID; })";
const char* kFs = R"(#version 300 es
precision highp float; precision highp sampler2DArray; uniform sampler2DArray tex; layout(std140) uniform Draw { vec4 shift; vec4 tint; mat4 view; };
in vec3 uv; in vec3 n; flat in int id; layout(location=0) out vec4 colour; layout(location=1) out vec4 normal;
void main() { vec3 k = normalize(n); colour = vec4((texture(tex, uv) * tint).rgb * (0.5 + 0.5 * max(dot(k, normalize(vec3(1.0, 2.0, 3.0))), 0.0)), 1.0); normal = vec4(k * 0.5 + 0.5, float(id) / 255.0); })";

struct Scene { GLuint prog, vao, ubo, ibo, tex, fbo, colour, normal, depth; GLint align; int w, h; };
Scene build(int w, int h) {
    Scene s{}; s.w = w; s.h = h; s.prog = program(kVs, kFs); glGenVertexArrays_(1, &s.vao); glBindVertexArray_(s.vao);
    static const float v[] = {-1,-1,-1, 1,-1,-1, 1,1,-1, -1,1,-1, -1,-1,1, 1,-1,1, 1,1,1, -1,1,1}; static const GLushort ix[] = {0,2,1,0,3,2, 4,5,6,4,6,7, 0,1,5,0,5,4, 3,7,6,3,6,2, 0,4,7,0,7,3, 1,2,6,1,6,5};
    float inst[64]; for (int i = 0; i < 16; ++i) { inst[4 * i] = float(i % 4) * .1f; inst[4 * i + 1] = float(i / 4) * .1f; inst[4 * i + 2] = 0; inst[4 * i + 3] = .04f; }
    GLuint b[2]; glGenBuffers_(2, b); glBindBuffer_(GL_ARRAY_BUFFER, b[0]); glBufferData_(GL_ARRAY_BUFFER, sizeof v, v, GL_STATIC_DRAW); glEnableVertexAttribArray_(0); glVertexAttribPointer_(0, 3, GL_FLOAT, 0, 0, nullptr);
    glBindBuffer_(GL_ARRAY_BUFFER, b[1]); glBufferData_(GL_ARRAY_BUFFER, sizeof inst, inst, GL_STATIC_DRAW); glEnableVertexAttribArray_(1); glVertexAttribPointer_(1, 4, GL_FLOAT, 0, 0, nullptr); glVertexAttribDivisor_(1, 1);
    glGenBuffers_(1, &s.ibo); glBindBuffer_(GL_ELEMENT_ARRAY_BUFFER, s.ibo); glBufferData_(GL_ELEMENT_ARRAY_BUFFER, sizeof ix, ix, GL_STATIC_DRAW); glGenBuffers_(1, &s.ubo); glGetIntegerv_(GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT, &s.align);
    glUniformBlockBinding_(s.prog, glGetUniformBlockIndex_(s.prog, "Draw"), 0);
    glGenTextures_(1, &s.tex); glBindTexture_(GL_TEXTURE_2D_ARRAY, s.tex); glTexStorage3D_(GL_TEXTURE_2D_ARRAY, 7, GL_SRGB8_ALPHA8, 64, 64, 4); std::vector<unsigned> px(64 * 64 * 4); for (size_t i = 0; i < px.size(); ++i) px[i] = ((i / 8 + i / 512) & 1) ? 0xFFFFFFFF : 0xFFE0E0E0;
    glTexSubImage3D_(GL_TEXTURE_2D_ARRAY, 0, 0, 0, 0, 64, 64, 4, GL_RGBA, GL_UNSIGNED_BYTE, px.data()); glGenerateMipmap_(GL_TEXTURE_2D_ARRAY); glTexParameteri_(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glGenFramebuffers_(1, &s.fbo); glBindFramebuffer_(GL_FRAMEBUFFER, s.fbo); GLuint* t[] = {&s.colour, &s.normal, &s.depth}; GLenum f[] = {GL_RGBA8, GL_RGBA16F, GL_DEPTH_COMPONENT32F}, at[] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_DEPTH_ATTACHMENT};
    for (int i = 0; i < 3; ++i) { glGenTextures_(1, t[i]); glBindTexture_(GL_TEXTURE_2D, *t[i]); glTexStorage2D_(GL_TEXTURE_2D, 1, f[i], w, h); glTexParameteri_(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glFramebufferTexture2D_(GL_FRAMEBUFFER, at[i], GL_TEXTURE_2D, *t[i], 0); }
    glDrawBuffers_(2, at); check(glCheckFramebufferStatus_(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE, L"two colour targets with depth"); return s;
}
void draw(Scene& s, int calls, float turn) { // one uniform-buffer update and one draw per call, 16 boxes each
    glBindFramebuffer_(GL_FRAMEBUFFER, s.fbo); glViewport_(0, 0, s.w, s.h); glClearColor_(0, 0, .2f, 1); glClear_(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); glEnable_(GL_DEPTH_TEST);
    glUseProgram_(s.prog); glBindVertexArray_(s.vao); glActiveTexture_(GL_TEXTURE0); glBindTexture_(GL_TEXTURE_2D_ARRAY, s.tex);
    struct Block { float shift[4], tint[4], view[16]; }; const GLintptr step = (GLintptr(sizeof(Block)) + s.align - 1) / s.align * s.align;
    glBindBuffer_(GL_UNIFORM_BUFFER, s.ubo); glBufferData_(GL_UNIFORM_BUFFER, step * calls, nullptr, GL_STREAM_DRAW);
    if (auto* p = static_cast<char*>(glMapBufferRange_(GL_UNIFORM_BUFFER, 0, step * calls, GL_MAP_WRITE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT))) {
        const float c = std::cos(turn), k = std::sin(turn);
        for (int i = 0; i < calls; ++i) { Block b{{float(i % 50) * .038f - .95f, float(i / 50 % 25) * .076f - .95f, .1f + float(i % 7) * .1f, 0}, {1, .6f + .4f * float(i % 2), .3f, 1}, {c, k, 0, 0, -k, c, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}; memcpy(p + step * i, &b, sizeof b); }
        glUnmapBuffer_(GL_UNIFORM_BUFFER);
    } else check(false, L"mapping a buffer");
    for (int i = 0; i < calls; ++i) { glBindBufferRange_(GL_UNIFORM_BUFFER, 0, s.ubo, step * i, sizeof(Block)); glDrawElementsInstanced_(GL_TRIANGLES, 36, GL_UNSIGNED_SHORT, nullptr, 16); }
}
void sync() { GLsync f = glFenceSync_(GL_SYNC_GPU_COMMANDS_COMPLETE, 0); glClientWaitSync_(f, GL_SYNC_FLUSH_COMMANDS_BIT, 5000000000ull); }
}

bool RunGlesTest(void* window, void (*pump)(), void (*log)(std::wstring const&)) {
    say = log; g_bad = 0;
#ifdef GLES_DESKTOP
    HMODULE m = LoadLibraryExW(L"libGLESv2.dll", nullptr, 0);
#else
    HMODULE m = LoadPackagedLibrary(L"libGLESv2.dll", 0);
#endif
    if (!m) { check(false, L"library", L"error " + std::to_wstring(GetLastError())); return false; }
    bool all = true; // ANGLE exports its EGL functions from this DLL as EGL_Name, so libEGL.dll is not needed
#define E(n) egl##n##_ = reinterpret_cast<decltype(egl##n##_)>(reinterpret_cast<void*>(GetProcAddress(m, "EGL_" #n))); if (!egl##n##_) { all = false; check(false, L"missing EGL_" #n); }
#define G(n) gl##n##_ = reinterpret_cast<decltype(gl##n##_)>(reinterpret_cast<void*>(GetProcAddress(m, "gl" #n))); if (!gl##n##_) { all = false; check(false, L"missing gl" #n); }
    EGLS(E) GLS(G)
    if (!all) return false;
    auto egl = [&] { wchar_t b[16]; swprintf_s(b, L"0x%X", eglGetError_()); return std::wstring(b); };
    const EGLAttrib da[] = {0x3203 /* platform type */, 0x3208 /* Direct3D 11 */, EGL_NONE}; EGLDisplay d = eglGetPlatformDisplay_(0x3202 /* ANGLE */, EGL_DEFAULT_DISPLAY, da); EGLint ma = 0, mi = 0;
    if (!d || !eglInitialize_(d, &ma, &mi)) { check(false, L"start-up", egl()); return false; }
    const EGLint ca[] = {EGL_RENDERABLE_TYPE, 0x40, EGL_SURFACE_TYPE, EGL_WINDOW_BIT | EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE}; EGLConfig cfg{}; EGLint n = 0; eglChooseConfig_(d, ca, &cfg, 1, &n);
    EGLContext c = EGL_NO_CONTEXT; EGLint minor = 1;
    for (; n && minor >= 0 && c == EGL_NO_CONTEXT; --minor) { const EGLint a[] = {EGL_CONTEXT_MAJOR_VERSION, 3, EGL_CONTEXT_MINOR_VERSION, minor, EGL_NONE}; c = eglCreateContext_(d, cfg, EGL_NO_CONTEXT, a); }
    if (c == EGL_NO_CONTEXT) { check(false, L"OpenGL ES 3 context", egl()); eglTerminate_(d); return false; }
    const EGLint pa[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE}; EGLSurface sf = window ? eglCreateWindowSurface_(d, cfg, static_cast<EGLNativeWindowType>(window), nullptr) : eglCreatePbufferSurface_(d, cfg, pa);
    if (!sf || !eglMakeCurrent_(d, sf, sf, c)) { check(false, L"drawing surface", egl()); eglDestroyContext_(d, c); eglTerminate_(d); return false; }
    auto str = [&](GLenum e) { return W(reinterpret_cast<const char*>(glGetString_(e))); };
    say(L"[INFO] Graphics: " + str(GL_VERSION) + L" | " + str(GL_RENDERER)); const auto ext = str(GL_EXTENSIONS); std::wstring tf;
    for (auto* x : {L"GL_EXT_texture_compression_s3tc", L"GL_EXT_texture_compression_bptc", L"GL_KHR_texture_compression_astc_ldr", L"GL_OES_compressed_ETC2_RGB8_texture", L"GL_EXT_color_buffer_float", L"GL_EXT_texture_filter_anisotropic", L"GL_EXT_disjoint_timer_query"}) tf += std::wstring(L" ") + (x + 3) + (ext.find(x) != ext.npos ? L"=yes" : L"=no");
    say(L"[INFO] Graphics:" + tf); GLint mt = 0; glGetIntegerv_(GL_MAX_TEXTURE_SIZE, &mt);
    double t = now(); Scene s = build(1920, 1080); if (!s.prog) return false; say(L"[INFO] Graphics: largest texture " + std::to_wstring(mt) + L", first shaders took " + num(now() - t) + L" ms");
    draw(s, 1250, 0); unsigned px[4]; float nr[4]{}; glReadBuffer_(GL_COLOR_ATTACHMENT0); auto at = [&](int x, int y) { glReadPixels_(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, px); return px[0]; };
    const unsigned box = at(48, 27); glReadBuffer_(GL_COLOR_ATTACHMENT1); glReadPixels_(48, 27, 1, 1, GL_RGBA, GL_FLOAT, nr); const GLenum e1 = glGetError_();
    check((box & 0xFF) > 90 && (box >> 16 & 0xFF) < (box & 0xFF) && nr[2] >= 0 && nr[2] <= 1 && nr[0] + nr[1] + nr[2] > .2f && !e1, L"drawn picture is correct", L"colour " + std::to_wstring(box & 0xFF) + L"," + std::to_wstring(box >> 8 & 0xFF) + L"," + std::to_wstring(box >> 16 & 0xFF) + L" normal " + num(nr[0], 2) + L"," + num(nr[1], 2) + L"," + num(nr[2], 2) + L" error " + std::to_wstring(e1));
    if (minor + 1 >= 1) { // compute, which ES 3.1 adds
        GLuint cp = program("#version 310 es\nlayout(local_size_x=8,local_size_y=8) in; layout(rgba8, binding=0) writeonly uniform highp image2D o; void main(){ imageStore(o, ivec2(gl_GlobalInvocationID.xy), vec4(0.0,1.0,0.0,1.0)); }", nullptr, GL_COMPUTE_SHADER);
        if (cp) { GLuint ct, cf; glGenTextures_(1, &ct); glBindTexture_(GL_TEXTURE_2D, ct); glTexStorage2D_(GL_TEXTURE_2D, 1, GL_RGBA8, 64, 64); glUseProgram_(cp); glBindImageTexture_(0, ct, 0, 0, 0, GL_WRITE_ONLY, GL_RGBA8); glDispatchCompute_(8, 8, 1); glMemoryBarrier_(GL_ALL_BARRIER_BITS); glGenFramebuffers_(1, &cf); glBindFramebuffer_(GL_FRAMEBUFFER, cf); glFramebufferTexture2D_(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, ct, 0); check(at(33, 33) == 0xFF00FF00, L"compute shader", L"ES 3.1"); }
    } else say(L"[INFO] Graphics: ES 3.0 only, no compute shaders");
#ifdef GLES_DESKTOP
    const int loads[] = {200}, frames = 5;
#else
    const int loads[] = {1000, 3000, 6000}, frames = 60;
#endif
    for (int calls : loads) { double worst = 0, cpu = 0; sync(); double a = now(), prev = a; for (int i = 0; i < frames; ++i) { double q = now(); draw(s, calls, float(i) * .01f); cpu += now() - q; sync(); double z = now(); worst = (std::max)(worst, z - prev); prev = z; } say(L"[INFO] Graphics: 1080p, " + std::to_wstring(calls) + L" draw calls: " + num((now() - a) / frames, 2) + L" ms a frame, worst " + num(worst, 2) + L", of which processor " + num(cpu / frames, 2)); }
    if (window) {
        EGLint w = 0, h = 0; eglQuerySurface_(d, sf, EGL_WIDTH, &w); eglQuerySurface_(d, sf, EGL_HEIGHT, &h); eglSwapInterval_(d, 1); int f = 0; double a = now(), prev = a, worst = 0; bool ok = true;
        while (now() - a < 6000 && ok) {
            draw(s, 1000, float(f) * .01f); glBindFramebuffer_(GL_READ_FRAMEBUFFER, s.fbo); glReadBuffer_(GL_COLOR_ATTACHMENT0); glBindFramebuffer_(GL_DRAW_FRAMEBUFFER, 0); glBlitFramebuffer_(0, 0, s.w, s.h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_LINEAR);
            ok = eglSwapBuffers_(d, sf); if (pump) pump(); ++f; double z = now(); if (f > 5) worst = (std::max)(worst, z - prev); prev = z;
        }
        check(ok && f > 60 && !glGetError_(), L"shown on screen", std::to_wstring(w) + L"x" + std::to_wstring(h) + L", " + num(1000.0 * f / (now() - a)) + L" FPS, worst frame " + num(worst) + L" ms" + (ok ? L"" : L", " + egl()));
    }
    eglMakeCurrent_(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); eglDestroySurface_(d, sf); eglDestroyContext_(d, c); eglTerminate_(d); return !g_bad;
}
