// Buffers that the engine writes a little at a time. Part of gl.cpp.
//
// Rokori keeps one uniform buffer of 128 KB and maps a slice of 256 to 1024 bytes for every object it draws ("write only, throw the old away, do not
// wait"). A phone's driver hands out the memory itself. ANGLE on Direct3D 11 instead maps a staging copy, for which the processor waits until the graphics
// chip is done with the last one, and then copies the whole 128 KB for the next drawing call. Once per object, that is most of a frame.
// Here the engine writes to plain memory, and every slice it binds goes up in a small buffer of its own, which ANGLE replaces without waiting. Vertices
// and indices that are written whole each frame go up with glBufferSubData, which for such buffers is a plain copy as well.
// The engine sees what OpenGL promises. Whatever is not one of these cases takes the old way (see give_back).
struct Slice { GLuint name = 0; GLsizeiptr size = 0; unsigned age = 0; int block = -1; unsigned turn = 0; GLintptr at = 0; }; // a buffer of its own, or a place in a block (see place_slice)
struct Shadow { // one of the engine's uniform buffers
    unsigned char* mem = nullptr; GLsizeiptr size = 0; std::vector<unsigned> pages; /* when each 256 bytes were last written */ std::unordered_map<unsigned long long, Slice> slices; GLintptr mapAt = 0; GLsizeiptr mapLen = 0; bool mapped = false;
};
struct Plain { unsigned char* mem = nullptr; GLsizeiptr size = 0, len = 0; GLintptr at = 0; bool mapped = false; }; // a vertex or index buffer
struct Bound { GLuint name = 0; GLintptr at = 0; GLsizeiptr size = 0; int block = -1; };
struct Block { GLuint name = 0; unsigned char* mem = nullptr; unsigned turn = 0; std::atomic<int> state{0}; }; // 0 free, 1 being filled, 2 complete
struct Buffers { // for one context; the engine draws with one at a time and shares nothing between them
    std::unordered_map<GLuint, GLsizeiptr> fresh; /* made without contents, so nothing in them is unknown to us */ std::unordered_map<GLuint, Shadow> rings; std::unordered_map<GLuint, Plain> plain; Bound bound[96]; GLuint top = 0; /* one past the highest index in use */ unsigned clock = 0; bool off = false;
    static constexpr int kBlocks = 128; static constexpr GLsizeiptr kBlock = 65536; std::unique_ptr<Block[]> blocks; int block = -1, nextBlock = 0; GLsizeiptr filled = 0; unsigned unit = ~0u; ~Buffers() { if (blocks) for (int i = 0; i < kBlocks; ++i) _aligned_free(blocks[i].mem); }
    bool tells = false; std::atomic<bool> error{false}; unsigned long long doubt = 0; std::unordered_set<unsigned long long> good; // see x_glGetError
    // What the engine has bound, so that asking does not mean waiting. Element buffers belong to the vertex array object.
    GLuint bound_array = 0, bound_uniform = 0, real_uniform = 0 /* what ANGLE has there; ~0: something of ours */, bound_unpack = 0, vao = 0; std::unordered_map<GLuint, GLuint> vaoElements; GLuint& elements() { return vaoElements[vao]; } struct Info { GLsizeiptr size; GLenum use; }; std::unordered_map<GLuint, Info> info;
    struct Attr { GLuint buf = ~0u; GLint size = 0; GLenum type = 0; GLsizei stride = 0; const void* p = nullptr; bool norm = false, whole = false; } attr[16]; unsigned want = 0, have = 0, client = 0; // see gl_front.h
    struct Names { GLuint name[64]; int n = 0; bool asked = false; std::atomic<GLuint*> more{nullptr}; ~Names() { delete[] more.load(); } } names[4]; GLint align = 4, row = 0, height = 0, skipRows = 0, skipPixels = 0, skipImages = 0;
    struct Made { GLsync sync; unsigned long long frame; } made[16] = {}, own[4] = {}; unsigned long long frame = 4; int madeAt = 0, frames = 0, late = 0, phase = 0, tries = 0; bool ahead = false; double all = 0, chip = 0, uneven = 0, last = 0, before = 0, beforeUneven = 0; LARGE_INTEGER shown = {}; // see x_glClientWaitSync
    bool bc7 = false; std::unordered_map<GLuint, int> bc7s; // see gl_textures.h: the textures that are BC7 though the engine made them ETC2, and their levels
};
std::unordered_map<EGLContext, Buffers*> g_buffers; SRWLOCK g_buffersLock = SRWLOCK_INIT; const DWORD g_buffersSlot = TlsAlloc(); bool g_plainBuffers; // the last: tests only, everything the old way
std::atomic<int> g_slowMaps{0}; std::atomic<long long> g_chipWait{0}, g_texTime{0}, g_texTotal{0}, g_texBlocks{0}; // for the pacing line
Buffers* here() { return static_cast<Buffers*>(TlsGetValue(g_buffersSlot)); }
Buffers* buffers() { auto* b = here(); return b && !b->off ? b : nullptr; }
GLuint* bound_at(Buffers& b, GLenum target) { switch (target) { case GL_ARRAY_BUFFER: return &b.bound_array; case GL_UNIFORM_BUFFER: return &b.bound_uniform; case GL_PIXEL_UNPACK_BUFFER: return &b.bound_unpack; case GL_ELEMENT_ARRAY_BUFFER: return &b.elements(); default: return nullptr; } }
GLuint bound_to(GLenum target) { Buffers* b = here(); GLuint* p = b ? bound_at(*b, target) : nullptr; return p ? *p : 0; }
void really(Buffers& b, GLenum target) { if (target == GL_UNIFORM_BUFFER && b.real_uniform != b.bound_uniform) { p_glBindBuffer(target, b.bound_uniform); b.real_uniform = b.bound_uniform; } } // before anything is done through it
void new_buffer(Buffers& b, GLuint* out); std::atomic<unsigned> g_draws{0};
unsigned newest(Shadow& r, GLintptr at, GLsizeiptr n) { unsigned a = 0; for (GLintptr p = at >> 8, e = (at + n + 255) >> 8; p < e && p < GLintptr(r.pages.size()); ++p) a = (std::max)(a, r.pages[size_t(p)]); return a; }
// With a drawing thread (gl_stream.h) the slices need no buffer each. They are gathered in blocks of 64 KB, and a block goes up as a whole, once: instead of
// some two thousand small uploads a frame there are ten. The upload stands in the queue before the first object that uses the block, while the engine is still
// filling it; the drawing thread waits there until it is complete. So whenever the engine's side waits for the other, the open block is completed first.
// This needs a graphics driver that can bind a part of such a buffer, as all of Direct3D 11.1 can.
bool g_canOffset;
void close_block() { Buffers* b = here(); if (!b || b->block < 0) return; auto* s = &b->blocks[size_t(b->block)].state; b->block = -1; s->store(2); WakeByAddressSingle(s); }
void place_slice(Buffers& b, GLuint index, const unsigned char* mem, GLsizeiptr whole, Slice& s);
void open_block(Buffers& b) {
    close_block(); if (!b.blocks) b.blocks.reset(new Block[Buffers::kBlocks]); const int i = b.nextBlock; b.nextBlock = (i + 1) % Buffers::kBlocks; Block& k = b.blocks[size_t(i)];
    for (int spin = 0; k.state.load(std::memory_order_acquire) == 2; ++spin) { if (!spin) stream::publish(); if (spin < 4000) _mm_pause(); else Sleep(1); } // still waiting to go up from the last round
    if (!k.mem) { k.mem = static_cast<unsigned char*>(_aligned_malloc(size_t(Buffers::kBlock), 256)); new_buffer(b, &k.name); const GLuint name = k.name; stream::push(i_glBufferData, [name] { GLint was = 0; r_glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &was); r_glBindBuffer(GL_UNIFORM_BUFFER, name); r_glBufferData(GL_UNIFORM_BUFFER, Buffers::kBlock, nullptr, GL_DYNAMIC_DRAW); r_glBindBuffer(GL_UNIFORM_BUFFER, GLuint(was)); }); }
    ++k.turn; k.state.store(1, std::memory_order_relaxed); b.block = i; b.filled = 0; Block* p = &k;
    stream::push(i_glBufferSubData, [p] { int one = 1; if (p->state.load(std::memory_order_acquire) == 1) { const auto t = __rdtsc(); for (int n = 0; n < 3000 && p->state.load(std::memory_order_acquire) == 1; ++n) _mm_pause(); while (p->state.load() == 1) WaitOnAddress(&p->state, &one, 4, INFINITE); stream::g_skip += __rdtsc() - t; }
        GLint was = 0; r_glGetIntegerv(GL_UNIFORM_BUFFER_BINDING, &was); r_glBindBuffer(GL_UNIFORM_BUFFER, p->name); r_glBufferSubData(GL_UNIFORM_BUFFER, 0, Buffers::kBlock, p->mem); r_glBindBuffer(GL_UNIFORM_BUFFER, GLuint(was)); p->state.store(0, std::memory_order_release); stream::g_mark |= stream::Block | 64; /* this one is ours */ });
}
// Puts a slice into the open block and binds it from there. A block that is used again takes what is still bound from it along.
void bind_slice(Buffers& b, GLuint ring, Shadow& r, GLuint index, GLintptr at, GLsizeiptr n);
void place_slice(Buffers& b, GLuint index, const unsigned char* mem, GLsizeiptr whole, Slice& s) {
    if (b.block < 0 || b.filled + whole > Buffers::kBlock) { open_block(b); const int i = b.block; for (GLuint k = 0; k < b.top; ++k) if (k != index && b.bound[k].block == i && b.bound[k].size) { const Bound x = b.bound[k]; b.bound[k].block = -1; if (auto it = b.rings.find(x.name); it != b.rings.end()) bind_slice(b, x.name, it->second, k, x.at, x.size); }
        if (b.block < 0 || b.filled + whole > Buffers::kBlock) { place_slice(b, index, mem, whole, s); return; } }
    memcpy(b.blocks[size_t(b.block)].mem + b.filled, mem, size_t(whole)); s.block = b.block; s.turn = b.blocks[size_t(b.block)].turn; s.at = b.filled; s.age = b.clock; b.filled += (whole + 255) & ~GLsizeiptr(255);
}
// Binds a slice of a ring, sending it up first if it was written since. Leaves the ring as the current uniform buffer, as OpenGL says.
void bind_slice(Buffers& b, GLuint ring, Shadow& r, GLuint index, GLintptr at, GLsizeiptr n) {
    const GLsizeiptr whole = (std::min)((n + 255) & ~GLsizeiptr(255), r.size - at); Slice& s = r.slices[(unsigned long long)(at) << 32 | (unsigned long long)(whole)];
    if (g_canOffset && stream::mine() && whole <= Buffers::kBlock) {
        if (s.block < 0 || b.blocks[size_t(s.block)].turn != s.turn || newest(r, at, whole) > s.age) place_slice(b, index, r.mem + at, whole, s);
        b.bound[index].block = s.block; p_glBindBufferRange(GL_UNIFORM_BUFFER, index, b.blocks[size_t(s.block)].name, s.at, whole); b.real_uniform = ~0u; return; }
    if (!s.name) { new_buffer(b, &s.name); s.size = whole; p_glBindBuffer(GL_UNIFORM_BUFFER, s.name); p_glBufferData(GL_UNIFORM_BUFFER, whole, r.mem + at, GL_DYNAMIC_DRAW); s.age = b.clock; }
    else if (newest(r, at, whole) > s.age) { p_glBindBuffer(GL_UNIFORM_BUFFER, s.name); p_glBufferSubData(GL_UNIFORM_BUFFER, 0, whole, r.mem + at); s.age = b.clock; }
    p_glBindBufferBase(GL_UNIFORM_BUFFER, index, s.name); p_glBindBuffer(GL_UNIFORM_BUFFER, ring); b.real_uniform = ring;
}
// After a write: what is bound already must show it too.
void written(Buffers& b, GLuint ring, Shadow& r, GLintptr at, GLsizeiptr n) {
    ++b.clock; for (GLintptr p = at >> 8, e = (at + n + 255) >> 8; p < e && p < GLintptr(r.pages.size()); ++p) r.pages[size_t(p)] = b.clock;
    for (GLuint i = 0; i < b.top; ++i) { const Bound& x = b.bound[i]; if (x.name == ring && x.size && x.at < at + n && at < x.at + x.size) bind_slice(b, ring, r, i, x.at, x.size); }
}
void drop(Shadow& r) { for (auto& s : r.slices) if (s.second.name) p_glDeleteBuffers(1, &s.second.name); r.slices.clear(); _aligned_free(r.mem); r.mem = nullptr; }
// Back to the old way for one buffer: its contents go into the real one, and its slices are bound from there.
void give_back(Buffers& b, GLuint ring) {
    auto it = b.rings.find(ring); if (it == b.rings.end()) return; const GLuint was = bound_to(GL_UNIFORM_BUFFER); p_glBindBuffer(GL_UNIFORM_BUFFER, ring); p_glBufferSubData(GL_UNIFORM_BUFFER, 0, it->second.size, it->second.mem);
    for (GLuint i = 0; i < 96; ++i) if (const Bound& x = b.bound[i]; x.name == ring && x.size) p_glBindBufferRange(GL_UNIFORM_BUFFER, i, ring, x.at, x.size); p_glBindBuffer(GL_UNIFORM_BUFFER, was); b.real_uniform = was; drop(it->second); b.rings.erase(it); b.fresh.erase(ring); static int told; if (told++ < 3) say("graphics: a buffer went back to the slow way");
}
SYSV void x_glBufferData(GLenum tg, GLsizeiptr n, const void* data, GLenum use) { RXGL(1390); rx::ForeignStack fs; if (Buffers* b = here()) { really(*b, tg); if (const GLuint id = bound_to(tg)) b->info[id] = {n, use}; }
    if (Buffers* b = tg == GL_UNIFORM_BUFFER ? buffers() : nullptr) { const GLuint id = bound_to(tg); bool again = false; if (auto it = b->rings.find(id); it != b->rings.end()) { if (!data && n == it->second.size) return; /* the same room with nothing in it: we have that */ drop(it->second); b->rings.erase(it); again = true; }
        if (!data && n >= 16384 && use != GL_STATIC_DRAW) b->fresh[id] = n; else b->fresh.erase(id); p_glBufferData(tg, n, data, use); if (again) { for (GLuint i = 0; i < 96; ++i) if (const Bound& x = b->bound[i]; x.name == id && x.size) p_glBindBufferRange(tg, i, id, x.at, x.size); p_glBindBuffer(tg, id); b->real_uniform = id; } return; }
    p_glBufferData(tg, n, data, use);
}
SYSV void x_glBufferSubData(GLenum tg, GLintptr at, GLsizeiptr n, const void* data) { RXGL(1391); rx::ForeignStack fs;
    if (Buffers* b = tg == GL_UNIFORM_BUFFER ? buffers() : nullptr) { const GLuint id = bound_to(tg); if (auto it = b->rings.find(id); it != b->rings.end() && data && at >= 0 && n > 0 && at + n <= it->second.size) { memcpy(it->second.mem + at, data, size_t(n)); written(*b, id, it->second, at, n); return; } b->fresh.erase(id); really(*b, tg); }
    p_glBufferSubData(tg, at, n, data);
}
SYSV void* x_glMapBufferRange(GLenum tg, GLintptr at, GLsizeiptr n, GLbitfield how) { RXGL(1392); rx::ForeignStack fs; Buffers* b = buffers();
    const bool fits = b && !g_plainBuffers && at >= 0 && n > 0 && (how & GL_MAP_WRITE_BIT) && !(how & (GL_MAP_READ_BIT | GL_MAP_FLUSH_EXPLICIT_BIT)) && (how & (GL_MAP_INVALIDATE_RANGE_BIT | GL_MAP_INVALIDATE_BUFFER_BIT));
    if (fits && tg == GL_UNIFORM_BUFFER) { const GLuint id = bound_to(tg); auto it = b->rings.find(id);
        if (it == b->rings.end()) if (auto f = b->fresh.find(id); f != b->fresh.end()) { Shadow r; r.size = f->second; if ((r.mem = static_cast<unsigned char*>(_aligned_malloc(size_t(r.size), 256)))) { memset(r.mem, 0, size_t(r.size)); r.pages.assign(size_t(r.size + 255) >> 8, 0); it = b->rings.emplace(id, std::move(r)).first; static int told; if (told++ < 3) say("graphics: a buffer of " + std::to_string(f->second) + " bytes is written without waiting"); } }
        if (it != b->rings.end() && !it->second.mapped && at + n <= it->second.size) { Shadow& r = it->second; r.mapped = true; r.mapAt = at; r.mapLen = n; return r.mem + at; }
    }
    if (fits && (tg == GL_ARRAY_BUFFER || tg == GL_ELEMENT_ARRAY_BUFFER) && n <= 4 << 20) { const GLuint id = bound_to(tg); const auto known = b->info.find(id); const GLenum use = known == b->info.end() ? 0 : known->second.use; const GLsizeiptr size = known == b->info.end() ? 0 : known->second.size;
        if (id && (use == GL_DYNAMIC_DRAW || use == GL_STREAM_DRAW) && at + n <= size) { Plain& p = b->plain[id]; if (!p.mapped) { if (p.size < size) { _aligned_free(p.mem); p.mem = static_cast<unsigned char*>(_aligned_malloc(size_t(size), 256)); p.size = p.mem ? size : 0; } if (p.mem) { p.mapped = true; p.at = at; p.len = n; return p.mem + at; } } }
    }
    if (b && tg == GL_UNIFORM_BUFFER) give_back(*b, bound_to(tg)); if (Buffers* q = here()) really(*q, tg);
    ++g_slowMaps; if (!g_plainBuffers) { static unsigned long long seen[8]; static int k; GLint use = 0; p_glGetBufferParameteriv(tg, GL_BUFFER_USAGE, &use); const unsigned long long id = (unsigned long long)(tg) << 40 | (unsigned long long)(how) << 24 | unsigned(use); if (k < 8 && std::find(seen, seen + k, id) == seen + k) { seen[k++] = id; say("graphics: a buffer the slow way: target " + hex(int(tg)) + ", how " + hex(int(how)) + ", use " + hex(use) + ", " + std::to_string(n) + " bytes"); } }
    return p_glMapBufferRange(tg, at, n, how);
}
SYSV GLboolean x_glUnmapBuffer(GLenum tg) { RXGL(1393); rx::ForeignStack fs;
    if (Buffers* b = buffers()) {
        if (tg == GL_UNIFORM_BUFFER && !b->rings.empty()) { const GLuint id = bound_to(tg); if (auto it = b->rings.find(id); it != b->rings.end() && it->second.mapped) { it->second.mapped = false; written(*b, id, it->second, it->second.mapAt, it->second.mapLen); return GL_TRUE; } }
        if ((tg == GL_ARRAY_BUFFER || tg == GL_ELEMENT_ARRAY_BUFFER) && !b->plain.empty()) if (auto it = b->plain.find(bound_to(tg)); it != b->plain.end() && it->second.mapped) { Plain& p = it->second; p.mapped = false; p_glBufferSubData(tg, p.at, p.len, p.mem + p.at); return GL_TRUE; }
    } if (Buffers* q = here()) really(*q, tg); return p_glUnmapBuffer(tg);
}
SYSV void x_glBindBufferRange(GLenum tg, GLuint index, GLuint id, GLintptr at, GLsizeiptr n) { RXGL(1394); rx::ForeignStack fs; if (Buffers* b = tg == GL_UNIFORM_BUFFER ? here() : nullptr) b->bound_uniform = id;
    if (Buffers* b = tg == GL_UNIFORM_BUFFER && index < 96 ? buffers() : nullptr) { b->bound[index] = {id, at, n}; b->top = (std::max)(b->top, index + 1); if (auto it = b->rings.find(id); it != b->rings.end()) { if (at >= 0 && !(at & 255) && n > 0 && at + n <= it->second.size) { bind_slice(*b, id, it->second, index, at, n); return; } give_back(*b, id); } }
    if (Buffers* b = tg == GL_UNIFORM_BUFFER ? here() : nullptr) b->real_uniform = id; p_glBindBufferRange(tg, index, id, at, n);
}
SYSV void x_glBindBufferBase(GLenum tg, GLuint index, GLuint id) { RXGL(1395); rx::ForeignStack fs; if (Buffers* b = tg == GL_UNIFORM_BUFFER ? here() : nullptr) b->bound_uniform = id; if (Buffers* b = tg == GL_UNIFORM_BUFFER && index < 96 ? buffers() : nullptr) { b->bound[index] = {id, 0, 0}; give_back(*b, id); } if (Buffers* b = tg == GL_UNIFORM_BUFFER ? here() : nullptr) b->real_uniform = id; p_glBindBufferBase(tg, index, id); }
SYSV void x_glBindBuffer(GLenum tg, GLuint id) { RXGL(1396); rx::ForeignStack fs; if (Buffers* b = tg != GL_UNIFORM_BUFFER && id ? buffers() : nullptr; b && !b->rings.empty() && b->rings.count(id)) give_back(*b, id); if (Buffers* b = here()) if (GLuint* p = bound_at(*b, tg)) {
        if (stream::mine() && (tg == GL_UNIFORM_BUFFER || *p == id) && tg != GL_PIXEL_UNPACK_BUFFER) { *p = id; return; } /* said again, or not needed until something is done through it: see really */ *p = id; if (tg == GL_UNIFORM_BUFFER) b->real_uniform = id; } p_glBindBuffer(tg, id); }
