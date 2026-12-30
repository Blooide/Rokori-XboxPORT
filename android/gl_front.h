// The engine's side of its OpenGL calls: what must be known at once, and what must be copied. Part of gl.cpp, after gl_textures.h; see gl_stream.h.
template <class F> void over(unsigned id, F f) { if (stream::mine()) stream::push(id, f); else f(); }
template <class F> void over_data(unsigned id, const void* data, size_t n, F f) { if (stream::mine()) stream::push_data(id, data, n, f); else f(data); }
template <class F> void over_wait(unsigned id, F f) { if (stream::mine()) stream::sync(id, f); else f(); }

// ---- objects drawn ----
// For every object the engine switches its vertex inputs on, says where they lie, draws, and switches them off. Off and on again before the next object is
// nothing, yet ANGLE looks up its vertex layout anew each time. So switching waits until something is drawn, and what says the same again is left out.
// Only without a vertex array object; those keep their own state and go straight through.
void settle(Buffers& b) { if (b.vao) return; for (unsigned d = b.want ^ b.have; d; d &= d - 1) { const GLuint i = GLuint(__builtin_ctz(d)); if (b.want >> i & 1) p_glEnableVertexAttribArray(i); else p_glDisableVertexAttribArray(i); } b.have = b.want; }
SYSV void x_glEnableVertexAttribArray(GLuint i) { Buffers* b = here(); if (b && !b->vao && i < 16) { b->want |= 1u << i; return; } rx::ForeignStack fs; p_glEnableVertexAttribArray(i); }
SYSV void x_glDisableVertexAttribArray(GLuint i) { Buffers* b = here(); if (b && !b->vao && i < 16) { b->want &= ~(1u << i); return; } rx::ForeignStack fs; p_glDisableVertexAttribArray(i); }
bool same_place(Buffers* b, GLuint i, GLint size, GLenum type, bool norm, bool whole, GLsizei stride, const void* p) {
    if (!b || i >= 16) return false; const GLuint buf = b->bound_array; if (!buf && p) b->client |= 1u << i; else b->client &= ~(1u << i); if (b->vao) { b->client &= ~(1u << i); return false; }
    auto& a = b->attr[i]; if (a.buf == buf && a.size == size && a.type == type && a.norm == norm && a.whole == whole && a.stride == stride && a.p == p && buf) return true; a = {buf, size, type, stride, p, norm, whole}; return false; }
SYSV void x_glVertexAttribPointer(GLuint i, GLint size, GLenum type, GLboolean norm, GLsizei stride, const void* p) { if (same_place(here(), i, size, type, norm, false, stride, p)) return; rx::ForeignStack fs; p_glVertexAttribPointer(i, size, type, norm, stride, p); }
SYSV void x_glVertexAttribIPointer(GLuint i, GLint size, GLenum type, GLsizei stride, const void* p) { if (same_place(here(), i, size, type, false, true, stride, p)) return; rx::ForeignStack fs; p_glVertexAttribIPointer(i, size, type, stride, p); }
template <class F> void draw(bool indices, const void* p, F f) { // vertices or indices in the engine's own memory may change as soon as we return, so then we wait
    Buffers* b = here(); if (b) settle(*b); ++g_draws; f(); if (b && ((b->client & b->want) || (indices && p && !b->elements())) && stream::mine()) stream::finish(); }
