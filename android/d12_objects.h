// The things ANGLE makes: buffers, textures, views, shaders, states. Part of direct12.cpp.
struct Lock12 { Lock12(); ~Lock12(); }; // one thread at a time; costs nothing for the thread that draws (see direct12.cpp)
void device_ref(ID3D11Device** d); std::atomic<u32> g_ids{1};
template <class I> struct Child : I {
    std::atomic<ULONG> refs{1}; u32 id = g_ids++; virtual ~Child() {}
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; } ULONG STDMETHODCALLTYPE Release() override { const ULONG n = --refs; if (!n) { Lock12 l; delete this; } return n; }
    virtual bool is(REFIID) { return false; }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** p) override { if (!p) return E_POINTER; if (i == __uuidof(IUnknown) || i == __uuidof(ID3D11DeviceChild) || i == __uuidof(I) || is(i)) { *p = static_cast<I*>(this); AddRef(); return S_OK; } *p = nullptr; return E_NOINTERFACE; }
    void STDMETHODCALLTYPE GetDevice(ID3D11Device** d) override { device_ref(d); }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT* n, void*) override { if (n) *n = 0; return DXGI_ERROR_NOT_FOUND; } HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return S_OK; } HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return S_OK; }
};
u64 mix(u64 h, u64 v) { h ^= v; h *= 0x9E3779B97F4A7C15ull; return h ^ (h >> 29); }
u64 hash(const void* p, size_t n, u64 h = 0x51ED270B0A1F39C1ull) { const u8* b = static_cast<const u8*>(p); for (; n >= 8; n -= 8, b += 8) { u64 v; memcpy(&v, b, 8); h = mix(h, v); } u64 v = n; memcpy(&v, b, n); return mix(h, v ^ (u64(n) << 56)); }

// ---- formats ----
struct Block { u32 bytes, w, h; };
Block block_of(DXGI_FORMAT f) { switch (int(f)) {
    case 1: case 2: case 3: case 4: return {16, 1, 1}; case 5: case 6: case 7: case 8: return {12, 1, 1}; case 9: case 10: case 11: case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22: return {8, 1, 1};
    case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 31: case 32: case 33: case 34: case 35: case 36: case 37: case 38: case 39: case 40: case 41: case 42: case 43: case 44: case 45: case 46: case 47: case 67: case 87: case 88: case 89: case 90: case 91: case 92: case 93: return {4, 1, 1};
    case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55: case 56: case 57: case 58: case 59: case 85: case 86: case 115: return {2, 1, 1}; case 60: case 61: case 62: case 63: case 64: case 65: return {1, 1, 1};
    case 70: case 71: case 72: case 79: case 80: case 81: return {8, 4, 4}; case 73: case 74: case 75: case 76: case 77: case 78: case 82: case 83: case 84: case 94: case 95: case 96: case 97: case 98: case 99: return {16, 4, 4}; default: return {0, 1, 1}; } }
bool two_planes(DXGI_FORMAT f) { const int n = int(f); return (n >= 19 && n <= 22) || (n >= 44 && n <= 47); } // depth and stencil lie apart
DXGI_FORMAT copy_format(DXGI_FORMAT f, u32 plane) { if (two_planes(f)) return plane ? DXGI_FORMAT_R8_TYPELESS : DXGI_FORMAT_R32_TYPELESS; if (f == DXGI_FORMAT_D32_FLOAT) return DXGI_FORMAT_R32_TYPELESS; if (f == DXGI_FORMAT_D16_UNORM) return DXGI_FORMAT_R16_TYPELESS; return f; }

// ---- pictures ----
struct Image { ID3D12Resource* r = nullptr; DXGI_FORMAT f{}; u32 w = 0, h = 0, d = 1, mips = 1, layers = 1, planes = 1, samples = 1, quality = 0; bool deep = false, mixed = false; u32 state = 0; std::vector<u32> each;
    u32 subs() const { return mips * layers * planes; } };