SYSV void x_glGetIntegerv(GLenum n, GLint* v) { rx::ForeignStack fs; if (Buffers* b = here(); b && v) switch (n) { case GL_UNIFORM_BUFFER_BINDING: *v = GLint(b->bound_uniform); return; case GL_ARRAY_BUFFER_BINDING: *v = GLint(b->bound_array); return; case GL_ELEMENT_ARRAY_BUFFER_BINDING: *v = GLint(b->elements()); return; } p_glGetIntegerv(n, v); }
SYSV void x_glGetBufferParameteriv(GLenum tg, GLenum n, GLint* v) { rx::ForeignStack fs; if (Buffers* b = here()) really(*b, tg); p_glGetBufferParameteriv(tg, n, v); } SYSV void x_glFlushMappedBufferRange(GLenum tg, GLintptr at, GLsizeiptr n) { rx::ForeignStack fs; if (Buffers* b = here()) really(*b, tg); p_glFlushMappedBufferRange(tg, at, n); }
SYSV void x_glCopyBufferSubData(GLenum a, GLenum z, GLintptr i, GLintptr j, GLsizeiptr n) { rx::ForeignStack fs; if (Buffers* b = here()) { really(*b, a); really(*b, z); } p_glCopyBufferSubData(a, z, i, j, n); }
SYSV void x_glActiveTexture(GLenum u) { Buffers* b = here(); if (b && b->unit == u && stream::mine()) return; rx::ForeignStack fs; if (b) b->unit = u; p_glActiveTexture(u); } // read or copied by another way
SYSV void x_glDeleteBuffers(GLsizei n, const GLuint* ids) { rx::ForeignStack fs;
    if (Buffers* b = here()) for (GLsizei i = 0; ids && i < n; ++i) if (const GLuint id = ids[i]) { b->info.erase(id); for (GLuint* p : {&b->bound_array, &b->bound_uniform, &b->bound_unpack, &b->elements()}) if (*p == id) *p = 0; if (b->real_uniform == id) b->real_uniform = ~0u; for (auto& a : b->attr) if (a.buf == id) a = {}; }
    if (Buffers* b = buffers()) for (GLsizei i = 0; ids && i < n; ++i) { if (auto it = b->rings.find(ids[i]); it != b->rings.end()) { drop(it->second); b->rings.erase(it); } if (auto it = b->plain.find(ids[i]); it != b->plain.end()) { _aligned_free(it->second.mem); b->plain.erase(it); } b->fresh.erase(ids[i]); for (Bound& x : b->bound) if (ids[i] && x.name == ids[i]) x = {}; }
    p_glDeleteBuffers(n, ids);
}
// In every frame the engine waits until the graphics chip is done with the one before, so the two never work at the same time: 9 ms and 9 ms make 18, and 60
// a second is missed though each alone is quick enough. On a phone the wait also protects memory that the chip may still read. Here nothing depends on it:
// what the engine writes is copied when it is bound (above), and for all else ANGLE and Direct3D keep order themselves. It only holds the engine back. So
// one frame of head start is possible: the wait is then for the chip to be done with the frame before that. It can cost a frame of delay between hand and
// eye, and where the chip alone is too slow it only makes frames uneven. So it is tried only in a game that misses frames while both really take turns, for
// 60 frames, and stays only if those came clearly quicker and no less evenly.
GLsync plain_fence(GLenum c, GLbitfield f) { const GLsync s = p_glFenceSync(c, f); if (Buffers* b = here(); b && s) { b->made[b->madeAt] = {s, b->frame}; b->madeAt = (b->madeAt + 1) & 15; } return s; }
void head_start() { // before each frame is shown
    Buffers* b = here(); if (!b || g_plainBuffers || !g.head_start || stream::g_owner) return; static LARGE_INTEGER hz; if (!hz.QuadPart) QueryPerformanceFrequency(&hz); LARGE_INTEGER t; QueryPerformanceCounter(&t); const double ms = b->shown.QuadPart ? double(t.QuadPart - b->shown.QuadPart) * 1000 / double(hz.QuadPart) : 1000; b->shown = t;
    enum { Watch, Settle, Try, Keep, Rest }; auto clear = [&] { b->frames = b->late = 0; b->all = b->chip = b->uneven = 0; }; const double due = 1000 / rx::refresh_rate; if (g.head_start == 1) { b->ahead = true; b->phase = Keep; }
    if (ms >= 300) { clear(); if (b->phase == Settle || b->phase == Try) { b->ahead = false; b->phase = Watch; } } // nothing moved, or something loaded: no time to judge
    else { ++b->frames; b->all += ms; b->uneven += fabs(ms - b->last); b->late += ms > due * 1.25; b->last = ms;
        if (b->phase == Settle && b->frames == 10) { clear(); b->phase = Try; } else if (b->phase == Rest && b->frames == 1800) { clear(); b->phase = Watch; }
        else if (b->phase != Settle && b->phase != Rest && b->frames == 60) { const double mean = b->all / 60, share = b->chip / b->all, uneven = b->uneven / 60;
            if (b->phase == Watch && b->tries < 2 && b->late >= 8 && share > .2 && share < .75) { b->before = mean; b->beforeUneven = uneven; b->ahead = true; b->phase = Settle; ++b->tries; }
            else if (b->phase == Try) { const bool good = mean < b->before * .93 && uneven < b->beforeUneven * 1.5 + 1; static int told; if (told++ < 12) { char s[160]; snprintf(s, sizeof s, "graphics: a frame of head start: %.1f ms a frame instead of %.1f, change %.1f instead of %.1f: %s", mean, b->before, uneven, b->beforeUneven, good ? "it stays" : "taken back"); say(s); } b->ahead = good; b->phase = good ? Keep : Rest; }
            else if (b->phase == Keep && share > .85 && g.head_start != 1) { b->ahead = false; b->phase = Watch; } // now the chip alone is too slow
            clear(); } }
    if (b->ahead) { auto& o = b->own[b->frame & 3]; if (o.sync) p_glDeleteSync(o.sync); o = {p_glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0), b->frame}; p_glFlush(); } ++b->frame;
}
GLenum plain_wait(GLsync s, GLbitfield f, GLuint64 t) { LARGE_INTEGER a, b; QueryPerformanceCounter(&a);
    if (Buffers* q = here(); q && q->ahead && t >= 1000000000) for (auto& m : q->made) if (m.sync == s && m.frame == q->frame - 1) { if (auto& o = q->own[(q->frame - 2) & 3]; o.sync && o.frame == q->frame - 2) s = o.sync; break; }
    const GLenum r = p_glClientWaitSync(s, f, t); QueryPerformanceCounter(&b); g_chipWait += b.QuadPart - a.QuadPart; if (Buffers* q = here()) { static LARGE_INTEGER hz; if (!hz.QuadPart) QueryPerformanceFrequency(&hz); q->chip += double(b.QuadPart - a.QuadPart) * 1000 / double(hz.QuadPart); } return r; }