SYSV void x_glDrawArrays(GLenum m, GLint a, GLsizei n) { rx::ForeignStack fs; draw(false, nullptr, [&] { p_glDrawArrays(m, a, n); }); }
SYSV void x_glDrawArraysInstanced(GLenum m, GLint a, GLsizei n, GLsizei c) { rx::ForeignStack fs; draw(false, nullptr, [&] { p_glDrawArraysInstanced(m, a, n, c); }); }
SYSV void x_glDrawElements(GLenum m, GLsizei n, GLenum t, const void* p) { rx::ForeignStack fs; draw(true, p, [&] { p_glDrawElements(m, n, t, p); }); }
SYSV void x_glDrawElementsInstanced(GLenum m, GLsizei n, GLenum t, const void* p, GLsizei c) { rx::ForeignStack fs; draw(true, p, [&] { p_glDrawElementsInstanced(m, n, t, p, c); }); }
SYSV void x_glDrawRangeElements(GLenum m, GLuint a, GLuint z, GLsizei n, GLenum t, const void* p) { rx::ForeignStack fs; draw(true, p, [&] { p_glDrawRangeElements(m, a, z, n, t, p); }); }
SYSV void x_glBindVertexArray(GLuint v) { rx::ForeignStack fs; if (Buffers* b = here()) b->vao = v; p_glBindVertexArray(v); }
SYSV void x_glDeleteVertexArrays(GLsizei n, const GLuint* ids) { rx::ForeignStack fs; if (Buffers* b = here()) for (GLsizei i = 0; ids && i < n; ++i) if (ids[i]) { b->vaoElements.erase(ids[i]); if (b->vao == ids[i]) b->vao = 0; } p_glDeleteVertexArrays(n, ids); }

// ---- names ----
// New names are asked for ahead of need, 64 at a time, so that making a texture does not wait for the drawing thread.
void gen(Buffers* b, int kind, void (*real)(GLsizei, GLuint*), unsigned id, GLsizei n, GLuint* out) {
    if (!b || n < 0 || !out || !stream::mine()) { if (stream::mine()) stream::sync(id, [&] { real(n, out); }); else real(n, out); return; } auto& q = b->names[kind]; auto ask = [&] { q.asked = true; auto* more = &q.more; stream::push(id, [real, more] { auto* m = new GLuint[64]; real(64, m); more->store(m); }); };
    for (GLsizei i = 0; i < n;) { if (q.n) { out[i++] = q.name[--q.n]; continue; } if (GLuint* m = q.more.exchange(nullptr)) { memcpy(q.name, m, 256); delete[] m; q.n = 64; q.asked = false; continue; } if (!q.asked) ask(); stream::finish(); } if (q.n < 32 && !q.asked) ask();
}
void new_buffer(Buffers& b, GLuint* out) { gen(&b, 0, r_glGenBuffers, i_glGenBuffers, 1, out); }
SYSV void x_glGenBuffers(GLsizei n, GLuint* o) { rx::ForeignStack fs; gen(here(), 0, r_glGenBuffers, i_glGenBuffers, n, o); } SYSV void x_glGenTextures(GLsizei n, GLuint* o) { rx::ForeignStack fs; gen(here(), 1, r_glGenTextures, i_glGenTextures, n, o); }
SYSV void x_glGenFramebuffers(GLsizei n, GLuint* o) { rx::ForeignStack fs; gen(here(), 2, r_glGenFramebuffers, i_glGenFramebuffers, n, o); } SYSV void x_glGenRenderbuffers(GLsizei n, GLuint* o) { rx::ForeignStack fs; gen(here(), 3, r_glGenRenderbuffers, i_glGenRenderbuffers, n, o); }