void image_state(Image& t, u32 m0, u32 mn, u32 l0, u32 ln, u32 want) {
    const bool read = !(want & ~(kReads | 0x20)); /* or as depth */ auto fine = [&](u32 s) { return read ? (s & want) == want : s == want; };
    if (!t.mixed) { if (fine(t.state)) return; ++epoch; if (mn == t.mips && ln == t.layers) { barrier(t.r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, t.state, want); t.state = want; return; } t.mixed = true; t.each.assign(t.subs(), t.state); }
    for (u32 p = 0; p < t.planes; ++p) for (u32 l = l0; l < l0 + ln; ++l) for (u32 m = m0; m < m0 + mn; ++m) { u32& s = t.each[m + l * t.mips + p * t.mips * t.layers]; if (!fine(s)) { barrier(t.r, m + l * t.mips + p * t.mips * t.layers, s, want); s = want; ++epoch; } }
    for (u32 s : t.each) if (s != t.each[0]) return; t.mixed = false; t.state = t.each[0];
}
// ---- buffers ----
// Three kinds. "cpu": plain memory (staging). "up": in memory both sides see; written by taking a new piece, so nobody waits. Else: local to the chip,
// written by a copy in the stream of commands. A local buffer that is written whole again and again becomes an "up" one.
struct Coming { Slice s; u64 at; u32 to, n; /* bytes; or for pictures: */ u32 sub, x, y, z, w, h, d, pitch, plane; }; // on its way back from the chip
struct Buf final : Child<ID3D11Buffer> {
    D3D11_BUFFER_DESC d{}; Slice s; u8* cpu = nullptr; bool up = false, alone = false; int wholes = 0; u64 used = 0; u32 version = 1, binds = 0; std::vector<Coming> coming;
    // What was written there, in ordinary memory, for buffers that get read back: ANGLE fills its lists from a copy of what the program wrote, and asking the
    // chip for it stopped everything until the chip had caught up, some times a frame.
    u8* mirror = nullptr; bool wanted = false, known = false; bool open = false; // open: being written through Map, into the mirror
    void note(u32 at, const void* data, u32 n) { if (!wanted) return; if (!at && n == d.ByteWidth) { if (!mirror) mirror = static_cast<u8*>(malloc(n)); known = mirror != nullptr; } if (known) memcpy(mirror + at, data, n); }
    u32 element() const { return d.StructureByteStride; }
    ~Buf() override { retire(up ? uploads : locals, s); free(cpu); free(mirror); for (auto& c : coming) retire(readbacks, c.s); }
    bool is(REFIID i) override { return i == __uuidof(ID3D11Resource); } void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* t) override { *t = D3D11_RESOURCE_DIMENSION_BUFFER; } void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {} UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; } void STDMETHODCALLTYPE GetDesc(D3D11_BUFFER_DESC* o) override { *o = d; }
};
struct Sub { u8* p = nullptr; u32 pitch = 0, slice = 0; };
struct Pic : Image { std::vector<Sub> cpu; std::vector<Coming> coming; D3D11_USAGE usage{}; Ground ground; ~Pic() { if (r) dead.push_back({now, nullptr, {}, r, ground}); for (auto& s : cpu) free(s.p); for (auto& c : coming) retire(readbacks, c.s); }
    u32 mw(u32 m) const { return (std::max)(1u, w >> m); } u32 mh(u32 m) const { return (std::max)(1u, h >> m); } u32 md(u32 m) const { return deep ? (std::max)(1u, d >> m) : 1; } };
template <class I, class D, D3D11_RESOURCE_DIMENSION Kind> struct Texture final : Child<I> { D d{}; Pic t; bool is(REFIID i) override { return i == __uuidof(ID3D11Resource); } void STDMETHODCALLTYPE GetType(D3D11_RESOURCE_DIMENSION* k) override { *k = Kind; } void STDMETHODCALLTYPE SetEvictionPriority(UINT) override {} UINT STDMETHODCALLTYPE GetEvictionPriority() override { return 0; } void STDMETHODCALLTYPE GetDesc(D* o) override { *o = d; } };
using Tex2 = Texture<ID3D11Texture2D, D3D11_TEXTURE2D_DESC, D3D11_RESOURCE_DIMENSION_TEXTURE2D>; using Tex3 = Texture<ID3D11Texture3D, D3D11_TEXTURE3D_DESC, D3D11_RESOURCE_DIMENSION_TEXTURE3D>;
Pic* pic(ID3D11Resource* r) { if (!r) return nullptr; D3D11_RESOURCE_DIMENSION k; r->GetType(&k); return k == D3D11_RESOURCE_DIMENSION_TEXTURE2D ? &static_cast<Tex2*>(r)->t : k == D3D11_RESOURCE_DIMENSION_TEXTURE3D ? &static_cast<Tex3*>(r)->t : nullptr; }
Buf* buf(ID3D11Resource* r) { if (!r) return nullptr; D3D11_RESOURCE_DIMENSION k; r->GetType(&k); return k == D3D11_RESOURCE_DIMENSION_BUFFER ? static_cast<Buf*>(r) : nullptr; }

// ---- views ----
struct Handles { D3D12_DESCRIPTOR_HEAP_TYPE type; std::vector<D3D12_CPU_DESCRIPTOR_HANDLE> free; std::vector<ID3D12DescriptorHeap*> heaps; u32 step = 0;
    D3D12_CPU_DESCRIPTOR_HANDLE get() { if (free.empty()) { D3D12_DESCRIPTOR_HEAP_DESC d{type, 512, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0}; ID3D12DescriptorHeap* h = nullptr; if (bad(dev->CreateDescriptorHeap(&d, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&h)), "view heap")) return {}; heaps.push_back(h); step = dev->GetDescriptorHandleIncrementSize(type); auto a = h->GetCPUDescriptorHandleForHeapStart(); for (u32 i = 512; i--;) free.push_back({a.ptr + SIZE_T(i) * step}); } auto h = free.back(); free.pop_back(); return h; } };
