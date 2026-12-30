#include "cores.h"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <vector>
uint64_t rx::usable_cores;
namespace {
struct Result { double work = 0; uint64_t seen = 0; };
struct Job { HANDLE go; std::atomic<long long> done{0}, end{0}; std::atomic<uint64_t> seen{0}; };
DWORD WINAPI spin(void* p) {
    auto& j = *static_cast<Job*>(p); WaitForSingleObject(j.go, INFINITE); long long n = 0; uint64_t seen = 0; volatile unsigned x = 1; LARGE_INTEGER t;
    do { for (int i = 0; i < 2000; ++i) x = x * 1664525u + 1013904223u; ++n; seen |= 1ull << (GetCurrentProcessorNumber() & 63); QueryPerformanceCounter(&t); } while (t.QuadPart < j.end); j.done += n; j.seen |= seen; return 0;
}
Result measure(int threads, int ms) {
    Job j; j.go = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); std::vector<HANDLE> h; for (int i = 0; i < threads; ++i) if (HANDLE t = CreateThread(nullptr, 0, spin, &j, 0, nullptr)) h.push_back(t); Sleep(5);
    LARGE_INTEGER t, f; QueryPerformanceCounter(&t); QueryPerformanceFrequency(&f); j.end = t.QuadPart + f.QuadPart * ms / 1000; SetEvent(j.go); for (HANDLE x : h) { WaitForSingleObject(x, 5000); CloseHandle(x); } CloseHandle(j.go); return {double(j.done), j.seen};
}
Result better(Result a, const Result& b) { if (b.work > a.work) a.work = b.work; a.seen |= b.seen; return a; }
std::string list(uint64_t m) { std::string s; for (int i = 0; i < 64; ++i) if (m >> i & 1) s += (s.empty() ? "" : " ") + std::to_string(i); return s; }
std::string tenth(double v) { char b[24]; snprintf(b, sizeof b, "%.1f", v); return b; }
}
int rx::core_count() { if (usable_cores) return int(__popcnt64(usable_cores)); SYSTEM_INFO s; GetNativeSystemInfo(&s); return int(s.dwNumberOfProcessors); }
std::string rx::use_all_cores() {
    SYSTEM_INFO s; GetNativeSystemInfo(&s); const int all = int((std::min)(s.dwNumberOfProcessors, 64ul)); const double one = (std::max)(1.0, measure(1, 25).work); const Result a = better(measure(all, 40), measure(all, 40)); Result best = a; /* the better of two: something else may be busy */ const auto times = [&](const Result& r) { return r.work / one * 25 / 40; };
    std::string text = "Cores: " + std::to_string(all) + " threads do " + tenth(times(a)) + " times the work of one, on cores " + list(a.seen);
    ULONG n = 0; GetSystemCpuSetInformation(nullptr, 0, &n, GetCurrentProcess(), 0); std::vector<unsigned char> b(n); std::vector<ULONG> ids;
    if (n && GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(b.data()), n, &n, GetCurrentProcess(), 0)) for (ULONG at = 0; at < n;) { auto* c = reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(b.data() + at); if (!c->Size) break; ids.push_back(c->CpuSet.Id); at += c->Size; }
    if (ids.empty()) text += "; Windows lists none to ask for"; else if (!SetProcessDefaultCpuSets(GetCurrentProcess(), ids.data(), ULONG(ids.size()))) text += "; asking for all was refused, error " + std::to_string(GetLastError());
    else { const Result z = better(measure(all, 40), measure(all, 40)); text += "; after asking for all: " + tenth(times(z)) + " times, on " + list(z.seen); if (z.work > a.work * 1.08) { best = z; text += ": kept"; } else { SetProcessDefaultCpuSets(GetCurrentProcess(), nullptr, 0); text += ": no gain, taken back"; } }
    usable_cores = best.seen; return text;
}