// Contexts come and go with every game. One that shares its buffers with another keeps to the old way: its partner could not see our copies.
SYSV EGLContext x_eglCreateContext(EGLDisplay d, EGLConfig c, EGLContext with, const EGLint* a) { rx::ForeignStack fs; const EGLContext k = p_eglCreateContext(d, c, with, a);
    if (k) { AcquireSRWLockExclusive(&g_buffersLock); auto*& b = g_buffers[k]; if (!b) b = new Buffers; if (with) { b->off = true; if (auto it = g_buffers.find(with); it != g_buffers.end()) { if (it->second->rings.empty()) it->second->off = true; say("graphics: contexts share their buffers"); } } ReleaseSRWLockExclusive(&g_buffersLock); } return k;
}
// The engine asks for errors after nearly every call: half of all it makes, and ANGLE takes its time over each. ANGLE can also report an error the moment
// it happens (GL_DEBUG_OUTPUT, synchronous), so "none" needs no asking and a real one is still found and given. checked() makes sure once a frame: should
// an error ever come that was not reported, every question goes to ANGLE again, for good.
bool g_askAlways; void GL_APIENTRY told_error(GLenum, GLenum type, GLuint, GLenum, GLsizei, const GLchar*, const void* who) { if (type == GL_DEBUG_TYPE_ERROR) const_cast<Buffers*>(static_cast<const Buffers*>(who))->error = true; }
void checked() { Buffers* b = here(); if (!b || !b->tells || b->error) return; if (GLenum e = p_glGetError()) { b->tells = false; g_askAlways = true; say("graphics: error " + hex(int(e)) + " came without a report; asking every time from now on"); } }
void listen(Buffers* b) {
    if (!b->bc7) { const char* x = reinterpret_cast<const char*>(p_glGetString(GL_EXTENSIONS)); b->bc7 = x && strstr(x, "GL_EXT_texture_compression_bptc"); static bool told; if (!told) { told = true; say(b->bc7 ? "graphics: textures go to the chip as BC7" : "graphics: no BC7, textures are unpacked"); } }
    if (b->tells || g_askAlways || g_plainBuffers) return; static auto call = reinterpret_cast<void (GL_APIENTRY*)(GLDEBUGPROC, const void*)>(GetProcAddress(static_cast<HMODULE>(g.angle), "glDebugMessageCallbackKHR")); if (!call || p_glGetError()) return; // an error is waiting: it belongs to the engine
    call(told_error, b); p_glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS); p_glEnable(GL_DEBUG_OUTPUT); if (p_glGetError()) return;
    // Proof before trust: a mistake made on purpose must be reported, and be gone afterwards.
    b->error = false; p_glDisable(0x1234); const bool heard = b->error; b->tells = p_glGetError() == GL_INVALID_ENUM && heard && !p_glGetError(); b->error = false; static bool told; if (!told) { told = true; say(b->tells ? "graphics: errors are reported, no need to ask" : "graphics: errors are not reported, asking every time"); }
}
// Which context is in use is asked several times a frame, so it is remembered. The first thread that draws gets the drawing thread to work for it.
struct Current { EGLDisplay d; EGLSurface w, r; EGLContext k; bool known; }; const DWORD g_nowSlot = TlsAlloc(); Current& now() { auto* p = static_cast<Current*>(TlsGetValue(g_nowSlot)); if (!p) TlsSetValue(g_nowSlot, p = new Current{}); return *p; }
SYSV EGLContext x_eglGetCurrentContext() { if (now().known) return now().k; rx::ForeignStack fs; return p_eglGetCurrentContext(); } SYSV EGLDisplay x_eglGetCurrentDisplay() { if (now().known) return now().d; rx::ForeignStack fs; return p_eglGetCurrentDisplay(); } SYSV EGLSurface x_eglGetCurrentSurface(EGLint w) { if (now().known) return w == EGL_READ ? now().r : now().w; rx::ForeignStack fs; return p_eglGetCurrentSurface(w); }
SYSV EGLBoolean x_eglMakeCurrent(EGLDisplay d, EGLSurface w, EGLSurface r, EGLContext k) { rx::ForeignStack fs; if (k && stream::g_on) { static std::atomic<int> told; const bool got = stream::take(); if (got) { rx::engine_thread = GetCurrentThreadId(); rx::drawing_thread = stream::g_worker.load(); rx::watch(); } if (got ? !(told.fetch_or(1) & 1) : !(told.fetch_or(2) & 2)) say(got ? "graphics: a drawing thread of its own" : "graphics: another thread draws as well, by itself"); }
    const EGLBoolean ok = p_eglMakeCurrent(d, w, r, k); if (ok) { now() = {k ? d : EGL_NO_DISPLAY, k ? w : EGL_NO_SURFACE, k ? r : EGL_NO_SURFACE, k, true}; AcquireSRWLockShared(&g_buffersLock); auto it = g_buffers.find(k); Buffers* b = k && it != g_buffers.end() ? it->second : nullptr; TlsSetValue(g_buffersSlot, b); ReleaseSRWLockShared(&g_buffersLock); if (stream::mine()) stream::sync(0, [b] { TlsSetValue(g_buffersSlot, b); if (b) listen(b); }); else if (b) listen(b); if (!k) { if (stream::mine()) rx::engine_thread = 0; stream::leave(); } if (b) { static thread_local bool raised; if (!raised) { raised = true; SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); /* everything waits for the picture */ } } } return ok; }
GLsync g_lastFrame; EGLContext g_lastOf; // see show
SYSV EGLBoolean x_eglDestroyContext(EGLDisplay d, EGLContext k) { rx::ForeignStack fs; const EGLBoolean ok = p_eglDestroyContext(d, k);
    if (ok) { AcquireSRWLockExclusive(&g_buffersLock); if (auto it = g_buffers.find(k); it != g_buffers.end()) { Buffers* b = it->second; if (TlsGetValue(g_buffersSlot) == b) TlsSetValue(g_buffersSlot, nullptr); if (stream::mine()) stream::sync(0, [b] { if (TlsGetValue(g_buffersSlot) == b) TlsSetValue(g_buffersSlot, nullptr); }); if (g_lastOf == k) { g_lastFrame = nullptr; g_lastOf = EGL_NO_CONTEXT; } /* its fences went with it */ if (now().known && now().k == k) now().known = false; for (auto& r : b->rings) _aligned_free(r.second.mem); for (auto& p : b->plain) _aligned_free(p.second.mem); delete b; g_buffers.erase(it); } ReleaseSRWLockExclusive(&g_buffersLock); } return ok;
}
