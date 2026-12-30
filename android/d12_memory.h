// Memory the graphics chip reads, in small pieces, and when a piece may be used again. Part of direct12.cpp.
using u8 = unsigned char; using u32 = unsigned; using u64 = unsigned long long;
ID3D12Device* dev; ID3D12CommandQueue* queue; ID3D12Fence* fence; HANDLE fenceEvent; ID3D12GraphicsCommandList* cl; bool listOpen; HRESULT gone = S_OK;
u64 now = 1; // the number the fence gets once the commands being written now are done
u64 finished; u64 done() { const u64 v = fence->GetCompletedValue(); if (v == ~0ull) { if (SUCCEEDED(gone)) gone = dev->GetDeviceRemovedReason(); return finished = ~0ull; } return finished = v; } bool done(u64 v) { return v <= finished || v <= done(); }
void (*say_)(std::string const&); void say(std::string const& s) { if (say_) say_(s); } std::string hex(u32 v) { char b[16]; snprintf(b, sizeof b, "0x%X", v); return b; }
bool bad(HRESULT hr, const char* what) { if (SUCCEEDED(hr)) return false; static int told; if (told++ < 30) say(std::string("direct12: ") + what + " failed, " + hex(u32(hr))); if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_HUNG || hr == DXGI_ERROR_DEVICE_RESET) { if (SUCCEEDED(gone)) say("direct12: the device was lost before that, reason " + hex(u32(dev->GetDeviceRemovedReason()))); gone = hr; } return true; }
// A real Direct3D 12 answers a wrong request that has no result, such as making a view, by giving up the whole device, and the next call that has one tells.
// So it is asked after each: then the report names the step. Costs next to nothing.
bool lost_at(const char* what, u32 a = 0, u32 b = 0, u32 c = 0) {
    HRESULT hr = dev->GetDeviceRemovedReason();
#ifdef RX_STATS // tests: pretend, at one step
    static char at[64]; static const bool asked = GetEnvironmentVariableA("RX_FAIL12", at, sizeof at) != 0; if (asked && std::equal(at, at + strlen(at) + 1, what, what + strlen(what) + 1, [](char x, char y) { return x == y || (x == '_' && y == ' '); })) hr = DXGI_ERROR_INVALID_CALL;
#endif
    if (SUCCEEDED(hr)) return false; if (SUCCEEDED(gone)) { gone = hr; say(std::string("direct12: the device was lost at: ") + what + " (" + std::to_string(a) + ", " + std::to_string(b) + ", " + std::to_string(c) + "), reason " + hex(u32(hr))); } return true;
}
struct Watch { LARGE_INTEGER a; Watch() { QueryPerformanceCounter(&a); } double ms() const { static LARGE_INTEGER hz; if (!hz.QuadPart) QueryPerformanceFrequency(&hz); LARGE_INTEGER b; QueryPerformanceCounter(&b); return double(b.QuadPart - a.QuadPart) * 1000 / double(hz.QuadPart); } };
rx12::Figures count_; void submit(); void open();
void wait_for(u64 v) { if (done(v)) return; if (v >= now) submit(); if (done(v)) return; Watch w; ++count_.waits; fence->SetEventOnCompletion(v, fenceEvent); for (int i = 0; !done(v) && i < 100; ++i) WaitForSingleObject(fenceEvent, 100); count_.wait_ms += w.ms(); }

