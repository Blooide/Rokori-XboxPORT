// A thread of its own for drawing. Part of gl.cpp, before the table of functions.
//
// The engine makes all its OpenGL calls on one thread, some ten for each object, and ANGLE turns them into Direct3D on that same thread: while one works the
// other stands still. Here the engine's thread only writes down what it wants, in order, and the drawing thread does it on another core. Rules that keep
// OpenGL's promises: whatever a call points at is copied when it is made, unless it lies in a buffer of OpenGL's own; and a call that answers something waits
// until everything before it is done. What is not known to be harmless takes that second way (s_ functions). mine() is true only on the engine's drawing
// thread, so the same code can run on either side: p_ functions queue there, and go straight to ANGLE on the drawing thread itself and everywhere else.
#include <intrin.h>
namespace stream {
struct alignas(16) Head { void (*run)(void*); unsigned size; unsigned id; }; // followed by the call's arguments and its copied data; without run: a gap at the end
constexpr unsigned long long kRing = 32ull << 20; constexpr size_t kInline = 1 << 20; // larger data gets memory of its own
// What came before each drawing call, and how long those took: where a slow one waits cannot be seen from its sum. Bits: see kBefore in gl.cpp.
enum { Program = 1, Target = 2, Cleared = 4, Texture = 8, Upload = 16, Block = 32, Draws = 128 }; unsigned char g_class[1500]; unsigned g_mark; struct Drawn { unsigned n; unsigned long long t; }; Drawn g_after[64], g_spread[6]; std::atomic<unsigned> g_perUs{2600};
void note_draw(unsigned long long took) { auto& a = g_after[g_mark & 63]; ++a.n; a.t += took; const unsigned long long us = took / g_perUs.load(std::memory_order_relaxed); auto& s = g_spread[us < 10 ? 0 : us < 30 ? 1 : us < 100 ? 2 : us < 300 ? 3 : us < 1000 ? 4 : 5]; ++s.n; s.t += took; g_mark = 0; }
unsigned char* g_ring; alignas(64) std::atomic<unsigned long long> g_put{0}; alignas(64) std::atomic<unsigned long long> g_got{0}; alignas(64) std::atomic<int> g_asleep{0};
alignas(64) std::atomic<unsigned long> g_owner{0}; HANDLE g_ownerThread; unsigned long long g_at; int g_held; // the last two: the engine's side only
std::atomic<size_t> g_large{0}; // bytes in memory of their own
bool g_on; std::atomic<unsigned long> g_worker{0};
unsigned long long g_time[1500], g_calls[1500], g_busy, g_syncs, g_syncBy[1500]; std::atomic<unsigned long long> g_syncWait{0}; // for the report; the first three belong to the drawing thread
void (*g_beforeWait)(); unsigned long long g_skip; // called before the engine's side waits for the other; time the drawing thread spent waiting inside a call
__forceinline bool mine() { return __readgsdword(0x48) == g_owner.load(std::memory_order_relaxed); }
void publish() { g_held = 0; g_put.store(g_at); if (g_asleep.load()) WakeByAddressSingle(&g_put); }
void wait_room(unsigned long long need) { if (g_beforeWait) g_beforeWait(); publish(); for (int i = 0; g_at + need - g_got.load(std::memory_order_acquire) > kRing; ++i) { if (i < 2000) _mm_pause(); else Sleep(1); } }
__forceinline void* place(size_t bytes, void (*run)(void*), unsigned id) {
    const unsigned long long need = (sizeof(Head) + bytes + 15) & ~15ull; const unsigned long long left = kRing - (g_at & (kRing - 1));
    if (left < need) { if (g_at + left + need - g_got.load(std::memory_order_acquire) > kRing) wait_room(left + need); auto* h = reinterpret_cast<Head*>(g_ring + (g_at & (kRing - 1))); h->run = nullptr; h->size = unsigned(left); g_at += left; }
    else if (g_at + need - g_got.load(std::memory_order_acquire) > kRing) wait_room(need);
    auto* h = reinterpret_cast<Head*>(g_ring + (g_at & (kRing - 1))); h->run = run; h->size = unsigned(need); h->id = id; g_at += need; return h + 1;
}
__forceinline void placed() { if (++g_held >= 16) publish(); }
template <class F> __forceinline void push(unsigned id, F f) { static_assert(std::is_trivially_copyable_v<F>); void* p = place(sizeof(F), [](void* q) { (*static_cast<F*>(q))(); }, id); memcpy(p, &f, sizeof f); placed(); }
// With a copy of n bytes at data, whose address f is called with. Null stays null.
template <class F> void push_data(unsigned id, const void* data, size_t n, F f) {
    static_assert(std::is_trivially_copyable_v<F>); struct X { F f; }; constexpr size_t kAt = (sizeof(X) + 15) & ~size_t(15); if (!data) { push(id, [f] { f(static_cast<const void*>(nullptr)); }); return; }
    if (n <= kInline) { auto* p = static_cast<unsigned char*>(place(kAt + n, [](void* q) { static_cast<X*>(q)->f(static_cast<const void*>(static_cast<unsigned char*>(q) + kAt)); }, id)); memcpy(p, &f, sizeof f); memcpy(p + kAt, data, n); placed(); return; }
    for (int i = 0; g_large > 96u << 20; ++i) { if (!i) { if (g_beforeWait) g_beforeWait(); publish(); } Sleep(1); } void* own = malloc(n); if (!own) { f(data); return; } memcpy(own, data, n); g_large += n; push(id, [f, own, n] { f(static_cast<const void*>(own)); free(own); g_large -= n; }); publish();
}
// Runs f over there and waits for it, and so for all that was asked before.
template <class F> void sync(unsigned id, F&& f) {
    struct Job { std::remove_reference_t<F>* f; std::atomic<int> done{0}; } job{&f}; Job* j = &job; if (g_beforeWait) g_beforeWait(); LARGE_INTEGER a, b; QueryPerformanceCounter(&a); ++g_syncs; ++g_syncBy[id];
    push(id, [j] { (*j->f)(); auto* d = &j->done; d->store(1); WakeByAddressSingle(d); }); rx::Waits waits; publish(); for (int i = 0; i < 4000 && !job.done.load(std::memory_order_acquire); ++i) _mm_pause(); int zero = 0; while (!job.done.load()) WaitOnAddress(&job.done, &zero, 4, INFINITE); QueryPerformanceCounter(&b); g_syncWait += b.QuadPart - a.QuadPart;
}
void finish() { if (mine()) sync(0, [] {}); }
DWORD WINAPI work(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL); g_worker = GetCurrentThreadId(); unsigned long long at = g_got; unsigned long long t = __rdtsc();
    for (;;) {
        unsigned long long end = g_put.load(std::memory_order_acquire);
        if (at == end) { for (int i = 0; i < 6000 && (end = g_put.load(std::memory_order_acquire)) == at; ++i) _mm_pause(); if (at == end) { g_asleep = 1; while ((end = g_put.load()) == at) WaitOnAddress(&g_put, &at, 8, INFINITE); g_asleep = 0; } t = __rdtsc(); }
        while (at != end) { auto* h = reinterpret_cast<Head*>(g_ring + (at & (kRing - 1))); const unsigned size = h->size, id = h->id; if (h->run) { h->run(h + 1); const unsigned long long n = __rdtsc(), took = n - t - g_skip; g_skip = 0; g_time[id] += took; ++g_calls[id]; g_busy += took; if (const unsigned k = g_class[id]) { if (k == Draws) note_draw(took); else if (k != Upload || !(g_mark & 64)) g_mark |= k; g_mark &= ~64u; } t = n; } at += size; g_got.store(at, std::memory_order_release); }
    }
}
bool start() { if (g_ring) return true; g_ring = static_cast<unsigned char*>(VirtualAlloc(nullptr, size_t(kRing), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)); if (!g_ring) return false; HANDLE t = CreateThread(nullptr, 0, work, nullptr, 0, nullptr); if (!t) return false; CloseHandle(t); return true; }
// The calling thread's drawing goes through the queue from now on, if no other thread's does.
bool take() {
    const unsigned long me = GetCurrentThreadId(); if (!g_on) return false; if (g_owner == me) return true; if (g_owner && WaitForSingleObject(g_ownerThread, 0) != WAIT_OBJECT_0) return false; if (!start()) return false;
    if (g_ownerThread) CloseHandle(g_ownerThread); g_ownerThread = OpenThread(SYNCHRONIZE, FALSE, me); for (int i = 0; g_got.load() != g_put.load(); ++i) Sleep(0); g_at = g_put; g_held = 0; g_owner = me; return true;
}
void leave() { if (mine()) { finish(); g_owner = 0; } }
}
