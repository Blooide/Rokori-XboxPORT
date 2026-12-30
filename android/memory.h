// mmap, munmap, mprotect, madvise and mremap on Windows' memory. Part of kernel.cpp.
// Windows can be asked what a page is, but it answers for all the like ones that follow too, and looks at each of them first. Rokori's allocator keeps
// hundreds of megabytes in one piece and gives them back 64 KB at a time: thousands of times when a game is left, and every time Windows looked through all
// the rest. Leaving an almost empty game made it look at 48 million pages, and a real one held the picture for four seconds. So what each page is, is noted
// here, and Windows is never asked. Nor is anything done with the lock held but reading and writing those notes.
constexpr u64 kPage = 4096;
constexpr u64 up(u64 v) { return (v + kPage - 1) & ~(kPage - 1); }
enum : uint8_t { kIn = 8, kGone = 16 }; // a page: its lowest three bits as in mmap (1 read, 2 write, 4 run); kIn: Windows has memory for it; kGone: given back by a partial unmap
struct Region { u64 size, live; std::vector<uint8_t> page; }; // live: bytes not gone
std::map<u64, Region> g_regions; SRWLOCK g_memLock = SRWLOCK_INIT;
ULONG page_flags(i64 prot) { return prot & 4 ? PAGE_EXECUTE_READ : prot & 2 ? PAGE_READWRITE : prot & 1 ? PAGE_READONLY : PAGE_NOACCESS; }
void* P(u64 v) { return reinterpret_cast<void*>(v); }
template <class F> int each_region(u64 a, u64 n, F f) { // with the lock held: calls f(region, from, to) for every part of [a, a+n) that we mapped; how many there were
    auto it = g_regions.upper_bound(a); if (it != g_regions.begin()) --it;
    int hit = 0;
    while (it != g_regions.end() && it->first < a + n) {
        auto cur = it++; u64 s = (std::max)(a, cur->first), e = (std::min)(a + n, cur->first + cur->second.size);
        if (s < e) { ++hit; f(cur, s, e); }
    }
    return hit;
}
using It = std::map<u64, Region>::iterator;
struct Run { u64 from, to; uint8_t is; u64 piece; }; // piece: the region it is part of. Windows does nothing for parts of two in one call
void runs(It it, u64 s, u64 e, std::vector<Run>& out) { // neighbours that are alike
    const uint8_t* p = it->second.page.data(); const u64 b = it->first; for (u64 i = (s - b) / kPage, end = (e - b) / kPage; i < end;) { u64 k = i + 1; while (k < end && p[k] == p[i]) ++k; out.push_back({b + i * kPage, b + k * kPage, p[i], b}); i = k; }
}
void mark(It it, u64 s, u64 e, uint8_t is) { auto& r = it->second; for (u64 i = (s - it->first) / kPage; i < (e - it->first) / kPage; ++i) { auto& p = r.page[size_t(i)]; if ((p ^ is) & kGone) r.live += is & kGone ? 0 - kPage : kPage; p = is; } }
int noted(u64 a, u64 n, uint8_t is) { Lock l(g_memLock); each_region(a, n, [&](It it, u64 s, u64 e) { mark(it, s, e, is); }); return 0; }
int found(u64 a, u64 n, std::vector<Run>& v) { AcquireSRWLockShared(&g_memLock); const int hit = each_region(a, n, [&](It it, u64 s, u64 e) { runs(it, s, e, v); }); ReleaseSRWLockShared(&g_memLock); return hit; }
int commit(u64 a, u64 n, i64 prot) { // memory for pages that had none
    if (!VirtualAllocFromApp(P(a), size_t(n), MEM_COMMIT, PAGE_READWRITE)) return -ENOMEM_;
    ULONG old; return (prot & 7) == 3 || (prot & 7) == 2 || VirtualProtectFromApp(P(a), size_t(n), page_flags(prot), &old) ? 0 : err();
}
// Makes the pages of v what prot says. The caller owns them, so nobody else changes them meanwhile.
int set_pages(std::vector<Run> const& v, i64 prot) {
    if ((prot & 6) == 6) return -EACCES_; // Xbox never allows writable and executable together
    const uint8_t want = uint8_t(prot & 7); ULONG old;
    for (size_t i = 0; i < v.size();) {
        auto act = [&](Run const& r) { return !(r.is & kIn) ? want ? 1 : 0 : page_flags(r.is & 7) == page_flags(want) ? 0 : 2; }; // 1: needs memory, 2: other rights; what has no memory is out of reach already
        const int what = act(v[i]); u64 to = v[i].to; size_t k = i + 1; while (k < v.size() && v[k].piece == v[i].piece && v[k].from == to && act(v[k]) == what) to = v[k++].to;
        const u64 a = v[i].from, n = to - a; if (what == 1) { if (int e = commit(a, n, prot)) return e; } else if (what == 2 && !VirtualProtectFromApp(P(a), size_t(n), page_flags(prot), &old)) return err();
        if (what && (prot & 4)) FlushInstructionCache(GetCurrentProcess(), P(a), size_t(n));
        for (; i < k; ++i) { const uint8_t is = uint8_t(want | (what == 1 || v[i].is & kIn ? kIn : 0)); if (is != v[i].is) noted(v[i].from, v[i].to - v[i].from, is); }
    }
    return 0;
}
i64 file_fill(int fd, u64 at, u64 n, i64 off);
std::map<u64, u64> g_views; // files mapped to be written and shared: where, and how much
i64 map_shared(int fd, u64 n, i64 off); // below
i64 k_munmap(u64 a, u64 n) {
    if (a % kPage || !n) return -EINVAL_;
    n = up(n); std::vector<u64> whole; std::vector<Run> part;
    {
        Lock l(g_memLock); if (auto v = g_views.find(a); v != g_views.end()) { if (n >= v->second) { UnmapViewOfFile(P(a)); g_views.erase(v); } return 0; }
        each_region(a, n, [&](It it, u64 s, u64 e) {
            const bool all = s == it->first && e == it->first + it->second.size; if (!all) { const size_t was = part.size(); runs(it, s, e, part); mark(it, s, e, kGone); if (it->second.live) return; part.resize(was); }
            whole.push_back(it->first); g_regions.erase(it); // Windows keeps the place taken until it is freed below
        });
    }
    for (u64 b : whole) VirtualFree(P(b), 0, MEM_RELEASE);
    for (size_t i = 0; i < part.size();) { if (!(part[i].is & kIn)) { ++i; continue; } const u64 s = part[i].from, piece = part[i].piece; u64 e = part[i].to; for (++i; i < part.size() && part[i].piece == piece && part[i].from == e && part[i].is & kIn; ++i) e = part[i].to; VirtualFree(P(s), size_t(e - s), MEM_DECOMMIT); }
    return 0;
}
i64 k_mmap(u64 a, u64 n, i64 prot, i64 flags, int fd, i64 off) {
    if (!n || off % i64(kPage)) return -EINVAL_;
    n = up(n); if (n > (1ull << 46)) return -ENOMEM_;
    if ((prot & 6) == 6) return -EACCES_;
    const bool anon = flags & 0x20, fixed = flags & 0x100010, noReplace = flags & 0x100000;
    if (!anon && (flags & 3) == 1 && (prot & 2)) return fixed ? -ENODEV_ : map_shared(fd, n, off);
    u64 at = 0; const i64 first = anon ? prot : 3; // a file's contents are written first
    if (fixed) {
        if (a % kPage) return -EINVAL_;
        Lock l(g_memLock); auto it = g_regions.upper_bound(a); if (it != g_regions.begin()) --it;
        if (it != g_regions.end() && a >= it->first && a + n <= it->first + it->second.size) { if (noReplace) return -EEXIST_; VirtualFree(P(a), size_t(n), MEM_DECOMMIT); mark(it, a, a + n, 0); at = a; }
    }
    const bool inside = at; if (!at) {
        void* p = a && !(a & 0xFFFF) ? VirtualAllocFromApp(P(a), size_t(n), MEM_RESERVE, PAGE_NOACCESS) : nullptr;
        if (!p && fixed) return noReplace ? -EEXIST_ : -ENOMEM_;
        if (!p) p = VirtualAllocFromApp(nullptr, size_t(n), MEM_RESERVE, PAGE_NOACCESS);
        if (!p) return -ENOMEM_;
        at = u64(p);
    }
    if (first & 7) if (i64 e = commit(at, n, first)) { if (!inside) VirtualFree(P(at), 0, MEM_RELEASE); return e; }
    if ((first & 4) && anon) FlushInstructionCache(GetCurrentProcess(), P(at), size_t(n));
    const uint8_t is = first & 7 ? uint8_t(kIn | (first & 7)) : 0; if (inside) noted(at, n, is); else { Region r{n, n, std::vector<uint8_t>(size_t(n / kPage), is)}; Lock l(g_memLock); g_regions[at] = std::move(r); }
    if (!anon) { // a private copy of the file's current contents
        i64 e = file_fill(fd, at, n, off); if (e >= 0) e = set_pages({{at, at + n, is, at}}, prot);
        if (e < 0) { k_munmap(at, n); return e; }
    }
    return i64(at);
}
i64 k_mprotect(u64 a, u64 n, i64 prot) {
    if (a % kPage) return -EINVAL_;
    if (!n) return 0;
    n = up(n); std::vector<Run> v; if (found(a, n, v)) return set_pages(v, prot);
    if ((prot & 6) == 6) return -EACCES_;
    ULONG old; return VirtualProtectFromApp(P(a), size_t(n), page_flags(prot), &old) ? 0 : err(); // part of a loaded library
}
// Zeroes over memory that is not in the processor's cache, and need not come into it.
void wipe(u64 a, u64 e) { const __m128i z = _mm_setzero_si128(); for (; a < e; a += 64) for (int i = 0; i < 64; i += 16) _mm_stream_si128(reinterpret_cast<__m128i*>(a + i), z); _mm_sfence(); }
// MADV_DONTNEED: the pages must read as zero from now on. For small pieces, by far the most, writing the zeroes is the cheapest way: no call into Windows, no
// other core interrupted, and nothing to fetch again when the piece is used next, which it soon is. Windows counts memory as the app's either way until it is
// released, so nothing is lost. Large pieces go back and are taken anew.
i64 k_madvise(u64 a, u64 n, i64 advice) {
    if (a % kPage) return -EINVAL_;
    if (advice == 8) return -EINVAL_;      // MADV_FREE: callers fall back to MADV_DONTNEED
    if (advice != 4) return 0;             // the rest are hints
    n = up(n); std::vector<Run> v; if (!found(a, n, v)) return -ENOMEM_;
    for (auto& r : v) {
        if (!(r.is & kIn)) continue; const u64 size = r.to - r.from; if ((r.is & 2) && size <= (256 << 10)) { wipe(r.from, r.to); continue; }
        VirtualFree(P(r.from), size_t(size), MEM_DECOMMIT); if (int e = commit(r.from, size, r.is & 7)) { noted(r.from, size, 0); return e; }
    }
    return 0;
}
i64 k_mremap(u64 a, u64 was, u64 n, i64 flags) {
    was = up(was); n = up(n);
    if (n <= was) { if (n < was) k_munmap(a + n, was - n); return i64(a); }
    if (!(flags & 1)) return -ENOMEM_;
    i64 b = k_mmap(0, n, 3, 0x22, -1, 0); if (b < 0) return b;
    memcpy(P(u64(b)), P(a), size_t(was)); k_munmap(a, was); return b;
}