struct Page { ID3D12Resource* r; u8* cpu; u64 gpu; u32 state; u64 list; bool promoted; };
struct Slice { Page* p = nullptr; u32 at = 0, size = 0; int cls = -1; u32 skip = 0; /* left out at its beginning: see lone */ u8* cpu() const { return p->cpu + at; } u64 gpu() const { return p->gpu + at; } explicit operator bool() const { return p; } };
// Sizes come in steps of a quarter, so at most a fifth of a piece is wasted. Upload memory has 64 KB more at its end: a shader may read past what it was given.
constexpr u32 kUnit = 256, kTail = 65536; constexpr u64 kKeep = 8ull << 20; // larger pieces are given back to Windows, not kept
int class_of(u64 n, u64& size) { u64 k = (n + kUnit - 1) / kUnit; if (!k) k = 1; if (k <= 8) { size = k * kUnit; return int(k) - 1; } unsigned long e; _BitScanReverse64(&e, k - 1); const u64 q = (k - 1) >> (e - 2); size = ((q + 1) << (e - 2)) * kUnit; return 8 + int(e - 3) * 4 + int(q - 4); }
struct Store { D3D12_HEAP_TYPE type; std::vector<Slice> free[96]; u64 bytes = 0; } uploads{D3D12_HEAP_TYPE_UPLOAD}, locals{D3D12_HEAP_TYPE_DEFAULT}, readbacks{D3D12_HEAP_TYPE_READBACK}, bounce{D3D12_HEAP_TYPE_DEFAULT};
std::unordered_set<Page*> pages; std::vector<ID3D12Heap*> fields; // all there are, to give everything back at once
// Making and giving back memory are calls into Windows' kernel, a quarter of a millisecond together on the console. So nothing may do it for each object drawn.
void kernel_call() {
#ifdef RX_STATS // tests: as slow as there
    static const bool slow = GetEnvironmentVariableA("RX_SLOWMEM", nullptr, 0) != 0; if (slow) { Watch w; while (w.ms() < .12) {} }
#endif
}
Page* new_page(Store& st, u64 bytes) {
    kernel_call(); ++count_.made;
    D3D12_HEAP_PROPERTIES h{}; h.Type = st.type; D3D12_RESOURCE_DESC d{}; d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER; d.Width = bytes; d.Height = d.DepthOrArraySize = d.MipLevels = 1; d.SampleDesc.Count = 1; d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    const auto first = st.type == D3D12_HEAP_TYPE_UPLOAD ? D3D12_RESOURCE_STATE_GENERIC_READ : st.type == D3D12_HEAP_TYPE_READBACK ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COMMON; ID3D12Resource* r = nullptr;
    if (bad(dev->CreateCommittedResource(&h, D3D12_HEAP_FLAG_NONE, &d, first, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r)), "memory")) return nullptr;
    auto* p = new Page{r, nullptr, r->GetGPUVirtualAddress(), 0, 0, false}; if (st.type != D3D12_HEAP_TYPE_DEFAULT) { D3D12_RANGE none{0, 0}; if (bad(r->Map(0, st.type == D3D12_HEAP_TYPE_UPLOAD ? &none : nullptr, reinterpret_cast<void**>(&p->cpu)), "memory for writing")) { r->Release(); delete p; return nullptr; } } st.bytes += bytes; count_.memory += bytes; pages.insert(p); return p;
}
Slice take(Store& st, u64 n) {
    u64 size; const int c = class_of(n, size); if (size <= kKeep && c < 96) if (auto& f = st.free[c]; !f.empty()) { Slice s = f.back(); f.pop_back(); return s; }
    const u64 many = size <= kKeep && size < 1u << 20 ? (1u << 20) / size : 1, tail = st.type == D3D12_HEAP_TYPE_UPLOAD ? kTail : 0; Page* p = new_page(st, many * size + tail); if (!p) return {};
    const int cls = size <= kKeep && c < 96 ? c : -1; for (u64 i = many; --i;) st.free[c].push_back({p, u32(i * size), u32(size), cls}); return {p, 0, u32(size), cls};
}
// For buffers that shaders read as lists: a view counts in elements from the start of the page, so the slice must begin at a whole number of them. ANGLE makes
// and drops such a buffer for nearly every object of a game; up to 1.0.3 each had a page of its own, and that alone took 40 to 70 ms of a frame.
Slice lone(Store& st, u64 n, u32 element) { ++count_.lists; 
#ifdef RX_STATS // tests: as in 1.0.3, to compare
    static const bool before = GetEnvironmentVariableA("RX_LONE", nullptr, 0) != 0; if (before) { n = (n + 255) & ~255ull; Page* p = new_page(st, n + kTail); return p ? Slice{p, 0, u32(n), -1} : Slice{}; }
#endif
    u32 step = (std::max)(element, 1u); while (step & 15) step *= 2; Slice s = take(st, n + step); if (s) { s.skip = (step - s.at % step) % step; s.at += s.skip; s.size -= s.skip; } return s; }