// ---- textures ----
SYSV void x_glPixelStorei(GLenum n, GLint v) { rx::ForeignStack fs; if (Buffers* b = here()) switch (n) { case GL_UNPACK_ALIGNMENT: b->align = v; break; case GL_UNPACK_ROW_LENGTH: b->row = v; break; case GL_UNPACK_IMAGE_HEIGHT: b->height = v; break; case GL_UNPACK_SKIP_ROWS: b->skipRows = v; break; case GL_UNPACK_SKIP_PIXELS: b->skipPixels = v; break; case GL_UNPACK_SKIP_IMAGES: b->skipImages = v; break; } p_glPixelStorei(n, v); }
size_t pixel_size(GLenum f, GLenum t) { // 0: not known here
    switch (t) { case GL_UNSIGNED_SHORT_5_6_5: case GL_UNSIGNED_SHORT_4_4_4_4: case GL_UNSIGNED_SHORT_5_5_5_1: return 2; case GL_UNSIGNED_INT_2_10_10_10_REV: case GL_UNSIGNED_INT_10F_11F_11F_REV: case GL_UNSIGNED_INT_5_9_9_9_REV: case GL_UNSIGNED_INT_24_8: return 4; case GL_FLOAT_32_UNSIGNED_INT_24_8_REV: return 8; }
    size_t c = 0, s = 0; switch (f) { case GL_RED: case GL_RED_INTEGER: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: c = 1; break; case GL_RG: case GL_RG_INTEGER: case GL_LUMINANCE_ALPHA: c = 2; break; case GL_RGB: case GL_RGB_INTEGER: c = 3; break; case GL_RGBA: case GL_RGBA_INTEGER: case 0x80E1 /* BGRA */: c = 4; break; }
    switch (t) { case GL_UNSIGNED_BYTE: case GL_BYTE: s = 1; break; case GL_UNSIGNED_SHORT: case GL_SHORT: case GL_HALF_FLOAT: case 0x8D61 /* the older half float */: s = 2; break; case GL_UNSIGNED_INT: case GL_INT: case GL_FLOAT: s = 4; break; } return c * s;
}
size_t picture_size(const Buffers& b, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLenum t, bool deep) { // how far OpenGL reads from the given address
    const size_t p = pixel_size(f, t); if (!p || w <= 0 || h <= 0 || d <= 0) return 0; const size_t a = size_t(b.align), line = ((b.row > 0 ? size_t(b.row) : size_t(w)) * p + a - 1) / a * a, page = line * (deep && b.height > 0 ? size_t(b.height) : size_t(h));
    return (deep ? size_t(b.skipImages) + size_t(d) - 1 : 0) * page + (size_t(b.skipRows) + size_t(h) - 1) * line + (size_t(b.skipPixels) + size_t(w)) * p;
}
template <class F> void picture(unsigned id, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLenum t, bool deep, const void* p, F go) {
    Buffers* b = here(); if (!stream::mine()) { go(p); return; } if (!p || (b && b->bound_unpack)) { stream::push(id, [go, p] { go(p); }); return; } const size_t n = b ? picture_size(*b, w, h, d, f, t, deep) : 0; if (n) stream::push_data(id, p, n, go); else stream::sync(id, [&] { go(p); });
}
void doubt(GLenum kind, GLenum format) { if (Buffers* b = here(); b && stream::mine()) { const unsigned long long k = (unsigned long long)(kind) << 32 | format; if (!b->good.count(k)) b->doubt = k; } } // whether ANGLE takes this format is asked for with glGetError
SYSV void x_glTexImage2D(GLenum t, GLint l, GLint in, GLsizei w, GLsizei h, GLint bo, GLenum f, GLenum ty, const void* p) { rx::ForeignStack fs; doubt(1, GLenum(in)); picture(i_glTexImage2D, w, h, 1, f, ty, false, p, [=](const void* q) { r_glTexImage2D(t, l, in, w, h, bo, f, ty, q); }); }
SYSV void x_glTexImage3D(GLenum t, GLint l, GLint in, GLsizei w, GLsizei h, GLsizei d, GLint bo, GLenum f, GLenum ty, const void* p) { rx::ForeignStack fs; doubt(2, GLenum(in)); picture(i_glTexImage3D, w, h, d, f, ty, true, p, [=](const void* q) { r_glTexImage3D(t, l, in, w, h, d, bo, f, ty, q); }); }
SYSV void x_glTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void* p) { rx::ForeignStack fs; picture(i_glTexSubImage2D, w, h, 1, f, ty, false, p, [=](const void* q) { TextureClock c(size_t(w > 0 ? w : 0) * size_t(h > 0 ? h : 0) / 16); r_glTexSubImage2D(t, l, x, y, w, h, f, ty, q); }); }
SYSV void x_glTexSubImage3D(GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLenum ty, const void* p) { rx::ForeignStack fs; picture(i_glTexSubImage3D, w, h, d, f, ty, true, p, [=](const void* q) { TextureClock c(size_t(w > 0 ? w : 0) * size_t(h > 0 ? h : 0) / 16 * size_t(d > 0 ? d : 0)); r_glTexSubImage3D(t, l, x, y, z, w, h, d, f, ty, q); }); }
// Blocks are converted on the drawing thread and its helpers (gl_textures.h); from here they only go along.
template <class F> void blocks(unsigned id, const void* p, GLsizei n, F go) { Buffers* b = here(); if (!stream::mine()) go(p); else if (!p || (b && b->bound_unpack)) stream::push(id, [go, p] { go(p); }); else stream::push_data(id, p, size_t(n > 0 ? n : 0), go); }
SYSV void x_glCompressedTexImage2D(GLenum t, GLint l, GLenum in, GLsizei w, GLsizei h, GLint bo, GLsizei n, const void* p) { rx::ForeignStack fs; doubt(1, in); blocks(i_glCompressedTexImage2D, p, n, [=](const void* q) { r_glCompressedTexImage2D(t, l, in, w, h, bo, n, q); }); }
SYSV void x_glCompressedTexImage3D(GLenum t, GLint l, GLenum in, GLsizei w, GLsizei h, GLsizei d, GLint bo, GLsizei n, const void* p) { rx::ForeignStack fs; doubt(2, in); blocks(i_glCompressedTexImage3D, p, n, [=](const void* q) { r_glCompressedTexImage3D(t, l, in, w, h, d, bo, n, q); }); }
SYSV void x_glCompressedTexSubImage2D(GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLsizei n, const void* p) { rx::ForeignStack fs; blocks(i_glCompressedTexSubImage2D, p, n, [=](const void* q) { compressed_2d(t, l, x, y, w, h, f, n, q); }); }
SYSV void x_glCompressedTexSubImage3D(GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d, GLenum f, GLsizei n, const void* p) { rx::ForeignStack fs; blocks(i_glCompressedTexSubImage3D, p, n, [=](const void* q) { compressed_3d(t, l, x, y, z, w, h, d, f, n, q); }); }
SYSV void x_glTexStorage2D(GLenum t, GLsizei l, GLenum f, GLsizei w, GLsizei h) { rx::ForeignStack fs; doubt(3, f); over(i_glTexStorage2D, [=] { storage_2d(t, l, f, w, h); }); }
SYSV void x_glTexStorage3D(GLenum t, GLsizei l, GLenum f, GLsizei w, GLsizei h, GLsizei d) { rx::ForeignStack fs; doubt(4, f); over(i_glTexStorage3D, [=] { storage_3d(t, l, f, w, h, d); }); }
SYSV void x_glRenderbufferStorage(GLenum t, GLenum f, GLsizei w, GLsizei h) { rx::ForeignStack fs; doubt(5, f); p_glRenderbufferStorage(t, f, w, h); } SYSV void x_glRenderbufferStorageMultisample(GLenum t, GLsizei s, GLenum f, GLsizei w, GLsizei h) { rx::ForeignStack fs; doubt(6 + GLenum(s), f); p_glRenderbufferStorageMultisample(t, s, f, w, h); }
SYSV void x_glDeleteTextures(GLsizei n, const GLuint* ids) { rx::ForeignStack fs; over_data(i_glDeleteTextures, ids, size_t(n > 0 ? n : 0) * 4, [n](const void* q) { delete_textures(n, static_cast<const GLuint*>(q)); }); }

