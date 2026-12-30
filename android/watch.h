// Where the engine's time goes in a real game, for the report. A thread of its own looks some 200 times a second at the engine's drawing thread, and in turn
// at one of the others: is it running, and in which function, or what does it wait for? That costs next to nothing and changes nothing. Functions of the
// engine have no names; they are given by where they begin, which can be looked up in the engine's file. Part of kernel.cpp.
struct Watch2 { SRWLOCK lock = SRWLOCK_INIT; int looks = 0, running = 0, others = 0; std::map<i64, int> calls; std::map<u64, int> mine, theirs, drawer; int drawn = 0; std::map<DWORD, i64> cpu; i64 at = 0, all = 0; } g_look;
u64 function_start(u64 a) { // by the engine's own table for unwinding, which is sorted
    static const int* table; static u64 base, span, hdr; static int count; static bool tried;
    if (!tried) { Lock l(g_libLock); for (auto& m : g_libs) if (m.name == "libroblox.so") { tried = true; base = u64(m.image->base()); span = m.image->span(); const auto* b = m.image->base(); u64 ph; unsigned short n; memcpy(&ph, b + 32, 8); memcpy(&n, b + 56, 2);
        for (int i = 0; i < n && ph + 56u * (i + 1) <= 4096; ++i) { unsigned type; u64 at; memcpy(&type, b + ph + 56 * i, 4); memcpy(&at, b + ph + 56 * i + 16, 8); if (type == 0x6474e550 && at + 12 < span) { const unsigned char* h = b + at; if (h[0] == 1 && h[1] == 0x1b && h[2] == 3 && h[3] == 0x3b) { hdr = base + at; memcpy(&count, h + 8, 4); table = reinterpret_cast<const int*>(h + 12); } } } } }
    if (!table || a < base || a >= base + span) return a; int lo = 0, hi = count; const i64 want = i64(a - hdr); while (lo < hi) { const int k = (lo + hi) / 2; if (table[2 * k] <= want) lo = k + 1; else hi = k; } return lo ? hdr + i64(table[2 * (lo - 1)]) : a;
}
// Windows' own parts by name: for the system's libraries the function before the address, as every call into the kernel is one of theirs; for others 4 KB.
std::string named(u64 a) {
    std::string s = where(a); if (s.rfind("0x", 0) != 0) return s; HMODULE m = nullptr; wchar_t w[300]; if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<const wchar_t*>(a), &m) || !m || !GetModuleFileNameW(m, w, 300)) return s;
    std::wstring p = w; p = p.substr(p.find_last_of(L'\\') + 1); const std::string name(p.begin(), p.end()); const auto* b = reinterpret_cast<const unsigned char*>(m); const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(b + reinterpret_cast<const IMAGE_DOS_HEADER*>(b)->e_lfanew); const auto& d = nt->OptionalHeader.DataDirectory[0]; const u64 at = a - u64(b);
    if (d.VirtualAddress && (name == "ntdll.dll" || name == "win32u.dll" || name == "KERNELBASE.dll" || name == "kernelbase.dll")) { const auto* e = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(b + d.VirtualAddress); const auto* names = reinterpret_cast<const DWORD*>(b + e->AddressOfNames); const auto* order = reinterpret_cast<const WORD*>(b + e->AddressOfNameOrdinals); const auto* place = reinterpret_cast<const DWORD*>(b + e->AddressOfFunctions); DWORD best = 0; const char* which = nullptr;
        for (DWORD i = 0; i < e->NumberOfNames; ++i) { const DWORD r = place[order[i]]; if (r <= at && r > best) { best = r; which = reinterpret_cast<const char*>(b + names[i]); } } if (which && at - best < 4096) return name.substr(0, name.find('.')) + "!" + which; }
    return name + "+" + hex(at & ~4095ull);
}
u64 look_at(DWORD id) { u64 rip = 0; if (HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id)) { if (SuspendThread(t) != DWORD(-1)) { alignas(16) CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL; if (GetThreadContext(t, &c)) rip = c.Rip; ResumeThread(t); } CloseHandle(t); } return rip; }
std::string call_name(i64 n) { switch (n) { case 202: return "waiting for another thread"; case 35: case 230: return "sleeping"; case 281: case 232: case 7: case 271: return "waiting for events"; case 20000: return "waiting for the drawing thread"; case 0: case 1: case 17: case 18: case 19: case 20: return "files"; case 44: case 45: case 46: case 47: return "network"; case 9: case 10: case 11: case 28: return "memory"; default: return "call " + std::to_string(n); } }
void report_look() {
    auto& w = g_look; const i64 now = qpc_ns(); FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); const i64 all = ft_ns(k) + ft_ns(u); const double took = double(now - w.at); struct T { double share; std::string name; }; std::vector<T> threads; std::vector<std::pair<DWORD, std::string>> ids; const DWORD mine = rx::engine_thread, worker = rx::drawing_thread;
    { Lock l(g_hostLock); for (auto* h : g_hosts) ids.push_back({h->id, h->id == mine ? "the engine's drawing" : h->name[0] ? h->name : "?"}); } if (worker) ids.push_back({worker, "drawing thread"});
    std::map<DWORD, i64> next; for (auto& x : ids) if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, x.first)) { if (GetThreadTimes(t, &a, &b, &k, &u)) { const i64 v = ft_ns(k) + ft_ns(u); next[x.first] = v; if (auto it = w.cpu.find(x.first); it != w.cpu.end() && took > 0) threads.push_back({double(v - it->second) / took, x.second}); } CloseHandle(t); }
    if (w.at && w.looks > 100) { static int told; if (told++ < 120) { char c[160]; snprintf(c, sizeof c, "busy: %.1f of %d cores; the engine's drawing thread runs %d%% of the time", double(all - w.all) / took, rx::core_count(), w.running * 100 / w.looks); std::string s = c; std::vector<std::pair<int, i64>> v; for (auto& x : w.calls) v.push_back({x.second, x.first}); std::sort(v.rbegin(), v.rend()); for (size_t i = 0; i < v.size() && i < 4; ++i) if (v[i].first * 100 / w.looks) s += ", " + call_name(v[i].second) + " " + std::to_string(v[i].first * 100 / w.looks) + "%";
        auto top = [&](std::map<u64, int>& m, int n, size_t most) { std::map<std::string, int> by; for (auto& x : m) by[named(x.first)] += x.second; std::vector<std::pair<int, std::string>> f; for (auto& x : by) f.push_back({x.second, x.first}); std::sort(f.rbegin(), f.rend()); std::string o; for (size_t i = 0; i < f.size() && i < most; ++i) o += " " + f[i].second + " " + std::to_string(f[i].first * 100 / (std::max)(1, n)) + "%"; return o; };
        s += "; there in:" + top(w.mine, w.running, 14); say(s); std::sort(threads.begin(), threads.end(), [](auto& x, auto& y) { return x.share > y.share; }); s = "busy threads:"; for (size_t i = 0; i < threads.size() && i < 14; ++i) if (threads[i].share > .01) { snprintf(c, sizeof c, " %s %.0f%%", threads[i].name.c_str(), threads[i].share * 100); s += c; } say(s + "; the others are in:" + top(w.theirs, w.others, 14)); if (w.drawn) { std::map<std::string, int> by; for (auto& x : w.drawer) { std::string n = named(x.first); by[n.rfind("ntdll!NtWait", 0) == 0 || n.rfind("ntdll!NtDelay", 0) == 0 ? "waiting" : n.substr(0, n.find_first_of("+!"))] += x.second; } std::vector<std::pair<int, std::string>> f; for (auto& x : by) f.push_back({x.second, x.first}); std::sort(f.rbegin(), f.rend()); std::string o = "the drawing thread by part:"; for (size_t i = 0; i < f.size() && i < 10; ++i) o += " " + f[i].second + " " + std::to_string(f[i].first * 100 / w.drawn) + "%"; say(o + "; in:" + top(w.drawer, w.drawn, 16)); } } }
    w.cpu.swap(next); w.at = now; w.all = all; w.looks = w.running = w.others = 0; w.calls.clear(); w.mine.clear(); w.theirs.clear(); w.drawer.clear(); w.drawn = 0;
}
i64 busiest() { // asked every two seconds or so, by one thread
    struct Past { i64 cpu = 0; int share[3] = {}; }; static std::map<DWORD, Past> past; static i64 at; std::map<DWORD, Past> next; std::vector<DWORD> ids; { AcquireSRWLockShared(&g_hostLock); for (auto* h : g_hosts) if (strstr(h->name, "RBX Worker")) ids.push_back(h->id); ReleaseSRWLockShared(&g_hostLock); } const i64 now = qpc_ns(), took = now - at; int most = 0;
    for (DWORD id : ids) if (HANDLE t = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, id)) { FILETIME a, b, k, u; if (GetThreadTimes(t, &a, &b, &k, &u)) { Past p; if (auto it = past.find(id); it != past.end()) p = it->second; const i64 v = ft_ns(k) + ft_ns(u); p.share[0] = p.share[1]; p.share[1] = p.share[2]; p.share[2] = p.cpu && at ? int((v - p.cpu) * 100 / (std::max)(took, i64(1))) : 0; p.cpu = v; most = (std::max)(most, (std::min)(p.share[0], (std::min)(p.share[1], p.share[2]))); next[id] = p; } CloseHandle(t); }
    past.swap(next); at = now;
