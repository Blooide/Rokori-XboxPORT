#include "blob.h"
#include <windows.h>
#include <atomic>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <vector>
namespace {
struct Lock { SRWLOCK& l; explicit Lock(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~Lock() { ReleaseSRWLockExclusive(&l); } };
struct Entry { long long at; unsigned size, sum; }; struct Head { unsigned magic, key, value, sum; }; const unsigned kMagic = 0x31425852; const long long kMost = 256ll << 20; // "RXB1"
SRWLOCK g_lock = SRWLOCK_INIT; std::unordered_map<std::string, Entry> g_index; std::unordered_map<std::string, std::string> g_waiting; std::deque<std::string> g_order; HANDLE g_file = INVALID_HANDLE_VALUE, g_work; long long g_end; std::atomic<int> g_found, g_missed, g_added;
unsigned sum_of(const void* p, size_t n, unsigned h = 2166136261u) { auto* b = static_cast<const unsigned char*>(p); for (; n >= 4; n -= 4, b += 4) { unsigned w; memcpy(&w, b, 4); h = (h ^ w) * 16777619u; h ^= h >> 15; } while (n--) h = (h ^ *b++) * 16777619u; return h; }
bool transfer(bool write, long long at, void* p, unsigned n) { OVERLAPPED o{}; o.Offset = DWORD(at); o.OffsetHigh = DWORD(at >> 32); DWORD done = 0; return (write ? WriteFile(g_file, p, n, &done, &o) : ReadFile(g_file, p, n, &done, &o)) && done == n; }
DWORD WINAPI writer(void*) { // writing never makes a drawing thread wait
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
    for (;;) { WaitForSingleObject(g_work, INFINITE); for (;;) { std::string k, v; { Lock l(g_lock); if (g_order.empty()) break; k = std::move(g_order.front()); g_order.pop_front(); auto i = g_waiting.find(k); if (i == g_waiting.end()) continue; v = i->second; }
            Head h{kMagic, unsigned(k.size()), unsigned(v.size()), sum_of(v.data(), v.size(), sum_of(k.data(), k.size()))}; std::string all(reinterpret_cast<char*>(&h), sizeof h); all += k; all += v; const long long at = g_end; bool ok = at + (long long)all.size() <= kMost && transfer(true, at, all.data(), unsigned(all.size())); Lock l(g_lock); if (ok) { g_index[k] = {at + (long long)sizeof h + (long long)k.size(), h.value, h.sum}; g_end = at + (long long)all.size(); } g_waiting.erase(k); } }
}
}
void rx::blob_open(const std::wstring& file, void (*log)(std::string const&)) {
    static bool done; if (done) return; done = true; g_file = CreateFile2(file.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ, OPEN_ALWAYS, nullptr); if (g_file == INVALID_HANDLE_VALUE) { log("shaders: no place to keep them, error " + std::to_string(GetLastError())); return; }
    LARGE_INTEGER n{}; GetFileSizeEx(g_file, &n); long long at = 0; Head h; std::string k; while (at + (long long)sizeof h <= n.QuadPart && transfer(false, at, &h, sizeof h) && h.magic == kMagic && h.key < 4096 && h.value < 64u << 20 && at + (long long)sizeof h + h.key + h.value <= n.QuadPart) { k.resize(h.key); if (!transfer(false, at + sizeof h, k.data(), h.key)) break; g_index[k] = {at + (long long)sizeof h + h.key, h.value, h.sum}; at += (long long)sizeof h + h.key + h.value; }
    g_end = at; if (at < n.QuadPart) { LARGE_INTEGER e; e.QuadPart = at; SetFilePointerEx(g_file, e, nullptr, FILE_BEGIN); SetEndOfFile(g_file); } log("shaders: " + std::to_string(g_index.size()) + " kept from earlier, " + std::to_string(at >> 10) + " KB");
    g_work = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); if (HANDLE t = CreateThread(nullptr, 0, writer, nullptr, 0, nullptr)) CloseHandle(t);
}
void rx::blob_set(const void* key, long long ks, const void* value, long long vs) {
    if (g_file == INVALID_HANDLE_VALUE || ks <= 0 || ks >= 4096 || vs <= 0 || vs >= 64 << 20) return; std::string k(static_cast<const char*>(key), size_t(ks)); { Lock l(g_lock); if (g_index.count(k) || g_waiting.count(k)) return; g_waiting.emplace(k, std::string(static_cast<const char*>(value), size_t(vs))); g_order.push_back(std::move(k)); } ++g_added; SetEvent(g_work);
}
long long rx::blob_get(const void* key, long long ks, void* value, long long vs) { // the size alone when the room given is too small; 0 when there is none, or what is there is damaged
    if (g_file == INVALID_HANDLE_VALUE || ks <= 0) return 0; std::string k(static_cast<const char*>(key), size_t(ks)); Entry e; { Lock l(g_lock); auto w = g_waiting.find(k); if (w != g_waiting.end()) { const long long n = (long long)w->second.size(); if (value && vs >= n) { memcpy(value, w->second.data(), size_t(n)); ++g_found; } return n; } auto i = g_index.find(k); if (i == g_index.end()) { ++g_missed; return 0; } e = i->second; }
    if (!value || vs < e.size) return e.size; if (!transfer(false, e.at, value, e.size) || sum_of(value, e.size, sum_of(k.data(), k.size())) != e.sum) { Lock l(g_lock); g_index.erase(k); ++g_missed; return 0; } ++g_found; return e.size;
}
void rx::blob_counts(int& f, int& m, int& a) { f = g_found; m = g_missed; a = g_added; }