Handles hView{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV}, hTarget{D3D12_DESCRIPTOR_HEAP_TYPE_RTV}, hDepth{D3D12_DESCRIPTOR_HEAP_TYPE_DSV}, hSampler{D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER}; // copied from at once when used, so free again as soon as the view is
template <class I, class D> struct View : Child<I> {
    D d{}; ID3D11Resource* of = nullptr; Image* t = nullptr; Buf* b = nullptr; u32 version = 0, m0 = 0, mn = 1, l0 = 0, ln = 1; D3D12_CPU_DESCRIPTOR_HANDLE h{}; Handles* from = nullptr;
    ~View() override { if (h.ptr) from->free.push_back(h); if (of) of->Release(); } bool is(REFIID i) override { return i == __uuidof(ID3D11View); } void STDMETHODCALLTYPE GetResource(ID3D11Resource** r) override { *r = of; of->AddRef(); } void STDMETHODCALLTYPE GetDesc(D* o) override { *o = d; }
};
using Srv = View<ID3D11ShaderResourceView, D3D11_SHADER_RESOURCE_VIEW_DESC>; using Rtv = View<ID3D11RenderTargetView, D3D11_RENDER_TARGET_VIEW_DESC>; using Dsv = View<ID3D11DepthStencilView, D3D11_DEPTH_STENCIL_VIEW_DESC>;

// ---- shaders and states ----
struct Code { std::vector<u8> bytes; u64 key = 0; u32 views = 0, samplers = 0, constants = 0; u8 kind[32] = {}; }; // how many of each it uses; kind: what sort of picture each view is
void read_code(Code& c, const void* p, size_t n) {
    c.bytes.assign(static_cast<const u8*>(p), static_cast<const u8*>(p) + n); c.key = hash(p, n); auto w = [&](size_t at) { u32 v = 0; if (at + 4 <= n) memcpy(&v, c.bytes.data() + at, 4); return v; }; if (w(0) != 0x43425844) return;
    static const u8 kinds[] = {0, 1, 2, 4, 6, 8, 9, 3, 5, 7, 10, 1, 1}; // Direct3D 12's numbers for them
    for (u32 i = 0, k = w(28); i < k && i < 64; ++i) { const size_t at = w(32 + i * 4), id = w(at); if (id != 0x58454853 && id != 0x52444853) continue; const size_t words = w(at + 12); // SHEX, SHDR
        for (size_t j = 2; j < words;) { const u32 t = w(at + 8 + j * 4), op = t & 0x7FF, len = op == 53 ? w(at + 12 + j * 4) : t >> 24 & 0x7F; if (!len) break; const u32 r = w(at + 16 + j * 4);
            if (op == 88 || op == 161 || op == 162) { c.views = (std::max)(c.views, r + 1); if (r < 32) c.kind[r] = op == 88 ? kinds[(std::min)(t >> 11 & 31, 12u)] : 1; } else if (op == 90) c.samplers = (std::max)(c.samplers, r + 1); else if (op == 89) c.constants = (std::max)(c.constants, r + 1); j += len; } }
}
template <class I> struct Shader final : Child<I> { Code c; }; using Vsh = Shader<ID3D11VertexShader>; using Psh = Shader<ID3D11PixelShader>; using Gsh = Shader<ID3D11GeometryShader>;
struct Layout final : Child<ID3D11InputLayout> { std::vector<D3D12_INPUT_ELEMENT_DESC> e; std::vector<std::string> names; u64 key = 0; };
template <class I, class D, class N> struct State final : Child<I> { D d{}; N n{}; u64 key = 0; void STDMETHODCALLTYPE GetDesc(D* o) override { *o = d; } };
using Blend = State<ID3D11BlendState, D3D11_BLEND_DESC, D3D12_BLEND_DESC>; using Depth = State<ID3D11DepthStencilState, D3D11_DEPTH_STENCIL_DESC, D3D12_DEPTH_STENCIL_DESC>; using Raster = State<ID3D11RasterizerState, D3D11_RASTERIZER_DESC, D3D12_RASTERIZER_DESC>;
struct Smp final : Child<ID3D11SamplerState> { D3D11_SAMPLER_DESC d{}; D3D12_CPU_DESCRIPTOR_HANDLE h{}; ~Smp() override { if (h.ptr) hSampler.free.push_back(h); } void STDMETHODCALLTYPE GetDesc(D3D11_SAMPLER_DESC* o) override { *o = d; } };
// Asks whether the chip has come this far, or how many dots were visible.
void forget(struct Ask* q);
struct Ask final : Child<ID3D11Query> { ~Ask() override { if (open) forget(this); } D3D11_QUERY_DESC d{}; u64 at = 0; int slot = -1; bool open = false; u64 sum = 0; std::vector<std::pair<int, u64>> parts; bool is(REFIID i) override { return i == __uuidof(ID3D11Asynchronous); } UINT STDMETHODCALLTYPE GetDataSize() override { return d.Query == D3D11_QUERY_EVENT || d.Query == D3D11_QUERY_OCCLUSION_PREDICATE ? 4 : d.Query == D3D11_QUERY_TIMESTAMP_DISJOINT ? sizeof(D3D11_QUERY_DATA_TIMESTAMP_DISJOINT) : 8; } void STDMETHODCALLTYPE GetDesc(D3D11_QUERY_DESC* o) override { *o = d; } };