#ifdef RX_STATS
    { char v[8] = ""; if (GetEnvironmentVariableA("RX_BUSYTEST", v, sizeof v)) return atoi(v); }
#endif
    return most;
}
#include "stall.h"
DWORD WINAPI watch_main(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); size_t turn = 0; unsigned done = rx::frame_blocks; g_look.at = 0;
#ifdef RX_STATS
    if (GetEnvironmentVariableA("RX_TIMELINE", nullptr, 0)) CreateThread(nullptr, 0, timeline_main, nullptr, 0, nullptr);
#endif
    for (;;) {
        Sleep(5); const DWORD mine = rx::engine_thread; if (!mine) continue; g_stood.look(); i64 call = -2; DWORD other = 0;
        { AcquireSRWLockShared(&g_hostLock); const size_t n = g_hosts.size(); for (auto* h : g_hosts) if (h->id == mine) call = h->call; for (size_t i = 0; i < n && !other; ++i) { auto* h = g_hosts[(turn + i) % n]; if (h->id != mine && h->call == -1) { other = h->id; turn = (turn + i + 1) % n; } } ReleaseSRWLockShared(&g_hostLock); }
        auto& w = g_look; if (call != -2) { ++w.looks; if (call == -1) { ++w.running; if (const u64 r = look_at(mine)) ++w.mine[function_start(r)]; } else ++w.calls[call]; } if (other) if (const u64 r = look_at(other)) { ++w.others; ++w.theirs[function_start(r)]; }
        if (const DWORD d = rx::drawing_thread) if (const u64 r = look_at(d)) { ++w.drawn; ++w.drawer[function_start(r)]; }
        if (const unsigned b = rx::frame_blocks; b != done) { done = b; report_look(); }
    }
}