// ---- shaders ----
// Compiling and linking go along; the engine waits only when it asks how that went. What drawing itself adds to long frames is measured over there.
std::atomic<long long> g_shaderTime{0}; struct ShaderClock { LARGE_INTEGER a; ShaderClock() { QueryPerformanceCounter(&a); } ~ShaderClock() { LARGE_INTEGER b; QueryPerformanceCounter(&b); g_shaderTime += b.QuadPart - a.QuadPart; } };
SYSV void x_glLinkProgram(GLuint p) { rx::ForeignStack fs; over(i_glLinkProgram, [p] { ShaderClock c; r_glLinkProgram(p); }); } SYSV void x_glCompileShader(GLuint p) { rx::ForeignStack fs; over(i_glCompileShader, [p] { ShaderClock c; r_glCompileShader(p); }); }
SYSV void x_glGetProgramiv(GLuint p, GLenum n, GLint* v) { rx::ForeignStack fs; over_wait(i_glGetProgramiv, [=] { ShaderClock c; r_glGetProgramiv(p, n, v); }); } SYSV void x_glProgramBinary(GLuint p, GLenum f, const void* d, GLsizei n) { rx::ForeignStack fs; over_data(i_glProgramBinary, d, size_t(n > 0 ? n : 0), [=](const void* q) { ShaderClock c; r_glProgramBinary(p, f, q, n); }); }