// Things to give back once the chip has finished with them.
// Pictures that are only read lie in large pieces of memory too: making one then needs no call into the kernel. Places are handed out like the slices above.
struct Ground { ID3D12Heap* h = nullptr; u64 at = 0; int cls = -1; }; std::vector<Ground> grounds[80]; Ground field; u64 fieldLeft; constexpr u64 kField = 64ull << 20, kPlace = 65536;
Ground take_ground(u64 n) { 
#ifdef RX_STATS
    static const bool never = GetEnvironmentVariableA("RX_NOGROUND", nullptr, 0) != 0; if (never) return {};
#endif
    u64 size; const int c = class_of((n + kPlace - 1) / kPlace * kUnit, size); size = size / kUnit * kPlace; if (c >= 80 || size > kField / 4) return {}; if (auto& f = grounds[c]; !f.empty()) { Ground g = f.back(); f.pop_back(); return g; }
    if (fieldLeft < size) { D3D12_HEAP_DESC d{}; d.SizeInBytes = kField; d.Properties.Type = D3D12_HEAP_TYPE_DEFAULT; d.Flags = D3D12_HEAP_FLAG_ALLOW_ONLY_NON_RT_DS_TEXTURES; ID3D12Heap* h = nullptr; if (FAILED(dev->CreateHeap(&d, __uuidof(ID3D12Heap), reinterpret_cast<void**>(&h)))) return {}; field = {h, 0, -1}; fieldLeft = kField; fields.push_back(h); } // what was left of the last one is not used
    Ground g{field.h, field.at, c}; field.at += size; fieldLeft -= size; return g; }
struct Dead { u64 at; Store* st; Slice s; IUnknown* o; Ground g; }; std::deque<Dead> dead;
void retire(Store& st, Slice const& s) { if (s) dead.push_back({now, &st, s, nullptr, {}}); } void retire(IUnknown* o) { if (o) dead.push_back({now, nullptr, {}, o, {}}); }
void sweep() { done(); while (!dead.empty() && dead.front().at <= finished) { Dead d = dead.front(); dead.pop_front(); if (d.o) { d.o->Release(); if (d.g.h) grounds[d.g.cls].push_back(d.g); } else if (d.s.cls >= 0) { d.s.at -= d.s.skip; d.s.size += d.s.skip; d.s.skip = 0; d.st->free[d.s.cls].push_back(d.s); } else { D3D12_RESOURCE_DESC x = d.s.p->r->GetDesc(); d.st->bytes -= x.Width; count_.memory -= x.Width; kernel_call(); d.s.p->r->Release(); pages.erase(d.s.p); delete d.s.p; } } }

// Barriers are gathered and written before the next command that needs them.
std::vector<D3D12_RESOURCE_BARRIER> fences; u64 listNo = 1; u64 epoch = 1; // epoch: grows whenever something left the state that drawing needs
void barrier(ID3D12Resource* r, u32 sub, u32 from, u32 to) { D3D12_RESOURCE_BARRIER b{}; b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION; b.Transition = {r, sub, D3D12_RESOURCE_STATES(from), D3D12_RESOURCE_STATES(to)}; fences.push_back(b); }
void flush_barriers() { if (!fences.empty()) { ++count_.barriers; cl->ResourceBarrier(UINT(fences.size()), fences.data()); fences.clear(); } }
constexpr u32 kReads = 0x1 | 0x2 | 0x40 | 0x80 | 0x200 | 0x800, kShader = 0xC0; // everything memory can be read as; read by shaders
// Local memory is shared by many buffers and has one state. Between lists of commands it falls back to "common", from which the first use sets it silently.
void page_state(Page* p, u32 want) {
    if (p->cpu) return; if (p->list != listNo) { p->list = listNo; p->state = 0; p->promoted = true; } if (!p->state) { p->state = want; if (want == 0x400) ++epoch; return; } const bool read = !(want & ~kReads);
    if (read ? (p->state & want) == want : p->state == want) return; if (read && p->promoted && !(p->state & ~kReads)) { p->state |= want; return; }
    const u32 to = read ? kReads : want; barrier(p->r, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, p->state, to); p->state = to; p->promoted = false; if (!read) ++epoch;
}