// ---- fences ----
// The engine waits in each frame for the chip to be done with the one before. The drawing thread keeps that promise itself, before it shows a picture (see
// show). Here such a wait only means: that frame has been shown, or, while the two threads are a frame apart, the one before it.
struct Fence { GLsync real; unsigned long long frame; bool queued; };
SYSV GLsync x_glFenceSync(GLenum c, GLbitfield f) { rx::ForeignStack fs; auto* x = new Fence{nullptr, g_sent + 1, stream::mine()}; if (x->queued) stream::push(i_glFenceSync, [=] { x->real = r_glFenceSync(c, f); }); else { x->real = plain_fence(c, f); if (!x->real) { delete x; return nullptr; } } return reinterpret_cast<GLsync>(x); }
SYSV void x_glDeleteSync(GLsync s) { rx::ForeignStack fs; auto* x = reinterpret_cast<Fence*>(s); if (x) over(i_glDeleteSync, [x] { r_glDeleteSync(x->real); delete x; }); }
SYSV GLenum x_glClientWaitSync(GLsync s, GLbitfield f, GLuint64 t) { RXGL(1398); rx::ForeignStack fs; auto* x = reinterpret_cast<Fence*>(s); if (!x) return GL_WAIT_FAILED; if (!stream::mine()) return plain_wait(x->real, f, t);
    if (!x->queued || x->frame > g_sent) { GLenum r = 0; stream::sync(i_glClientWaitSync, [&] { r = r_glClientWaitSync(x->real, f, t); }); return r; } // made in this very frame: a real question
    const unsigned long long due = x->frame - (g_deep && x->frame ? 1 : 0); if (g_shownFrames.load() >= due) return GL_ALREADY_SIGNALED; if (!t) return GL_TIMEOUT_EXPIRED; return wait_shown(due, t) ? GL_CONDITION_SATISFIED : GL_TIMEOUT_EXPIRED; }
SYSV void x_glWaitSync(GLsync s, GLbitfield f, GLuint64 t) { rx::ForeignStack fs; auto* x = reinterpret_cast<Fence*>(s); if (x) over(i_glWaitSync, [=] { r_glWaitSync(x->real, f, t); }); } SYSV GLboolean x_glIsSync(GLsync s) { return s != nullptr; }
SYSV void x_glGetSynciv(GLsync s, GLenum n, GLsizei c, GLsizei* l, GLint* v) { rx::ForeignStack fs; auto* x = reinterpret_cast<Fence*>(s); if (x) over_wait(i_glGetSynciv, [=] { r_glGetSynciv(x->real, n, c, l, v); }); }

// ---- errors ----
// See listen in gl_buffers.h: errors report themselves, now on the drawing thread, so a little later than the call. That is enough for all but one question:
// whether a format is taken at all. After the first use of each the engine's question waits for the true answer.
SYSV GLenum x_glGetError() { RXGL(1397); Buffers* b = here(); if (b && b->tells && !b->error && !b->doubt) return GL_NO_ERROR; rx::ForeignStack fs; const GLenum e = p_glGetError(); if (b && !e) { b->error = false; if (b->doubt) b->good.insert(b->doubt); } if (b) b->doubt = 0; return e; }
