#include "kernel.h"
#include "keys.h"
#include "cores.h"
#include "audio.h"
#include "pad.h"
#include "page.h"
#include <immintrin.h>
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <mstcpip.h>
#include <bcrypt.h>
#include <memoryapi.h>
#include <psapi.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <set>
#include <vector>
#include "guest/rx.h"

using i64 = long long; using u64 = unsigned long long;
namespace {
enum { EPERM_ = 1, ENOENT_ = 2, EINTR_ = 4, EIO_ = 5, EBADF_ = 9, EAGAIN_ = 11, ENOMEM_ = 12, EACCES_ = 13, EFAULT_ = 14, EBUSY_ = 16, EEXIST_ = 17, EXDEV_ = 18, ENODEV_ = 19,
       ENOTDIR_ = 20, EISDIR_ = 21, EINVAL_ = 22, EMFILE_ = 24, ENOTTY_ = 25, ENOSPC_ = 28, ESPIPE_ = 29, EROFS_ = 30, EPIPE_ = 32, ERANGE_ = 34, ENAMETOOLONG_ = 36, ENOSYS_ = 38, ENOTEMPTY_ = 39, ETIMEDOUT_ = 110 };
struct Lock { SRWLOCK& l; explicit Lock(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~Lock() { ReleaseSRWLockExclusive(&l); } };
struct timespec64 { i64 s, ns; };

rx::Config g; uint64_t g_guard; DWORD g_tpSlot = TLS_OUT_OF_INDEXES, g_selfSlot = TLS_OUT_OF_INDEXES;
elf::Image* g_libc; void (SYSV* g_init)(void**, void*, u64);
void say(std::string const& s) { if (g.log) g.log(s); }
std::string hex(u64 v) { char b[24]; snprintf(b, sizeof b, "0x%llx", v); return b; }

struct Host { DWORD id = GetCurrentThreadId(); char name[16]{}; ULONG_PTR lo = 0, hi = 0; volatile i64 call = -1, on = 0; volatile int* ctid = nullptr; HANDLE timer = nullptr; u64 mask = 0; i64 altstack[3]{0, 2, 0}; int nice = 0; }; // one per Android thread
std::vector<Host*> g_hosts; SRWLOCK g_hostLock = SRWLOCK_INIT;
void enlist(Host* h) {
    GetCurrentThreadStackLimits(&h->lo, &h->hi);
    // Android code does not probe, and it is told it may use the whole stack. Windows commits only what was asked for, rounds the
    // reservation up and leaves a guard page between. Stepping past that page ends the process with no handler called, so commit it all.
    MEMORY_BASIC_INFORMATION m; ULONG old;
    for (u64 p = h->lo; p < h->hi && VirtualQuery(reinterpret_cast<void*>(p), &m, sizeof m); p = u64(m.BaseAddress) + m.RegionSize) {
        void* at = reinterpret_cast<void*>(p); const size_t n = size_t((std::min)(u64(m.BaseAddress) + m.RegionSize, u64(h->hi)) - p);
        const bool ok = m.State == MEM_RESERVE ? VirtualAllocFromApp(at, n, MEM_COMMIT, PAGE_READWRITE) != nullptr : !(m.Protect & PAGE_GUARD) || VirtualProtectFromApp(at, n, PAGE_READWRITE, &old);
        if (!ok) { say("stack: could not commit " + std::to_string(n) + " bytes, error " + std::to_string(GetLastError())); h->lo = p + n; }
    }
    rx::ForeignStack::set(h->lo, h->hi); { Lock l(g_hostLock); g_hosts.push_back(h); }
}
void delist(Host* h) { Lock l(g_hostLock); g_hosts.erase(std::remove(g_hosts.begin(), g_hosts.end(), h), g_hosts.end()); }
Host& self() { return *static_cast<Host*>(TlsGetValue(g_selfSlot)); }

int err(DWORD e = GetLastError()) {
    switch (e) {
        case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: case ERROR_BAD_PATHNAME: return -ENOENT_;
        case ERROR_ACCESS_DENIED: case ERROR_SHARING_VIOLATION: case ERROR_LOCK_VIOLATION: return -EACCES_;
        case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return -EEXIST_;
        case ERROR_NOT_ENOUGH_MEMORY: case ERROR_OUTOFMEMORY: case ERROR_COMMITMENT_LIMIT: return -ENOMEM_;
        case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return -ENOSPC_;
        case ERROR_DIR_NOT_EMPTY: return -ENOTEMPTY_; case ERROR_DIRECTORY: return -ENOTDIR_;
        case ERROR_INVALID_HANDLE: return -EBADF_; case ERROR_INVALID_PARAMETER: case ERROR_INVALID_ADDRESS: return -EINVAL_;
        case ERROR_FILENAME_EXCED_RANGE: return -ENAMETOOLONG_; case ERROR_NOT_SAME_DEVICE: return -EXDEV_; case ERROR_WRITE_PROTECT: return -EROFS_;
    }
    return -EIO_;
}

#include "memory.h"

// ---------------------------------------------------------------- time
i64 qpc_ns() { static const i64 f = [] { LARGE_INTEGER q; QueryPerformanceFrequency(&q); return q.QuadPart; }(); LARGE_INTEGER c; QueryPerformanceCounter(&c); return c.QuadPart / f * 1000000000 + c.QuadPart % f * 1000000000 / f; }
i64 ft_ns(FILETIME const& f) { return i64(u64(f.dwHighDateTime) << 32 | f.dwLowDateTime) * 100; }
constexpr i64 kUnix = 116444736000000000; // 1970 in Windows' 100 ns units since 1601
i64 ft_unix_ns(FILETIME const& f) { return (i64(u64(f.dwHighDateTime) << 32 | f.dwLowDateTime) - kUnix) * 100; }
i64 clock_ns(i64 id) {
    FILETIME a, b, k, u;
    switch (id) {
        case 0: case 5: GetSystemTimePreciseAsFileTime(&a); return ft_unix_ns(a);
        case 1: case 4: case 6: case 7: return qpc_ns();
        case 2: GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); return ft_ns(k) + ft_ns(u);
        case 3: GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u); return ft_ns(k) + ft_ns(u);
    }
    return -1;
}
void sleep_ns(i64 ns) {
    if (ns <= 0) { SwitchToThread(); return; }
    auto& h = self();
    if (!h.timer) h.timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS);
    if (!h.timer) h.timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution: else a millisecond late */, TIMER_ALL_ACCESS); if (!h.timer) h.timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    LARGE_INTEGER due; due.QuadPart = -((ns + 99) / 100);
    for (const i64 end = qpc_ns() + ns;;) {
        if (h.timer && SetWaitableTimerEx(h.timer, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(h.timer, INFINITE); else Sleep(DWORD((std::min)((ns + 999999) / 1000000, 0x7FFFFFFFll)));
        ns = end - qpc_ns(); if (ns <= 0) return; due.QuadPart = -((ns + 99) / 100); // a timer may be early too
    }
}
// Windows ends a timed wait at its next clock tick, up to 15 ms late: nearly a frame. Rokori paces its frames with such waits, so short ones get an
// alarm: one thread with a precise timer, which wakes the waiter when its time comes and again every half millisecond until it has gone.
struct Alarm { i64 due; volatile int* address; CONDITION_VARIABLE* condition; };
SRWLOCK g_alarmLock = SRWLOCK_INIT; std::multimap<i64, Alarm> g_alarms; HANDLE g_alarmSooner; i64 g_alarmSet;
DWORD WINAPI alarm_main(void*) {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL); HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS); if (!t) t = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS); HANDLE h[2] = {g_alarmSooner, t};
    for (;;) {
        i64 next = 0; { Lock l(g_alarmLock); const i64 now = qpc_ns(); bool past = false; for (auto& a : g_alarms) { if (a.first > now) { next = a.first; break; } past = true; if (a.second.address) WakeByAddressAll(const_cast<int*>(a.second.address)); else WakeAllConditionVariable(a.second.condition); } if (past && (!next || next > now + 500000)) next = now + 500000; g_alarmSet = next; }
        if (!next) { WaitForSingleObject(g_alarmSooner, INFINITE); continue; } LARGE_INTEGER due; due.QuadPart = -(std::max)(1ll, (next - qpc_ns()) / 100); SetWaitableTimerEx(t, &due, 0, nullptr, nullptr, nullptr, 0); WaitForMultipleObjects(2, h, FALSE, INFINITE);
    }
}
struct Timed { // in scope while a thread waits; does nothing for long waits, where a tick does not matter
    std::multimap<i64, Alarm>::iterator it; bool on = false;
    Timed(i64 due, volatile int* a, CONDITION_VARIABLE* c) { if (!due || due - qpc_ns() > 200000000) return; static HANDLE thread = [] { g_alarmSooner = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); return CreateThread(nullptr, 0, alarm_main, nullptr, 0, nullptr); }(); if (!thread) return; bool sooner; { Lock l(g_alarmLock); it = g_alarms.emplace(due, Alarm{due, a, c}); on = true; sooner = !g_alarmSet || due < g_alarmSet; if (sooner) g_alarmSet = due; } if (sooner) SetEvent(g_alarmSooner); }
    ~Timed() { if (on) { Lock l(g_alarmLock); g_alarms.erase(it); } }
};
DWORD to_ms(i64 ns) { return ns <= 0 ? 0 : DWORD((std::min)((ns + 999999) / 1000000, 0x7FFFFFFFll)); }

// ---------------------------------------------------------------- open files and events
enum Kind { File, Dir, Std, Null, Random, Text, Pipe, Event, Timer, Epoll, Socket, Links };
struct Obj;
struct Watch { std::weak_ptr<Obj> obj; uint32_t events; u64 data; u64 seen; };
// Who is waiting for what. Every waiting thread has a bell of its own, and whatever can become ready knows the threads and the epoll sets that wait for it.
// So a packet or a signal wakes the one thread it is for. (One bell for all, as it was, woke dozens for each packet, every one of which then looked through
// all of its connections with the lock held: packets came 5 to 30 ms late and threads needed 15 ms to signal each other.)
struct Waiter { CONDITION_VARIABLE bell = CONDITION_VARIABLE_INIT; };
struct Source { std::vector<Waiter*> waiting; std::vector<std::weak_ptr<Obj>> sets; };
struct Channel { Source src; std::vector<char> buf; size_t head = 0; int readers = 0, writers = 0; u64 gen = 1; size_t used() const { return buf.size() - head; } };
struct Obj {
    Kind kind; int flags = 0; SRWLOCK lock = SRWLOCK_INIT;
    HANDLE h = INVALID_HANDLE_VALUE; i64 pos = 0; std::wstring path; std::string text; bool journal = false; // files; the last: the engine's own log
    std::vector<WIN32_FIND_DATAW> list; bool listed = false;                                 // folders
    std::shared_ptr<Channel> ch; bool writer = false;                                        // pipes
    u64 count = 0, gen = 1; bool semaphore = false; i64 due = 0, every = 0; int clock = 1;    // eventfd, timerfd
    Source own; Source& src() { return ch ? ch->src : own; }
    std::vector<std::string> told;                                                           // netlink: answers not yet read
    std::map<int, Watch> watch;                                                              // epoll
    SOCKET s = INVALID_SOCKET; int family = 0, type = 0, netErr = 0; bool connecting = false, dead = false, voice = false, finished = false; // sockets; voice: see links.h
    bool mayRead = true, canWrite = false; HANDLE news = nullptr; // what is known without asking Windows: see socket_ready
    explicit Obj(Kind k, int f = 0) : kind(k), flags(f) {}
    ~Obj();
};
SRWLOCK g_ev = SRWLOCK_INIT; // guards pipes, events, timers, epoll sets, and who waits for them
void notify(Source& s, int depth = 0) { // with g_ev held
    for (auto* w : s.waiting) WakeConditionVariable(&w->bell); if (s.sets.empty() || depth > 4) return;
    for (size_t i = 0; i < s.sets.size();) { if (auto ep = s.sets[i].lock()) { notify(ep->own, depth + 1); ++i; } else { s.sets[i] = std::move(s.sets.back()); s.sets.pop_back(); } }
}
void forget_socket(Obj*);
Obj::~Obj() {
    if (s != INVALID_SOCKET) { forget_socket(this); closesocket(s); }
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    if (ch) { Lock l(g_ev); --(writer ? ch->writers : ch->readers); ++ch->gen; notify(ch->src); }
}
using Ref = std::shared_ptr<Obj>;
std::vector<Ref> g_fd; std::vector<bool> g_cloexec; SRWLOCK g_fdLock = SRWLOCK_INIT;
Ref get(i64 fd) { Lock l(g_fdLock); return fd >= 0 && u64(fd) < g_fd.size() ? g_fd[size_t(fd)] : nullptr; }
i64 put(Ref o, size_t from = 0) { Lock l(g_fdLock); size_t i = from; while (i < g_fd.size() && g_fd[i]) ++i; if (i >= 4096) return -EMFILE_; if (i >= g_fd.size()) g_fd.resize(i + 1); g_fd[i] = std::move(o); return i64(i); }
i64 k_close(i64 fd) { Ref o; { Lock l(g_fdLock); if (fd < 0 || u64(fd) >= g_fd.size() || !g_fd[size_t(fd)]) return -EBADF_; o.swap(g_fd[size_t(fd)]); } return 0; }

std::string g_cwd = "/"; SRWLOCK g_cwdLock = SRWLOCK_INIT;
std::string absolute(const char* p) { // Android path with ".", ".." and doubled slashes removed: it can never climb above "/"
    std::string in = p; if (in.empty() || in[0] != '/') { Lock l(g_cwdLock); in = g_cwd + "/" + in; }
    std::vector<std::string> part;
    for (size_t i = 0; i < in.size();) { size_t j = in.find('/', i); if (j == in.npos) j = in.size(); auto s = in.substr(i, j - i); if (s == "..") { if (!part.empty()) part.pop_back(); } else if (!s.empty() && s != ".") part.push_back(s); i = j + 1; }
    std::string o; for (auto& s : part) o += "/" + s; return o.empty() ? "/" : o;
}
std::wstring host_path(std::string const& a) {
    std::wstring w(size_t(MultiByteToWideChar(CP_UTF8, 0, a.data(), int(a.size()), nullptr, 0)), 0); MultiByteToWideChar(CP_UTF8, 0, a.data(), int(a.size()), w.data(), int(w.size()));
    for (auto& c : w) { if (c == L'/') c = L'\\'; else if (c < 32 || wcschr(L"\\:*?\"<>|", c)) c = wchar_t(0xF000 + c); } // characters Windows refuses in names
    return g.root + (w == L"\\" ? L"" : w);
}
std::string from_wide(const wchar_t* w) {
    std::wstring t = w; for (auto& c : t) if (c > 0xF000 && c < 0xF080) c = wchar_t(c - 0xF000);
    std::string s(size_t(WideCharToMultiByte(CP_UTF8, 0, t.data(), int(t.size()), nullptr, 0, nullptr, nullptr)), 0); WideCharToMultiByte(CP_UTF8, 0, t.data(), int(t.size()), s.data(), int(s.size()), nullptr, nullptr); return s;
}
bool virtual_text(std::string const& p, std::string& out) {
    // The allocator reads this to choose between reserving and committing. Windows never overcommits, which is Linux's mode 2.
    if (p == "/proc/sys/vm/overcommit_memory") { out = "2\n"; return true; }
    if (p == "/proc/self/statm" || p == "/proc/self/status") { // pages: size, resident, shared, text, 0, data, 0
        PROCESS_MEMORY_COUNTERS_EX c{}; K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&c), sizeof c); const u64 v = c.PrivateUsage, r = c.WorkingSetSize; char b[200]; size_t n; { Lock l(g_hostLock); n = g_hosts.size(); }
        if (p.back() == 'm') snprintf(b, sizeof b, "%llu %llu 0 0 0 %llu 0\n", v / kPage, r / kPage, v / kPage); else snprintf(b, sizeof b, "VmSize:\t%llu kB\nVmRSS:\t%llu kB\nThreads:\t%zu\n", v >> 10, r >> 10, n); out = b; return true; }
    if (p == "/proc/meminfo") { MEMORYSTATUSEX m{sizeof m}; GlobalMemoryStatusEx(&m); char b[160]; u64 t = g.memoryLimit ? g.memoryLimit : m.ullTotalPhys, f = (std::min)(t, u64(m.ullAvailPhys)); snprintf(b, sizeof b, "MemTotal: %llu kB\nMemFree: %llu kB\nMemAvailable: %llu kB\n", t >> 10, f >> 10, f >> 10); out = b; return true; }
    return false;
}
void once(std::string const& s) { static std::set<std::string> seen; static SRWLOCK m = SRWLOCK_INIT; { Lock l(m); if (!seen.insert(s).second) return; } say(s); }
i64 k_open(const char* name, int fl) {
    if (!name) return -EFAULT_;
    if (!*name) return -ENOENT_;
    const auto p = absolute(name); const int acc = fl & 3; auto o = std::make_shared<Obj>(File, fl);
    if (p == "/dev/null") o->kind = Null; else if (p == "/dev/urandom" || p == "/dev/random") o->kind = Random; else if (virtual_text(p, o->text)) o->kind = Text;
#ifdef RX_STATS
    { static const bool tell = GetEnvironmentVariableA("RX_TIMELINE", nullptr, 0) != 0; if (tell) say("open " + p); }
#endif
    if (o->kind != File) return put(o);
    if (const bool proc = p.rfind("/proc/", 0) == 0; proc || p.rfind("/sys/", 0) == 0) { if (proc) once("libc: no " + p + " on this host"); return -ENOENT_; } // asked for 80 times a second: no need to look on the disk each time
    o->path = host_path(p); DWORD at = GetFileAttributesW(o->path.c_str()); const bool isDir = at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY);
    if (isDir) { if (acc || (fl & 0100)) return -EISDIR_; o->kind = Dir; return put(o); }
    if (fl & 0200000) return at == INVALID_FILE_ATTRIBUTES ? -ENOENT_ : -ENOTDIR_;
    if (at == INVALID_FILE_ATTRIBUTES && !(fl & 0100)) return -ENOENT_;
    CREATEFILE2_EXTENDED_PARAMETERS x{sizeof x}; x.dwFileAttributes = FILE_ATTRIBUTE_NORMAL; x.dwFileFlags = 0x02000000;
    DWORD want = (acc != 1 ? GENERIC_READ : 0) | (acc != 0 ? GENERIC_WRITE : 0);
    DWORD how = fl & 0100 ? (fl & 0200 ? CREATE_NEW : OPEN_ALWAYS) : OPEN_EXISTING;
    o->h = CreateFile2(o->path.c_str(), want, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, how, &x);
    if (o->h == INVALID_HANDLE_VALUE) return err();
    if ((fl & 01000) && acc) { FILE_END_OF_FILE_INFO z{}; if (!SetFileInformationByHandle(o->h, FileEndOfFileInfo, &z, sizeof z)) return err(); }
    o->journal = acc && p.find("/appData/logs/") != p.npos; return put(o);
}
i64 raw_read(HANDLE h, void* p, u64 n, i64 off) { OVERLAPPED v{}; v.Offset = DWORD(off); v.OffsetHigh = DWORD(off >> 32); DWORD got = 0; if (!ReadFile(h, p, DWORD((std::min)(n, 0x40000000ull)), &got, &v)) { DWORD e = GetLastError(); return e == ERROR_HANDLE_EOF ? 0 : err(e); } return got; }
i64 raw_write(HANDLE h, const void* p, u64 n, i64 off) { OVERLAPPED v{}; v.Offset = DWORD(off); v.OffsetHigh = DWORD(off >> 32); DWORD got = 0; return WriteFile(h, p, DWORD((std::min)(n, 0x40000000ull)), &got, &v) ? i64(got) : err(); }
i64 file_size(HANDLE h) { FILE_STANDARD_INFO s; return GetFileInformationByHandleEx(h, FileStandardInfo, &s, sizeof s) ? s.EndOfFile.QuadPart : err(); }
i64 file_fill(int fd, u64 at, u64 n, i64 off) {
    auto o = get(fd); if (!o) return -EBADF_; if (o->kind != File) return -ENODEV_;
    for (u64 k = 0; k < n;) { i64 r = raw_read(o->h, P(at + k), n - k, off + i64(k)); if (r < 0) return r; if (!r) break; k += u64(r); } return 0;
}
// What is written there reaches the file. Linux also maps beyond the file's end, where touching it is an error; that is refused here at once.
i64 map_shared(int fd, u64 n, i64 off) {
    auto o = get(fd); if (!o) return -EBADF_; if (o->kind != File || off & 0xFFFF) return -ENODEV_; const i64 size = file_size(o->h); if (size <= off || up(u64(size - off)) < n) return -ENODEV_;
    HANDLE m = CreateFileMappingFromApp(o->h, nullptr, PAGE_READWRITE, 0, nullptr); if (!m) return err(); void* p = MapViewOfFileFromApp(m, FILE_MAP_READ | FILE_MAP_WRITE, ULONG64(off), size_t((std::min)(n, u64(size - off)))); const i64 e = p ? 0 : err(); CloseHandle(m); if (!p) return e; Lock l(g_memLock); g_views[u64(p)] = n; return i64(p);
}
i64 text_read(Obj& o, void* p, u64 n, i64 off) { if (u64(off) >= o.text.size()) return 0; n = (std::min)(n, o.text.size() - u64(off)); memcpy(p, o.text.data() + off, size_t(n)); return i64(n); }

// Readiness, with g_ev held. Bits are Linux's: 1 readable, 4 writable, 8 error, 16 hang-up.
i64 g_nextDue; // earliest timer seen during a scan, as a QPC time
void tick(Obj& o) {
    if (!o.due) return; const i64 now = clock_ns(o.clock);
    if (now >= o.due) { u64 k = 1; if (o.every) { k += u64((now - o.due) / o.every); o.due += i64(k) * o.every; } else o.due = 0; o.count += k; ++o.gen; }
    if (o.due) { i64 at = qpc_ns() + (o.due - now); if (!g_nextDue || at < g_nextDue) g_nextDue = at; }
}
uint32_t ready(Obj& o, u64* gen);
// Looking at a watched object makes this thread one of its owners for a moment. Should all others let go of it just then, it would be taken down here, which
// needs the lock that is held: the thread would wait for itself for ever. Such objects are kept until the lock is free again.
std::vector<Ref> g_later; std::atomic<bool> g_anyLater{false}; struct Sweep { ~Sweep() { if (!g_anyLater) return; std::vector<Ref> v; { Lock l(g_ev); v.swap(g_later); g_anyLater = false; } } };
uint32_t epoll_scan(Obj& ep, void* out, int max, int* n) { // packed {u32 events; u64 data}
    int k = 0; bool any = false;
    for (auto it = ep.watch.begin(); it != ep.watch.end();) {
        auto o = it->second.obj.lock(); if (!o) { it = ep.watch.erase(it); continue; } struct Keep { Ref& o; ~Keep() { if (o.use_count() == 1) { g_later.push_back(std::move(o)); g_anyLater = true; } } } keep{o};
        auto& w = it->second; ++it; u64 gn = 0; uint32_t r = ready(*o, &gn) & (w.events | 24);
        if (!r || ((w.events >> 31) && w.seen == gn)) continue;
        any = true; if (!out || k == max) break;
        memcpy(static_cast<char*>(out) + 12 * k, &r, 4); memcpy(static_cast<char*>(out) + 12 * k + 4, &w.data, 8); ++k; w.seen = gn;
        if (w.events & (1u << 30)) w.events = 0; // one-shot
    }
    if (n) *n = k; return any;
}
uint32_t socket_ready(Obj& o);
uint32_t ready(Obj& o, u64* gen) {
    if (gen) *gen = o.gen;
    switch (o.kind) {
        case Event: return (o.count ? 1 : 0) | (o.count < ~0ull - 1 ? 4 : 0);
        case Timer: tick(o); if (gen) *gen = o.gen; return o.count ? 1 : 0;
        case Pipe: if (gen) *gen = o.ch->gen; return o.writer ? (!o.ch->readers ? 12u : o.ch->used() < 65536 ? 4u : 0u) : (o.ch->used() ? 1u : 0u) | (o.ch->writers ? 0u : 16u);
        case Epoll: return epoll_scan(o, nullptr, 0, nullptr) ? 1 : 0;
        case Socket: return socket_ready(o);
        case Links: return o.told.empty() ? 4 : 5;
        default: return 5; // files are always ready
    }
}
// Repeats scan() until it returns non-zero or time runs out; it is repeated when one of the sources rings. ns < 0 waits for ever.
template <class F> i64 wait_ready(i64 ns, Source* const* src, size_t count, F scan) {
    const i64 end = ns < 0 ? 0 : qpc_ns() + ns; Sweep sweep; Lock l(g_ev); g_nextDue = 0; if (i64 r = scan()) return r; if (!ns) return 0;
    Waiter w; struct Listed { Waiter& w; Source* const* s; size_t n; Listed(Waiter& a, Source* const* b, size_t c) : w(a), s(b), n(c) { for (size_t i = 0; i < n; ++i) s[i]->waiting.push_back(&w); } ~Listed() { for (size_t i = 0; i < n; ++i) { auto& v = s[i]->waiting; for (size_t k = v.size(); k--;) if (v[k] == &w) { v[k] = v.back(); v.pop_back(); break; } } } } listed(w, src, count);
    for (;;) {
        const i64 now = qpc_ns(); if (ns >= 0 && now >= end) return 0; i64 until = ns >= 0 ? end : 0; if (g_nextDue && (!until || g_nextDue < until)) until = g_nextDue;
        { Timed alarm(until, nullptr, &w.bell); SleepConditionVariableSRW(&w.bell, &g_ev, until ? (std::max)(1ul, to_ms(until - now)) : INFINITE, 0); }
        g_nextDue = 0; if (i64 r = scan()) return r;
    }
}
template <class F> i64 wait_one(i64 ns, Source& s, F scan) { Source* p = &s; return wait_ready(ns, &p, 1, scan); }
i64 k_poll(void* fds, u64 n, i64 ns) {
    struct pf { int fd; short want, got; }; auto* p = static_cast<pf*>(fds); std::vector<Ref> o(static_cast<size_t>(n));
    for (u64 i = 0; i < n; ++i) o[size_t(i)] = get(p[i].fd);
    std::vector<Source*> s; s.reserve(size_t(n)); for (auto& x : o) if (x) s.push_back(&x->src());
    return wait_ready(ns, s.data(), s.size(), [&] { i64 k = 0; for (u64 i = 0; i < n; ++i) { p[i].got = p[i].fd < 0 ? 0 : !o[size_t(i)] ? 32 : short(ready(*o[size_t(i)], nullptr) & uint32_t(p[i].want | 24)); k += p[i].got != 0; } return k; });
}
i64 k_select(int n, u64* r, u64* w, u64* x, i64 ns) {
    if (n < 0 || n > 1024) return -EINVAL_;
    struct pf { int fd; short want, got; }; std::vector<pf> v; auto has = [](u64* s, int i) { return s && (s[i / 64] >> (i & 63) & 1); };
    for (int i = 0; i < n; ++i) if (int m = (has(r, i) ? 1 : 0) | (has(w, i) ? 4 : 0) | (has(x, i) ? 2 : 0)) { if (!get(i)) return -EBADF_; v.push_back({i, short(m), 0}); }
    k_poll(v.data(), v.size(), ns); i64 k = 0;
    for (u64* s : {r, w, x}) if (s) for (int i = 0; i < (n + 63) / 64; ++i) s[i] = 0;
    for (auto& p : v) { auto set = [&](u64* s, int m) { if (s && (p.got & m)) { s[p.fd / 64] |= 1ull << (p.fd & 63); ++k; } }; if (p.want & 1) set(r, 1 | 8 | 16); if (p.want & 4) set(w, 4 | 8); }
    return k;
}

i64 net_recv(Obj& o, void* p, u64 n, i64 flags, void* from, int* len);
// What the engine writes in its own log about voice chat and connections goes into our report too, as nothing else says why a conversation ended. Without
// anything that is the player's: addresses, long numbers and long words are left out.
std::string masked(std::string s) {
    if (const size_t b = s.find('['); b != s.npos && b < 80) s.erase(0, b); std::string o;
    for (size_t i = 0; i < s.size() && o.size() < 220;) { if (!s.compare(i, 4, "http") || !s.compare(i, 4, "wss:")) { o += "<address>"; while (i < s.size() && !strchr(" \"'<>)]}", s[i])) ++i; continue; }
        size_t j = i; bool digits = true; while (j < s.size() && (isalnum((unsigned char)s[j]) || s[j] == '_' || s[j] == '-' || s[j] == '.')) { digits &= isdigit((unsigned char)s[j]) || s[j] == '.'; ++j; } if (j == i) { o += s[i++]; continue; }
        const std::string w = s.substr(i, j - i); bool mixed = false; if (w.size() > 11) for (char c : w) mixed |= isdigit((unsigned char)c) != 0; o += (digits && w.size() > 5) || mixed ? "#" : w; i = j; } return o;
}
void journal(const char* p, u64 n) {
    static SRWLOCK m = SRWLOCK_INIT; static std::string rest, before; static int told; static i64 from; Lock l(m); if (told >= 600) return; rest.append(p, size_t((std::min)(n, u64(65536)))); size_t at = 0;
    for (size_t e; (e = rest.find('\n', at)) != rest.npos; at = e + 1) { const std::string s = rest.substr(at, e - at); const bool head = s.find('[') < 80; static const char* const key[] = {"Voice", "voice", "WebRTC", "WebRtc", "Webrtc", "IceConn", "PeerConn", "TurnApi", "Disconnect", "disconnect", "Lost connection", "Connection lost"};
        bool yes = false; for (auto* k : key) yes |= s.find(k) != s.npos; if (!yes || s.find("Flag") != s.npos) { if (head) before = s; continue; } // a line without a head belongs to an earlier one, which says what it is about
        const i64 now = qpc_ns(); static int burst; if (now - from > 10000000000) { from = now; burst = 0; } if (++burst > 25) continue; ++told; if (!head && !before.empty()) { say("engine: " + masked(before)); before.clear(); } say("engine: " + masked(s)); }
    rest.erase(0, at); if (rest.size() > 8192) rest.clear();
}
i64 net_send(Obj& o, const void* p, u64 n, i64 flags, const void* to, int len);
i64 obj_read(Obj& o, void* p, u64 n) {
    switch (o.kind) {
        case File: { Lock l(o.lock); i64 r = raw_read(o.h, p, n, o.pos); if (r > 0) o.pos += r; return r; }
        case Text: { Lock l(o.lock); i64 r = text_read(o, p, n, o.pos); o.pos += r; return r; }
        case Null: case Std: return 0;
        case Random: return BCryptGenRandom(nullptr, static_cast<PUCHAR>(p), ULONG(n), 2) ? -EIO_ : i64(n);
        case Dir: return -EISDIR_; case Epoll: return -EINVAL_; case Socket: return net_recv(o, p, n, 0, nullptr, nullptr);
        default: break;
    }
    if (o.kind == Pipe && o.writer) return -EBADF_;
    if (o.kind != Pipe && n < 8) return -EINVAL_;
    if (!n) return 0;
    i64 got = 0;
    if (!wait_one(o.flags & 04000 ? 0 : -1, o.src(), [&]() -> i64 {
            if (!(ready(o, nullptr) & 17)) return 0; // readable or hung up
            if (o.kind == Pipe) {
                auto& c = *o.ch; size_t k = (std::min)(size_t(n), c.used()); memcpy(p, c.buf.data() + c.head, k); c.head += k; got = i64(k);
                if (c.head == c.buf.size()) { c.buf.clear(); c.head = 0; } if (k) ++c.gen;
            } else { u64 v = o.semaphore ? 1 : o.count; o.count -= v; memcpy(p, &v, 8); got = 8; if (o.kind == Event) ++o.gen; }
            notify(o.src()); return 1;
        })) return -EAGAIN_;
    return got;
}
i64 obj_write(Obj& o, const void* p, u64 n) {
    switch (o.kind) {
        case File: { Lock l(o.lock); const bool app = o.flags & 02000; i64 r = raw_write(o.h, p, n, app ? -1 : o.pos); if (o.journal && r > 0) journal(static_cast<const char*>(p), n); if (r > 0) o.pos = app ? file_size(o.h) : o.pos + r; return r; }
        case Null: return i64(n); case Socket: return net_send(o, p, n, 0, nullptr, 0);
        case Std: { std::string s(static_cast<const char*>(p), size_t(n)); while (!s.empty() && s.back() == '\n') s.pop_back(); if (!s.empty()) say(s); return i64(n); }
        case Pipe: case Event: break;
        default: return -EBADF_;
    }
    if (o.kind == Pipe && !o.writer) return -EBADF_;
    if (o.kind == Event && n < 8) return -EINVAL_;
    i64 r = wait_one(o.flags & 04000 ? 0 : -1, o.src(), [&]() -> i64 {
        if (o.kind == Event) { u64 v; memcpy(&v, p, 8); if (v == ~0ull) return -EINVAL_; if (o.count > ~0ull - 1 - v) return 0; o.count += v; ++o.gen; notify(o.own); return 8; }
        auto& c = *o.ch; if (!c.readers) return -EPIPE_; size_t room = c.used() < 65536 ? 65536 - c.used() : 0; if (!room || (n <= 4096 && room < n)) return n ? 0 : 1;
        size_t k = (std::min)(room, size_t(n)); auto* s = static_cast<const char*>(p); c.buf.insert(c.buf.end(), s, s + k); ++c.gen; notify(c.src); return i64(k);
    });
    return r ? r : -EAGAIN_;
}
struct iov { void* p; u64 n; };
template <class F> i64 vectored(const iov* v, i64 n, F f) { i64 t = 0; for (i64 i = 0; i < n; ++i) if (v[i].n) { i64 r = f(v[i].p, v[i].n); if (r < 0) return t ? t : r; t += r; if (u64(r) < v[i].n) break; } return t; }

struct kstat { u64 dev, ino, nlink; uint32_t mode, uid, gid, pad; u64 rdev; i64 size, blksize, blocks; timespec64 a, m, c; i64 unused[3]; };
timespec64 unix_time(FILETIME const& f) { i64 n = ft_unix_ns(f); if (n < 0) n = 0; return {n / 1000000000, n % 1000000000}; }
i64 stat_handle(HANDLE h, kstat* s) {
    BY_HANDLE_FILE_INFORMATION b; if (!GetFileInformationByHandle(h, &b)) return err();
    const bool d = b.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY; *s = {};
    s->dev = b.dwVolumeSerialNumber; s->ino = u64(b.nFileIndexHigh) << 32 | b.nFileIndexLow; s->nlink = d ? 2 : b.nNumberOfLinks; s->mode = d ? 040700 : 0100600; s->uid = s->gid = 10000;
    s->size = i64(u64(b.nFileSizeHigh) << 32 | b.nFileSizeLow); s->blksize = 4096; s->blocks = (s->size + 511) / 512; s->a = unix_time(b.ftLastAccessTime); s->m = s->c = unix_time(b.ftLastWriteTime); return 0;
}
HANDLE open_meta(std::wstring const& w, DWORD access) { CREATEFILE2_EXTENDED_PARAMETERS x{sizeof x}; x.dwFileFlags = 0x02000000; return CreateFile2(w.c_str(), access, 7, OPEN_EXISTING, &x); }
i64 k_stat(const char* p, kstat* s) {
    if (!p || !s) return -EFAULT_; if (!*p) return -ENOENT_;
    const auto a = absolute(p); std::string t;
    if (a == "/dev/null" || a == "/dev/urandom" || a == "/dev/random") { *s = {}; s->mode = 020666; s->nlink = 1; return 0; }
    if (virtual_text(a, t)) { *s = {}; s->mode = 0100444; s->nlink = 1; return 0; }
    HANDLE h = open_meta(host_path(a), FILE_READ_ATTRIBUTES); if (h == INVALID_HANDLE_VALUE) return err();
    i64 r = stat_handle(h, s); CloseHandle(h); return r;
}
i64 k_fstat(i64 fd, kstat* s) {
    auto o = get(fd); if (!o) return -EBADF_;
    if (o->kind == File) return stat_handle(o->h, s);
    if (o->kind == Dir) { HANDLE h = open_meta(o->path, FILE_READ_ATTRIBUTES); if (h == INVALID_HANDLE_VALUE) return err(); i64 r = stat_handle(h, s); CloseHandle(h); return r; }
    *s = {}; s->nlink = 1; s->mode = o->kind == Socket || o->kind == Links ? 0140600 : o->kind == Pipe ? 010600 : o->kind == Text ? 0100444 : 020666; return 0;
}
i64 k_getdents(i64 fd, char* out, u64 room) {
    auto o = get(fd); if (!o) return -EBADF_; if (o->kind != Dir) return -ENOTDIR_;
    Lock l(o->lock);
    if (!o->listed) { WIN32_FIND_DATAW d; HANDLE h = FindFirstFileExW((o->path + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0); if (h != INVALID_HANDLE_VALUE) { do o->list.push_back(d); while (FindNextFileW(h, &d)); FindClose(h); } o->listed = true; }
    u64 used = 0;
    for (; size_t(o->pos) < o->list.size(); ++o->pos) {
        auto& d = o->list[size_t(o->pos)]; auto name = from_wide(d.cFileName); const u64 len = (19 + name.size() + 1 + 7) & ~7ull;
        if (used + len > room) return used ? i64(used) : -EINVAL_;
        char* e = out + used; memset(e, 0, size_t(len)); u64 ino = u64(o->pos) + 1; i64 next = o->pos + 1; unsigned short rl = (unsigned short)len;
        memcpy(e, &ino, 8); memcpy(e + 8, &next, 8); memcpy(e + 16, &rl, 2); e[18] = d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 4 : 8; memcpy(e + 19, name.c_str(), name.size() + 1); used += len;
    }
    return i64(used);
}
i64 k_unlink(const char* p, bool dir) {
    if (!p) return -EFAULT_; const auto w = host_path(absolute(p)); DWORD a = GetFileAttributesW(w.c_str()); if (a == INVALID_FILE_ATTRIBUTES) return -ENOENT_;
    if (dir) return !(a & FILE_ATTRIBUTE_DIRECTORY) ? -ENOTDIR_ : RemoveDirectoryW(w.c_str()) ? 0 : err();
    return a & FILE_ATTRIBUTE_DIRECTORY ? -EISDIR_ : DeleteFileW(w.c_str()) ? 0 : err();
}
i64 k_seek(i64 fd, i64 off, i64 wh) {
    auto o = get(fd); if (!o) return -EBADF_; if (o->kind > Text || o->kind == Std) return -ESPIPE_;
    Lock l(o->lock); i64 base = wh == 0 ? 0 : wh == 1 ? o->pos : wh == 2 ? (o->kind == File ? file_size(o->h) : i64(o->text.size())) : -1;
    if (wh < 0 || wh > 2 || base + off < 0) return -EINVAL_;
    if (o->kind == Dir && !(base + off)) { o->listed = false; o->list.clear(); }
    return o->pos = base + off;
}
i64 set_size(HANDLE h, i64 n) { FILE_END_OF_FILE_INFO z; z.EndOfFile.QuadPart = n; return SetFileInformationByHandle(h, FileEndOfFileInfo, &z, sizeof z) ? 0 : err(); }
i64 set_times(HANDLE h, const timespec64* t) {
    FILE_BASIC_INFO b{}; // zero means unchanged
    auto conv = [](const timespec64* v, LARGE_INTEGER& o) { if (v && v->ns == 0x3ffffffe) return; o.QuadPart = !v || v->ns == 0x3fffffff ? clock_ns(0) / 100 + kUnix : v->s * 10000000 + v->ns / 100 + kUnix; };
    conv(t, b.LastAccessTime); conv(t ? t + 1 : t, b.LastWriteTime); return SetFileInformationByHandle(h, FileBasicInfo, &b, sizeof b) ? 0 : err();
}
i64 k_fcntl(i64 fd, i64 cmd, i64 arg) {
    auto o = get(fd); if (!o) return -EBADF_;
    switch (cmd) {
        case 0: case 1030: return put(o, size_t(arg));
        case 1: return 1; case 2: return 0;                      // close-on-exec: there is never an exec
        case 3: return o->flags; case 4: o->flags = (o->flags & ~06000) | (int(arg) & 06000); return 0;
        case 5: *reinterpret_cast<short*>(arg) = 2; return 0;    // locks work between processes, and there is only this one
        case 6: case 7: return 0;
    }
    return -EINVAL_;
}

// ---------------------------------------------------------------- sockets
// Every Windows socket is non-blocking and has an event of its own. Service threads, one for every 60 sockets, note what changed and ring for whoever waits,
// so sockets, pipes, timers and events can be waited for together. Blocking is imitated by waiting.
int net_err(int e = WSAGetLastError()) {
    switch (e) {
        case 0: return 0; case WSAEWOULDBLOCK: return -11; case WSAEINPROGRESS: return -115; case WSAEALREADY: return -114; case WSAENOTSOCK: return -88; case WSAEDESTADDRREQ: return -89; case WSAEMSGSIZE: return -90; case WSAEPROTOTYPE: return -91; case WSAENOPROTOOPT: return -92;
        case WSAEPROTONOSUPPORT: return -93; case WSAEOPNOTSUPP: return -95; case WSAEAFNOSUPPORT: return -97; case WSAEADDRINUSE: return -98; case WSAEADDRNOTAVAIL: return -99; case WSAENETDOWN: return -100; case WSAENETUNREACH: return -101; case WSAENETRESET: return -102; case WSAECONNABORTED: return -103;
        case WSAECONNRESET: return -104; case WSAENOBUFS: return -105; case WSAEISCONN: return -106; case WSAENOTCONN: return -107; case WSAESHUTDOWN: return -EPIPE_; case WSAETIMEDOUT: return -110; case WSAECONNREFUSED: return -111; case WSAEHOSTDOWN: return -112; case WSAEHOSTUNREACH: return -113; case WSAEACCES: return -EACCES_; case WSAEFAULT: return -EFAULT_; case WSAEINVAL: return -EINVAL_; case WSAEMFILE: return -EMFILE_;
    }
    return -EIO_;
}
struct Desk { HANDLE changed = nullptr; std::vector<Obj*> socks; std::vector<HANDLE> gone; }; std::vector<Desk*> g_desks; // guarded by g_ev
void forget_socket(Obj* o) { Lock l(g_ev); WSAEventSelect(o->s, nullptr, 0); for (auto* d : g_desks) if (auto it = std::find(d->socks.begin(), d->socks.end(), o); it != d->socks.end()) { d->socks.erase(it); d->gone.push_back(o->news); SetEvent(d->changed); return; } if (o->news) CloseHandle(o->news); } // the service thread may be waiting for that event: it closes it itself
DWORD WINAPI net_thread(void* p) {
    auto& d = *static_cast<Desk*>(p); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST); std::vector<HANDLE> h; // a packet should not wait for a busy processor
    for (;;) {
        { Lock l(g_ev); h.assign(1, d.changed); for (auto* o : d.socks) h.push_back(o->news); for (HANDLE x : d.gone) CloseHandle(x); d.gone.clear(); }
        for (;;) {
            DWORD i = WaitForMultipleObjects(DWORD(h.size()), h.data(), FALSE, INFINITE); if (i - WAIT_OBJECT_0 >= h.size()) { Sleep(1); break; } bool again = i == 0;
            while (i && i < h.size()) { // then the ones behind it, so that a busy socket does not hide the others
                { Lock l(g_ev); Obj* o = nullptr; for (auto* x : d.socks) if (x->news == h[i]) { o = x; break; } WSANETWORKEVENTS n{};
                    if (o && !WSAEnumNetworkEvents(o->s, nullptr, &n) && n.lNetworkEvents) { ++o->gen; if (n.lNetworkEvents & (FD_READ | FD_ACCEPT | FD_CLOSE | FD_CONNECT)) o->mayRead = true; if (n.lNetworkEvents & FD_WRITE) o->canWrite = true; if (n.lNetworkEvents & FD_CONNECT) { o->connecting = false; if (n.iErrorCode[FD_CONNECT_BIT]) { o->netErr = -net_err(n.iErrorCode[FD_CONNECT_BIT]); o->dead = true; } } if (n.lNetworkEvents & FD_CLOSE) o->dead = true; notify(o->own); } }
                const DWORD left = DWORD(h.size()) - i - 1; if (!left) break; const DWORD k = WaitForMultipleObjects(left, h.data() + i + 1, FALSE, 0); if (k >= left) break; i += k + 1;
            }
            if (again) break;
        }
    }
}
Ref net_adopt(SOCKET s, int family, int type, i64 flags) {
    static bool started = [] { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); return true; }(); (void)started;
    if (s == INVALID_SOCKET) { s = WSASocketW(family, type, 0, nullptr, 0, WSA_FLAG_OVERLAPPED); if (s == INVALID_SOCKET) return nullptr; }
    if (type == SOCK_DGRAM) { BOOL off = FALSE; DWORD n = 0; for (DWORD what : {0x9800000Cul /* SIO_UDP_CONNRESET */, 0x9800000Ful /* SIO_UDP_NETRESET */}) WSAIoctl(s, what, &off, sizeof off, nullptr, 0, &n, nullptr, nullptr); } // Linux does not fail a receive because an earlier send bounced
    if (type == SOCK_DGRAM) { int room = 1 << 20; setsockopt(s, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&room), sizeof room); } // Windows keeps 64 KB, a third of what Android does; what does not fit is lost
    auto o = std::make_shared<Obj>(Socket, int(flags & 04000) | 2); o->s = s; o->family = family; o->type = type; o->news = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); Lock l(g_ev);
    WSAEventSelect(s, o->news, FD_READ | FD_WRITE | FD_ACCEPT | FD_CONNECT | FD_CLOSE); Desk* d = nullptr; for (auto* x : g_desks) if (x->socks.size() < 60) { d = x; break; }
    if (!d) { d = new Desk; d->changed = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); g_desks.push_back(d); CloseHandle(CreateThread(nullptr, 0, net_thread, d, 0, nullptr)); } d->socks.push_back(o.get()); SetEvent(d->changed); return o;
}
// Windows is asked only when there may be something new: it has reported arrivals since the last look (mayRead), or sending was refused (canWrite).
uint32_t socket_ready(Obj& o) {
    if (o.connecting) return 0; if (o.netErr) return 1 | 4 | 8 | 16; if (!o.mayRead && o.canWrite) return 4;
    WSAPOLLFD p{o.s, POLLRDNORM | POLLWRNORM, 0}; if (WSAPoll(&p, 1, 0) <= 0) { o.mayRead = o.canWrite = false; return 0; } o.mayRead = p.revents & (POLLRDNORM | POLLERR | POLLHUP | POLLNVAL); o.canWrite = p.revents & POLLWRNORM;
    return (p.revents & POLLRDNORM ? 1 : 0) | (p.revents & POLLWRNORM ? 4 : 0) | (p.revents & POLLERR ? 25 : 0) | (p.revents & POLLHUP ? (o.finished ? 17 : 1) : 0); // the other side has only finished sending: there is an end to read, but the connection is gone for Linux only once we have finished as well
}
int to_host(const void* a, int n, sockaddr_storage& out) { if (!a || n < 2 || n > int(sizeof out)) return 0; memcpy(&out, a, size_t(n)); if (out.ss_family == 10) out.ss_family = AF_INET6; return n; }
void to_guest(sockaddr_storage& a, int n, void* out, int* len) { if (!out || !len) return; if (a.ss_family == AF_INET6) a.ss_family = 10; memcpy(out, &a, size_t((std::min)(n, *len))); *len = n; }
bool wait_for(Obj& o, uint32_t bits, i64 ns = -1) { return wait_one(ns, o.own, [&]() -> i64 { return socket_ready(o) & (bits | 24); }) != 0; }
#include "links.h"
i64 net_recv(Obj& o, void* p, u64 n, i64 flags, void* from, int* len) {
    const bool wait = !((o.flags & 04000) || (flags & 0x40)); const int f = (flags & 1 ? MSG_OOB : 0) | (flags & 2 ? MSG_PEEK : 0); i64 done = 0;
    for (;;) {
        if (o.netErr) { int e = o.netErr; o.netErr = 0; return -e; }
        sockaddr_storage a; int al = sizeof a; int r = recvfrom(o.s, static_cast<char*>(p) + done, int((std::min)(n - u64(done), 0x40000000ull)), f, from ? reinterpret_cast<sockaddr*>(&a) : nullptr, from ? &al : nullptr);
        if (r >= 0) { if (o.type == SOCK_DGRAM && !(flags & 2)) voice_packet(o.voice, static_cast<const unsigned char*>(p), u64(r), false); if (from) to_guest(a, al, from, len); done += r; if (!r || !(flags & 0x100) || u64(done) == n || o.type != SOCK_STREAM) return done; continue; }
        int e = WSAGetLastError(); if (e == WSAEMSGSIZE) { if (from) to_guest(a, al, from, len); return i64(n); } if (o.type == SOCK_DGRAM && (e == WSAECONNRESET || e == WSAENETRESET)) continue; /* the same, should Windows say it all the same: each is told once */ if (e != WSAEWOULDBLOCK) return done ? done : net_err(e); if (!wait) return done ? done : -11; wait_for(o, 1);
    }
}
i64 net_send(Obj& o, const void* p, u64 n, i64 flags, const void* to, int len) {
    const bool wait = !((o.flags & 04000) || (flags & 0x40)); sockaddr_storage a; int al = to_host(to, len, a); i64 done = 0;
    for (;;) {
        if (o.netErr) { int e = o.netErr; o.netErr = 0; return -e; }
        int r = al ? sendto(o.s, static_cast<const char*>(p) + done, int((std::min)(n - u64(done), 0x40000000ull)), 0, reinterpret_cast<sockaddr*>(&a), al) : send(o.s, static_cast<const char*>(p) + done, int((std::min)(n - u64(done), 0x40000000ull)), flags & 1 ? MSG_OOB : 0);
        if (r >= 0) { if (o.type == SOCK_DGRAM) voice_packet(o.voice, static_cast<const unsigned char*>(p), n, true); done += r; if (!wait || u64(done) >= n || o.type != SOCK_STREAM) return done; continue; }
        int e = WSAGetLastError(); if (e != WSAEWOULDBLOCK) return done ? done : net_err(e); { Lock l(g_ev); o.canWrite = false; } if (!wait) return done ? done : -11; wait_for(o, 4);
    }
}
struct msg { void* name; uint32_t namelen, pad0; iov* v; u64 n; void* ctl; u64 ctllen; int flags, pad1; }; struct mmsg { msg h; unsigned len, pad; };
i64 net_msg(Obj& o, msg* m, i64 flags, bool sending) {
    if (m->n == 1) { int l = int(m->namelen); i64 r = sending ? net_send(o, m->v[0].p, m->v[0].n, flags, m->name, l) : net_recv(o, m->v[0].p, m->v[0].n, flags, m->name, m->name ? &l : nullptr); if (!sending) { m->namelen = uint32_t(l); m->ctllen = 0; m->flags = 0; } return r; }
    u64 t = 0; for (u64 i = 0; i < m->n; ++i) t += m->v[i].n; std::vector<char> b(static_cast<size_t>(t)); u64 at = 0; int l = int(m->namelen);
    if (sending) { for (u64 i = 0; i < m->n; ++i) { memcpy(b.data() + at, m->v[i].p, size_t(m->v[i].n)); at += m->v[i].n; } return net_send(o, b.data(), t, flags, m->name, l); }
    i64 r = net_recv(o, b.data(), t, flags, m->name, m->name ? &l : nullptr); m->namelen = uint32_t(l); m->ctllen = 0; m->flags = 0; for (u64 i = 0; i < m->n && r > 0 && at < u64(r); ++i) { u64 k = (std::min)(m->v[i].n, u64(r) - at); memcpy(m->v[i].p, b.data() + at, size_t(k)); at += k; } return r;
}
bool opt_name(i64 level, i64 name, int& l, int& n) {
    struct O { short l, n; int wl, wn; }; static const O t[] = {{1, 2, SOL_SOCKET, SO_REUSEADDR}, {1, 3, SOL_SOCKET, SO_TYPE}, {1, 6, SOL_SOCKET, SO_BROADCAST}, {1, 7, SOL_SOCKET, SO_SNDBUF}, {1, 8, SOL_SOCKET, SO_RCVBUF}, {1, 9, SOL_SOCKET, SO_KEEPALIVE},
        {6, 1, IPPROTO_TCP, TCP_NODELAY}, {6, 4, IPPROTO_TCP, 3}, {6, 5, IPPROTO_TCP, 17}, {6, 6, IPPROTO_TCP, 16}, {0, 1, IPPROTO_IP, IP_TOS}, {0, 2, IPPROTO_IP, IP_TTL}, {0, 10, IPPROTO_IP, 71}, {41, 26, IPPROTO_IPV6, IPV6_V6ONLY}, {41, 16, IPPROTO_IPV6, IPV6_UNICAST_HOPS}, {41, 23, IPPROTO_IPV6, 71}};
    for (auto& o : t) if (o.l == level && o.n == name) { l = o.wl; n = o.wn; return true; } return false;
}
i64 net_call(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    if (n == 41) { if (a == 16 && c == 0 && hide_links()) return -97; if ((a == 16 && c == 0) || (a == 1 && (b & 15) == 2)) { auto o = std::make_shared<Obj>(Links, int(b) & 04000); o->family = int(a); return put(o); }
        if (a != 2 && a != 10) { once("network: a socket of family " + std::to_string(a) + ", type " + std::to_string(b & 15) + ", was asked for; there is none"); return -97; } const int t = int(b & 15); if (t != 1 && t != 2) return -94; auto o = net_adopt(INVALID_SOCKET, a == 2 ? AF_INET : AF_INET6, t, b); return o ? put(o) : net_err(); }
    if (n == 53) { // a connected pair, over loopback
        auto l = net_adopt(INVALID_SOCKET, AF_INET, SOCK_STREAM, 0); if (!l) return net_err(); sockaddr_in in{}; in.sin_family = AF_INET; in.sin_addr.s_addr = htonl(INADDR_LOOPBACK); int al = sizeof in; if (bind(l->s, reinterpret_cast<sockaddr*>(&in), al) || listen(l->s, 1) || getsockname(l->s, reinterpret_cast<sockaddr*>(&in), &al)) return net_err();
        auto x = net_adopt(INVALID_SOCKET, AF_INET, SOCK_STREAM, b); if (!x) return net_err(); { Lock k(g_ev); x->connecting = true; } if (connect(x->s, reinterpret_cast<sockaddr*>(&in), al) && WSAGetLastError() != WSAEWOULDBLOCK) return net_err(); if (!wait_for(*l, 1, 5000000000)) return -110;
        SOCKET s = accept(l->s, nullptr, nullptr); if (s == INVALID_SOCKET) return net_err(); auto y = net_adopt(s, AF_INET, SOCK_STREAM, b); wait_for(*x, 4, 5000000000); auto* out = reinterpret_cast<int*>(d); out[0] = int(put(x)); out[1] = int(put(y)); return 0;
    }
    auto o = get(a); if (!o) return -EBADF_; if (o->kind == Links) { // netlink; or a socket to other programs, which there are none of: only good for asking about connections
        if (o->family != 16) return n == 42 || n == 44 || n == 46 ? -111 : n == 54 || n == 49 ? 0 : -95;
        switch (n) { case 44: say_links(*o, P(u64(b)), u64(c)); return c; case 46: { auto* m = reinterpret_cast<msg*>(b); if (m->n != 1) return -EINVAL_; say_links(*o, m->v[0].p, m->v[0].n); return i64(m->v[0].n); }
            case 45: { const i64 r = hear_links(*o, static_cast<char*>(P(u64(b))), u64(c)); if (r > 0 && e && f) { memset(P(u64(e)), 0, 12); *reinterpret_cast<short*>(e) = 16; *reinterpret_cast<int*>(f) = 12; } return r; }
            case 47: { auto* m = reinterpret_cast<msg*>(b); if (m->n < 1) return -EINVAL_; const i64 r = hear_links(*o, static_cast<char*>(m->v[0].p), m->v[0].n); if (r > 0) { m->ctllen = 0; m->flags = 0; if (m->name && m->namelen >= 12) { memset(m->name, 0, 12); *static_cast<short*>(m->name) = 16; m->namelen = 12; } } return r; }
            case 51: { memset(P(u64(b)), 0, 12); *reinterpret_cast<short*>(b) = 16; *reinterpret_cast<int*>(c) = 12; return 0; } case 42: case 48: case 49: case 54: return 0; default: return -95; } }
    if (o->kind != Socket) return -88; sockaddr_storage h; int hl = sizeof h;
    switch (n) {
        case 42: {
            hl = to_host(P(u64(b)), int(c), h); if (!hl) return -EINVAL_; if (reinterpret_cast<const short*>(b)[0] == 0) return 0; // unspecified: dissolve a UDP association
            if (o->type == SOCK_STREAM) { Lock l(g_ev); o->connecting = true; } if (!connect(o->s, reinterpret_cast<sockaddr*>(&h), hl)) { Lock l(g_ev); o->connecting = false; o->mayRead = true; return 0; }
            int er = WSAGetLastError(); if (er != WSAEWOULDBLOCK) { Lock l(g_ev); o->connecting = false; return net_err(er); } if (o->flags & 04000) return -115; wait_for(*o, 4); int q = o->netErr; o->netErr = 0; return -q;
        }
        case 43: case 288: for (;;) { SOCKET s = accept(o->s, reinterpret_cast<sockaddr*>(&h), &hl); if (s != INVALID_SOCKET) { auto x = net_adopt(s, o->family, o->type, n == 288 ? d : 0); to_guest(h, hl, P(u64(b)), reinterpret_cast<int*>(c)); return put(x); } int er = WSAGetLastError(); if (er != WSAEWOULDBLOCK || (o->flags & 04000)) return net_err(er); wait_for(*o, 1); }
        case 44: return net_send(*o, P(u64(b)), u64(c), d, P(u64(e)), int(f)); case 45: return net_recv(*o, P(u64(b)), u64(c), d, P(u64(e)), reinterpret_cast<int*>(f));
        case 46: return net_msg(*o, reinterpret_cast<msg*>(b), c, true); case 47: return net_msg(*o, reinterpret_cast<msg*>(b), c, false);
        case 307: case 299: { auto* m = reinterpret_cast<mmsg*>(b); i64 k = 0; for (; k < c; ++k) { i64 r = net_msg(*o, &m[k].h, k ? d | 0x40 : d & ~0x10000ll, n == 307); if (r < 0) return k ? k : r; m[k].len = unsigned(r); } return k; }
        case 48: if (shutdown(o->s, int(b))) return net_err(); if (b >= 1) o->finished = true; return 0; case 49: hl = to_host(P(u64(b)), int(c), h); return hl && !bind(o->s, reinterpret_cast<sockaddr*>(&h), hl) ? 0 : hl ? net_err() : -EINVAL_; case 50: { const int e = listen(o->s, int(b)) ? net_err() : 0; Lock l(g_ev); o->mayRead = true; return e; }
        case 51: case 52: { int r = n == 51 ? getsockname(o->s, reinterpret_cast<sockaddr*>(&h), &hl) : getpeername(o->s, reinterpret_cast<sockaddr*>(&h), &hl); if (r) { int er = WSAGetLastError(); if (n == 51 && er == WSAEINVAL) { h = {}; h.ss_family = ADDRESS_FAMILY(o->family); hl = o->family == AF_INET ? 16 : 28; } else return net_err(er); } to_guest(h, hl, P(u64(b)), reinterpret_cast<int*>(c)); return 0; }
        case 54: {
            if (b == 1 && c == 13) { auto* l = reinterpret_cast<int*>(d); LINGER w{u_short(l[0]), u_short(l[1])}; return setsockopt(o->s, SOL_SOCKET, SO_LINGER, reinterpret_cast<char*>(&w), sizeof w) ? net_err() : 0; }
            if (b == 1 && (c == 15 || c == 12 || c == 20 || c == 21)) return c == 12 ? 0 : -92; int l, m; if (!opt_name(b, c, l, m)) return -92; if (m == SO_RCVBUF && l == SOL_SOCKET && o->type == SOCK_DGRAM && *reinterpret_cast<int*>(d) < 1 << 20) return 0; return setsockopt(o->s, l, m, reinterpret_cast<char*>(d), int(e)) ? net_err() : 0;
        }
        case 55: {
            auto* v = reinterpret_cast<int*>(d); auto* vl = reinterpret_cast<int*>(e); if (b == 1 && c == 4) { Lock l(g_ev); *v = o->netErr; o->netErr = 0; *vl = 4; if (!*v) { int s = 0, sl = 4; getsockopt(o->s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&s), &sl); *v = -net_err(s); if (!s) *v = 0; } return 0; }
            int l, m; if (!opt_name(b, c, l, m)) return -92; return getsockopt(o->s, l, m, reinterpret_cast<char*>(d), vl) ? net_err() : 0;
        }
    }
    return -ENOSYS_;
}
i64 net_resolve(const char* host, i64 family, unsigned char* out, i64 max) { // out: rows of {family, 0, 16 address bytes}
    if (g.namesAreLocal) { if (family == 10) return -1; const unsigned char row[18] = {2, 0, 127, 0, 0, 1}; memcpy(out, row, 18); return 1; }
    WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); wchar_t w[260]; if (!MultiByteToWideChar(CP_UTF8, 0, host, -1, w, 260)) return -1; ADDRINFOW in{}, *r = nullptr; in.ai_family = family == 2 ? AF_INET : family == 10 ? AF_INET6 : AF_UNSPEC; in.ai_socktype = SOCK_STREAM;
    if (int e = GetAddrInfoW(w, nullptr, &in, &r)) { once(std::string("network: cannot find ") + host + ", error " + std::to_string(e)); return -1; } i64 n = 0;
    for (auto* p = r; p && n < max; p = p->ai_next) { auto* q = out + 18 * n; memset(q, 0, 18); if (p->ai_family == AF_INET) { q[0] = 2; memcpy(q + 2, &reinterpret_cast<sockaddr_in*>(p->ai_addr)->sin_addr, 4); ++n; } else if (p->ai_family == AF_INET6) { q[0] = 10; memcpy(q + 2, &reinterpret_cast<sockaddr_in6*>(p->ai_addr)->sin6_addr, 16); ++n; } } FreeAddrInfoW(r); return n;
}

// ---------------------------------------------------------------- threads
i64 k_futex(volatile int* a, i64 op, int val, i64 t, volatile int* b) {
    const i64 cmd = op & 0x7F;
    if (cmd == 0 || cmd == 9) {
        i64 end = 0;
        if (auto* ts = reinterpret_cast<const timespec64*>(t)) { i64 ns = ts->s * 1000000000 + ts->ns; if (cmd == 9) ns -= clock_ns(op & 256 ? 0 : 1); if (ns <= 0) return *a == val ? -ETIMEDOUT_ : -EAGAIN_; end = qpc_ns() + ns; }
        if (*a != val) return -EAGAIN_;
        if (!end) return WaitOnAddress(a, &val, 4, INFINITE) ? 0 : -EINVAL_;
        // Windows' own timeout can come early, up to a clock tick, depending on the moment. So it only ends one turn of the loop; the clock decides.
        for (Timed alarm(end, a, nullptr);;) { const BOOL woken = WaitOnAddress(a, &val, 4, to_ms((std::max)(1ll, end - qpc_ns()))); const DWORD e = woken ? 0 : GetLastError(); if (*a != val) return 0; if (qpc_ns() >= end) return -ETIMEDOUT_; if (woken) return 0; if (e != ERROR_TIMEOUT) return -EINVAL_; }
    }
    if (cmd == 1 || cmd == 10) { if (val == 1) WakeByAddressSingle(const_cast<int*>(a)); else WakeByAddressAll(const_cast<int*>(a)); return 0; }
    if (cmd == 3 || cmd == 4) { WakeByAddressAll(const_cast<int*>(a)); return 0; } // requeue: wake everyone, they queue again themselves
    return -ENOSYS_;
}
[[noreturn]] void thread_exit(DWORD code) {
    auto* h = &self(); volatile int* c = h->ctid; if (h->timer) CloseHandle(h->timer);
    TlsSetValue(g_selfSlot, nullptr); delist(h); delete h;
    if (c) { *c = 0; WakeByAddressAll(const_cast<int*>(c)); }
    ExitThread(code);
}
struct Start { i64 (SYSV* fn)(i64, i64); i64 a, b, tp; volatile int *ctid, *ptid; };
DWORD WINAPI thread_main(void* p) {
    Start s = *static_cast<Start*>(p); delete static_cast<Start*>(p);
    auto* h = new Host; h->ctid = s.ctid; enlist(h); TlsSetValue(g_selfSlot, h); TlsSetValue(g_tpSlot, P(u64(s.tp)));
    if (s.ptid) *s.ptid = int(GetCurrentThreadId());
    elf::ThreadBlock block(g_guard, g.reg);
    s.fn(s.a, s.b); thread_exit(0);
}
i64 k_thread(const i64* r) {
    auto* s = new Start{reinterpret_cast<i64(SYSV*)(i64, i64)>(r[0]), r[1], r[2], r[3], reinterpret_cast<volatile int*>(r[4]), reinterpret_cast<volatile int*>(r[6])};
    DWORD id = 0; // Android code does not probe large frames, so the whole stack is committed; Windows' own calls need a little more
    HANDLE h = CreateThread(nullptr, size_t((std::max)(r[5], 65536ll) + 65536), thread_main, s, 0, &id); if (!h) { say("thread: could not start, error " + std::to_string(GetLastError())); delete s; return -EAGAIN_; }
    if (rx::progress >= 0 && rx::progress < 100000) say("thread " + std::to_string(id) + " started by start-up routine " + std::to_string(rx::progress) + ", stack " + std::to_string(r[5]));
    CloseHandle(h); return id;
}
[[noreturn]] void process_exit(int code, const char* why) { say(std::string("Android process ended: ") + why + " " + std::to_string(code)); TerminateProcess(GetCurrentProcess(), UINT(code)); for (;;) Sleep(INFINITE); }

// ---------------------------------------------------------------- libraries
struct Lib { elf::Image const* image; std::string name; }; std::vector<Lib> g_libs; SRWLOCK g_libLock = SRWLOCK_INIT;
i64 k_dladdr(u64 a, void** out) { // {file name, base, symbol name, symbol address}
    Lock l(g_libLock); for (auto& m : g_libs) if (a - u64(m.image->base()) < m.image->span()) { out[0] = const_cast<char*>(m.name.c_str()); out[1] = m.image->base(); out[2] = out[3] = nullptr; return 1; } return 0;
}

constexpr i64 kAAudio = 1000000; void* (SYSV* g_aaudio)(const char*); // Android's sound library is part of rxjava.so, under names of its own
struct ksigaction { u64 h, flags, r, mask; }; ksigaction g_sig[65]; SRWLOCK g_sigLock = SRWLOCK_INIT;
std::set<i64> g_unknown; SRWLOCK g_unknownLock = SRWLOCK_INIT;

// clock_gettime without the way through dispatch. The usual clocks only read a counter, which needs nothing of the thread it runs on.
SYSV i64 fast_clock(i64 id, timespec64* t) { i64 v; if (id == 1 || id == 4 || id == 6 || id == 7) v = qpc_ns(); else { rx::ForeignStack fs; v = clock_ns(id); } if (v < 0) return -EINVAL_; *t = {v / 1000000000, v % 1000000000}; return 0; }
rx_input g_input; SRWLOCK g_inputLock = SRWLOCK_INIT;
SYSV __declspec(noinline) i64 dispatch_call(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f);
#ifdef RX_STATS // measuring builds only (STATS=1 android/test.sh): which calls Rokori makes, and where its threads are found running
std::atomic<i64> g_count[512], g_time[512], g_bytes[512]; int slot_of(i64 n) { return n >= 10000 ? 480 + int(n - 10000) % 32 : n < 479 ? int(n) : 479; }
// Counts every call the engine makes to a function of ours: a tiny piece of code before each adds one and jumps on. For functions only, not for data.
struct Counted { volatile i64 n; void* to; std::string* name; i64 was; char pad[32]; }; Counted* g_counted; unsigned char* g_thunks; int g_counts; SRWLOCK g_countLock = SRWLOCK_INIT;
void say_counts(int seconds) { std::vector<std::pair<i64, int>> v; Lock l(g_countLock); for (int i = 0; i < g_counts; ++i) { const i64 n = g_counted[i].n; v.push_back({n - g_counted[i].was, i}); g_counted[i].was = n; } std::sort(v.rbegin(), v.rend()); std::string s = "calls a second:"; for (size_t i = 0; i < v.size() && i < 70 && v[i].first >= seconds; ++i) { s += " " + *g_counted[v[i].second].name + " " + std::to_string(v[i].first / seconds); if (s.size() > 700) { say(s); s = "calls a second:"; } } say(s); }
DWORD WINAPI stats_main(void*) {
    std::map<std::string, int> hits; int total = 0, busy = 0; for (int s = 1;; ++s) { for (int i = 0; i < 1000; ++i) { Sleep(5); std::vector<DWORD> ids; { AcquireSRWLockShared(&g_hostLock); for (auto* h : g_hosts) if (h->call == -1) ids.push_back(h->id); ReleaseSRWLockShared(&g_hostLock); }
            for (DWORD id : ids) if (HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id)) { CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL; if (SuspendThread(t) != DWORD(-1)) { const bool ok = GetThreadContext(t, &c); ResumeThread(t); if (ok) { ++busy; ++hits[rx::where(c.Rip)]; } } CloseHandle(t); } ++total; }
        say("stats after " + std::to_string(s * 5) + " s, threads running per look " + std::to_string(double(busy) / total)); std::vector<std::pair<i64, int>> v; for (int i = 0; i < 512; ++i) if (g_count[i]) v.push_back({g_count[i], i}); std::sort(v.rbegin(), v.rend()); for (size_t i = 0; i < v.size() && i < 22; ++i) say("stat " + std::to_string(v[i].second) + " count " + std::to_string(v[i].first) + " us " + std::to_string(g_time[v[i].second] / 1000) + " bytes " + std::to_string(g_bytes[v[i].second]));
        std::vector<std::pair<int, std::string>> w; for (auto& h : hits) w.push_back({h.second, h.first}); std::sort(w.rbegin(), w.rend()); for (size_t i = 0; i < w.size() && i < 400; ++i) say("hit " + std::to_string(w[i].first) + " " + w[i].second); hits.clear(); total = busy = 0; say_counts(5); }
}
#endif
// What files and memory cost, for the report (stall.h).
std::atomic<i64> g_fileCalls{0}, g_fileTime{0}, g_fileBytes{0}, g_opened{0}, g_memCalls{0}, g_memTime{0}, g_memBytes{0};
struct Costs { i64 t0; int kind; i64 bytes; Costs(i64 n, i64 b) : t0(0), kind(n == 9 || n == 10 || n == 11 || n == 28 ? 1 : n == 0 || n == 1 || n == 2 || n == 4 || n == 5 || n == 6 || n == 17 || n == 18 || n == 19 || n == 20 || n == 257 || n == 262 ? 2 : 0), bytes(b) { if (kind) t0 = qpc_ns(); if (n == 2 || n == 257) ++g_opened; }
    void done(i64 n, i64 r) { if (!kind) return; const i64 t = qpc_ns() - t0; if (kind == 1) { ++g_memCalls; g_memTime += t; g_memBytes += bytes; } else { ++g_fileCalls; g_fileTime += t; if (r > 0 && (n == 0 || n == 17 || n == 19)) g_fileBytes += r; } } };
SYSV i64 dispatch(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    rx::ForeignStack fs; auto* h = static_cast<Host*>(TlsGetValue(g_selfSlot)); if (h) { h->call = n; h->on = n == 202 ? a : 0; } 
#ifdef RX_STATS
    static HANDLE stats = CreateThread(nullptr, 0, stats_main, nullptr, 0, nullptr); (void)stats; const i64 t0 = qpc_ns();
#endif
    Costs cost(n, b); i64 r = dispatch_call(n, a, b, c, d, e, f); cost.done(n, r); if (h) h->call = -1;
#ifdef RX_STATS
    const int k = slot_of(n); ++g_count[k]; g_time[k] += qpc_ns() - t0; if (n == 28 || n == 9 || n == 11 || n == 10) g_bytes[k] += b;
#endif
    return r;
}
SYSV i64 dispatch_call(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f) {
    auto S = [](i64 v) { return reinterpret_cast<const char*>(v); };
    auto ts = [](i64 v) { return reinterpret_cast<timespec64*>(v); };
    auto ns_of = [&](i64 v) { return v ? ts(v)->s * 1000000000 + ts(v)->ns : -1ll; };
    auto new_fd = [](Kind k, i64 fl) { return std::make_shared<Obj>(k, int(fl & 04000) | 2); };
    switch (n) {
        // files
        case 0: { auto o = get(a); return o ? obj_read(*o, P(u64(b)), u64(c)) : -EBADF_; }
        case 1: { auto o = get(a); return o ? obj_write(*o, P(u64(b)), u64(c)) : -EBADF_; }
        case 2: return k_open(S(a), int(b));
        case 257: return a == -100 || (S(b) && *S(b) == '/') ? k_open(S(b), int(c)) : -ENOSYS_;
        case 3: return k_close(a);
        case 4: case 6: return k_stat(S(a), reinterpret_cast<kstat*>(b));
        case 5: return k_fstat(a, reinterpret_cast<kstat*>(b));
        case 262: return (d & 0x1000) && !*S(b) ? k_fstat(a, reinterpret_cast<kstat*>(c)) : a == -100 || *S(b) == '/' ? k_stat(S(b), reinterpret_cast<kstat*>(c)) : -ENOSYS_;
        case 8: return k_seek(a, b, c);
        case 17: case 18: { auto o = get(a); if (!o) return -EBADF_; if (o->kind == Text && n == 17) return text_read(*o, P(u64(b)), u64(c), d); if (o->kind != File) return -ESPIPE_; return n == 17 ? raw_read(o->h, P(u64(b)), u64(c), d) : raw_write(o->h, P(u64(b)), u64(c), d); }
        case 19: { auto o = get(a); return o ? vectored(reinterpret_cast<iov*>(b), c, [&](void* p, u64 k) { return obj_read(*o, p, k); }) : -EBADF_; }
        case 20: { auto o = get(a); return o ? vectored(reinterpret_cast<iov*>(b), c, [&](void* p, u64 k) { return obj_write(*o, p, k); }) : -EBADF_; }
        case 16: { auto o = get(a); if (!o) return -EBADF_; if (b == 0x5421) { o->flags = (o->flags & ~04000) | (*reinterpret_cast<int*>(c) ? 04000 : 0); return 0; } if (b == 0x541B && o->kind == Socket) { u_long k = 0; if (ioctlsocket(o->s, FIONREAD, &k)) return net_err(); *reinterpret_cast<int*>(c) = int(k); return 0; } if (b >> 8 == 0x89 && c && (o->kind == Socket || o->kind == Links)) return link_ioctl(b, reinterpret_cast<char*>(c)); return -ENOTTY_; }
        case 21: case 269: case 439: { kstat s; return k_stat(S(n == 21 ? a : b), &s); }
        case 32: { auto o = get(a); return o ? put(o) : -EBADF_; }
        case 72: return k_fcntl(a, b, c);
        case 74: case 75: { auto o = get(a); if (!o) return -EBADF_; return o->kind != File || FlushFileBuffers(o->h) || GetLastError() == ERROR_ACCESS_DENIED ? 0 : err(); }
        case 77: { auto o = get(a); return !o ? -EBADF_ : o->kind != File ? -EINVAL_ : set_size(o->h, b); }
        case 285: { auto o = get(a); if (!o) return -EBADF_; if (o->kind != File) return -ENODEV_; if (b) return -95; i64 s = file_size(o->h); return s < 0 ? s : s < c + d ? set_size(o->h, c + d) : 0; }
        case 78: case 217: return n == 217 ? k_getdents(a, reinterpret_cast<char*>(b), u64(c)) : -ENOSYS_;
        case 79: { Lock l(g_cwdLock); if (g_cwd.size() + 1 > u64(b)) return -ERANGE_; memcpy(P(u64(a)), g_cwd.c_str(), g_cwd.size() + 1); return i64(g_cwd.size() + 1); }
        case 80: { kstat s; if (i64 r = k_stat(S(a), &s)) return r; if ((s.mode & 0170000) != 040000) return -ENOTDIR_; auto p = absolute(S(a)); Lock l(g_cwdLock); g_cwd = p; return 0; }
        case 82: return MoveFileExW(host_path(absolute(S(a))).c_str(), host_path(absolute(S(b))).c_str(), MOVEFILE_REPLACE_EXISTING) ? 0 : err();
        case 83: return CreateDirectoryW(host_path(absolute(S(a))).c_str(), nullptr) ? 0 : err();
        case 84: return k_unlink(S(a), true); case 87: return k_unlink(S(a), false); case 263: return k_unlink(S(b), c & 0x200);
        case 89: { kstat s; if (absolute(S(a)).rfind("/proc/self/fd/", 0) == 0) return -ENOENT_; i64 r = k_stat(S(a), &s); return r ? r : -EINVAL_; } // nothing here is a symbolic link
        case 90: case 91: case 92: case 93: case 94: return -EPERM_; // Unix owners and modes do not exist here
        case 137: case 138: { u64* s = reinterpret_cast<u64*>(b); ULARGE_INTEGER av, tot, fr; if (!GetDiskFreeSpaceExW(g.root.c_str(), &av, &tot, &fr)) return err(); memset(s, 0, 120); s[0] = 0xEF53; s[1] = 4096; s[2] = tot.QuadPart / 4096; s[3] = fr.QuadPart / 4096; s[4] = av.QuadPart / 4096; s[5] = s[6] = 1 << 20; s[8] = 255; s[9] = 4096; return 0; }
        case 280: { if (!b) { auto o = get(a); return !o ? -EBADF_ : o->kind != File ? -EINVAL_ : set_times(o->h, ts(c)); } HANDLE h = open_meta(host_path(absolute(S(b))), FILE_WRITE_ATTRIBUTES); if (h == INVALID_HANDLE_VALUE) return err(); i64 r = set_times(h, ts(c)); CloseHandle(h); return r; }
        // events
        case 7: return k_poll(P(u64(a)), u64(b), c < 0 ? -1 : c * 1000000); case 271: return k_poll(P(u64(a)), u64(b), ns_of(c));
        case 23: return k_select(int(a), reinterpret_cast<u64*>(b), reinterpret_cast<u64*>(c), reinterpret_cast<u64*>(d), e ? ts(e)->s * 1000000000 + ts(e)->ns * 1000 : -1);
        case 270: return k_select(int(a), reinterpret_cast<u64*>(b), reinterpret_cast<u64*>(c), reinterpret_cast<u64*>(d), ns_of(e));
        case 22: case 293: {
            auto ch = std::make_shared<Channel>(); ch->readers = ch->writers = 1; auto r = new_fd(Pipe, n == 293 ? b : 0), w = new_fd(Pipe, n == 293 ? b : 0); r->ch = w->ch = ch; w->writer = true; r->flags &= ~3; w->flags = (w->flags & ~3) | 1;
            i64 x = put(r); if (x < 0) return x; i64 y = put(w); if (y < 0) { k_close(x); return y; } reinterpret_cast<int*>(a)[0] = int(x); reinterpret_cast<int*>(a)[1] = int(y); return 0;
        }
        case 284: case 290: { auto o = new_fd(Event, n == 290 ? b : 0); o->count = uint32_t(a); o->semaphore = n == 290 && (b & 1); return put(o); }
        case 283: { if (a != 0 && a != 1 && a != 7) return -EINVAL_; auto o = new_fd(Timer, b); o->clock = int(a); return put(o); }
        case 286: {
            auto o = get(a); if (!o) return -EBADF_; if (o->kind != Timer) return -EINVAL_; auto* v = ts(c); Lock l(g_ev); const i64 now = clock_ns(o->clock);
            if (d) { ts(d)[0] = {o->every / 1000000000, o->every % 1000000000}; i64 left = o->due ? (std::max)(o->due - now, 1ll) : 0; ts(d)[1] = {left / 1000000000, left % 1000000000}; }
            i64 first = v[1].s * 1000000000 + v[1].ns; o->every = v[0].s * 1000000000 + v[0].ns; o->due = !first ? 0 : b & 1 ? first : now + first; o->count = 0; notify(o->own); return 0;
        }
        case 213: case 291: return put(new_fd(Epoll, 0));
        case 233: {
            auto ep = get(a), o = get(c); if (!ep || !o) return -EBADF_; if (ep->kind != Epoll || ep == o) return -EINVAL_; if (o->kind == File || o->kind == Dir) return -EPERM_;
            Ref was; Lock l(g_ev); auto it = ep->watch.find(int(c)); if (it != ep->watch.end() && (was = it->second.obj.lock()) != o) { ep->watch.erase(it); it = ep->watch.end(); }
            if (b == 2) { if (it == ep->watch.end()) return -ENOENT_; ep->watch.erase(it); return 0; }
            if ((b == 1) == (it != ep->watch.end())) return b == 1 ? -EEXIST_ : -ENOENT_;
            Watch w{o, 0, 0, 0}; memcpy(&w.events, P(u64(d)), 4); memcpy(&w.data, P(u64(d) + 4), 8); ep->watch[int(c)] = w; { auto& v = o->src().sets; bool there = false; for (auto& x : v) there |= x.lock() == ep; if (!there) v.push_back(ep); } notify(ep->own); return 0;
        }
        case 232: case 281: { auto ep = get(a); if (!ep) return -EBADF_; if (ep->kind != Epoll || c <= 0) return -EINVAL_; return wait_one(d < 0 ? -1 : d * 1000000, ep->own, [&] { int k = 0; epoll_scan(*ep, P(u64(b)), int(c), &k); return i64(k); }); }
        // memory
        case 9: return k_mmap(u64(a), u64(b), c, d, int(e), f); case 11: return k_munmap(u64(a), u64(b)); case 10: return k_mprotect(u64(a), u64(b), c); case 28: return k_madvise(u64(a), u64(b), c);
        case 25: return k_mremap(u64(a), u64(b), u64(c), d); case 26: return 0; case 12: return 0; // brk never moves, so callers use mmap
        case 149: case 150: return -EPERM_;
        case 41: case 42: case 43: case 44: case 45: case 46: case 47: case 48: case 49: case 50: case 51: case 52: case 53: case 54: case 55: case 288: case 299: case 307: return net_call(n, a, b, c, d, e, f);
        case RX_RESOLVE: return net_resolve(S(a), b, reinterpret_cast<unsigned char*>(c), d);
        // time
        case 228: { i64 t = clock_ns(a); if (t < 0) return -EINVAL_; *ts(b) = {t / 1000000000, t % 1000000000}; return 0; }
        case 229: if (b) *ts(b) = {0, 100}; return 0;
        case 96: { i64 t = clock_ns(0); *ts(a) = {t / 1000000000, t % 1000000000 / 1000}; return 0; }
        case 35: sleep_ns(ns_of(a)); return 0; case 230: sleep_ns(ns_of(c) - (b & 1 ? clock_ns(a) : 0)); return 0;
        // threads
        case RX_THREAD_CREATE: return k_thread(reinterpret_cast<i64*>(a)); case RX_SET_TP: TlsSetValue(g_tpSlot, P(u64(a))); return 0;
        case RX_STACK: { auto& h = self(); *reinterpret_cast<u64*>(a) = h.hi; *reinterpret_cast<u64*>(b) = h.hi - h.lo; return 0; }
        case 60: thread_exit(0); case 231: process_exit(int(a), "exit code");
        case 186: return GetCurrentThreadId(); case 218: self().ctid = reinterpret_cast<int*>(a); return GetCurrentThreadId();
        case 202: return k_futex(reinterpret_cast<int*>(a), b, int(c), d, reinterpret_cast<int*>(e)); case 24: SwitchToThread(); return 0;
        case 273: case 324: return -ENOSYS_; // robust lists, membarrier: musl copes without
        case 144: case 142: return a && a != i64(GetCurrentThreadId()) ? -ENOSYS_ : (n == 144 ? b : 0) ? -EPERM_ : 0; // ordinary apps cannot take real-time priority
        case 145: return 0; case 143: *reinterpret_cast<int*>(b) = 0; return 0; case 146: return b == 0 && (a == 1 || a == 2) ? 99 : a == 1 || a == 2 ? 99 : 0; case 147: return a == 1 || a == 2 ? 1 : 0;
        case 204: { if (u64(b) < 8) return -EINVAL_; memset(P(u64(c)), 0, size_t(b)); const int cores = (std::max)(2, rx::core_count()); u64 m = cores >= 64 ? ~0ull : (1ull << cores) - 1; /* the engine makes that many workers: more than can run would only be in each other's way */ memcpy(P(u64(c)), &m, 8); return 8; }
        case 309: if (a) *reinterpret_cast<uint32_t*>(a) = GetCurrentProcessorNumber(); if (b) *reinterpret_cast<uint32_t*>(b) = 0; return 0;
        case 140: return 20 - self().nice;
        case 141: { if (a != 0 || (b && b != i64(GetCurrentThreadId()))) return -ENOSYS_; int v = int(c); self().nice = v; return SetThreadPriority(GetCurrentThread(), v <= -16 ? THREAD_PRIORITY_HIGHEST : v < 0 ? THREAD_PRIORITY_ABOVE_NORMAL : v < 5 ? THREAD_PRIORITY_NORMAL : v < 15 ? THREAD_PRIORITY_BELOW_NORMAL : THREAD_PRIORITY_LOWEST) ? 0 : -EPERM_; }
        case 157: if (a == 15) { strncpy_s(self().name, S(b), _TRUNCATE); return 0; } if (a == 38) return 0; if (a == 41) return 0; if (a == 42) return 1; if (a == 0x53564d41) return -EINVAL_; break; // thread name, no-new-privileges, "are huge pages disabled" (yes), memory name
        // signals: handlers are remembered but never called; Windows reports faults its own way
        case 13: { if (a < 1 || a > 64) return -EINVAL_; Lock l(g_sigLock); if (c) *reinterpret_cast<ksigaction*>(c) = g_sig[a]; if (b) g_sig[a] = *reinterpret_cast<ksigaction*>(b); return 0; }
        case 14: { u64& m = self().mask; u64 old = m; if (b) { u64 v = *reinterpret_cast<u64*>(b); if (a == 0) m |= v; else if (a == 1) m &= ~v; else if (a == 2) m = v; else return -EINVAL_; } if (c) *reinterpret_cast<u64*>(c) = old; return 0; }
        case 131: { auto& s = self().altstack; if (b) memcpy(P(u64(b)), s, 24); if (a) memcpy(s, P(u64(a)), 24); return 0; }
        case 62: case 200: case 234: { i64 sig = n == 234 ? c : b; if (!sig) return 0; if (sig == 6 || sig == 9 || sig == 11 || sig == 5 || sig == 4 || sig == 8) process_exit(128 + int(sig), "signal"); return -ENOSYS_; }
        // system
        case 39: return GetCurrentProcessId(); case 110: return 1; case 102: case 104: case 107: case 108: return 10000;
        case 63: { char* u = reinterpret_cast<char*>(a); memset(u, 0, 390); strcpy_s(u, 65, "Linux"); strcpy_s(u + 65, 65, "localhost"); strcpy_s(u + 130, 65, "5.10.0-rokori-xbox"); strcpy_s(u + 195, 65, "#1"); strcpy_s(u + 260, 65, "x86_64"); return 0; }
        case 99: { MEMORYSTATUSEX m{sizeof m}; GlobalMemoryStatusEx(&m); auto* s = reinterpret_cast<u64*>(a); memset(s, 0, 112); u64 t = g.memoryLimit ? g.memoryLimit : m.ullTotalPhys; s[0] = GetTickCount64() / 1000; s[4] = t; s[5] = (std::min)(t, u64(m.ullAvailPhys)); reinterpret_cast<unsigned short*>(s)[40] = 1; reinterpret_cast<uint32_t*>(s)[26] = 1; return 0; }
        case 318: return BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(a), ULONG(b), 2) ? -EIO_ : b;
        case 302: case 97: { u64* o = reinterpret_cast<u64*>(n == 97 ? b : d); if (n == 302 && c) return -EPERM_; if (!o) return 0; i64 w = n == 97 ? a : b; o[0] = o[1] = w == 7 ? 4096 : w == 3 ? 1 << 20 : ~0ull; return 0; }
        case RX_LOG: { static const char lv[] = "??VDIWEF"; std::string t = S(b); say(std::string(1, lv[a & 7]) + (t.empty() ? "" : "/" + t) + ": " + (c ? S(c) : "")); return 0; }
        case RX_DL_PHDR: { Lock l(g_libLock); if (u64(a) >= g_libs.size()) return -ENOENT_; auto& m = g_libs[size_t(a)]; auto* o = reinterpret_cast<u64*>(b); u64 base = u64(m.image->base()), ph; memcpy(&ph, P(base + 32), 8); unsigned short cnt; memcpy(&cnt, P(base + 56), 2); o[0] = base; o[1] = u64(m.name.c_str()); o[2] = base + ph; o[3] = cnt; o[4] = g_libs.size(); o[5] = 0; return 0; }
        case RX_DLOPEN: { if (!a) return 1; std::string w = S(a); w = w.substr(w.rfind('/') + 1); Lock l(g_libLock); for (size_t i = 0; i < g_libs.size(); ++i) if (g_libs[i].name == w) return i64(i) + 2; if (w == "libc.so" || w == "libm.so" || w == "libdl.so") return 1; if (w == "libaaudio.so") for (auto& m : g_libs) if (void* p = m.image->find("rxj_aaudio")) { g_aaudio = reinterpret_cast<decltype(g_aaudio)>(p); return kAAudio; } say("dlopen: " + w + " is not available"); return 0; }
        case RX_DLSYM: { void* p = nullptr; if (a == kAAudio) p = g_aaudio ? g_aaudio(S(b)) : nullptr; else if (a > 1) { Lock l(g_libLock); if (u64(a - 2) < g_libs.size()) p = g_libs[size_t(a - 2)].image->find(S(b)); } else p = rx::resolve(S(b)); if (!p) say(std::string("dlsym: ") + S(b) + " is not available"); return i64(p); }
        case RX_INPUT: { Lock l(g_inputLock); *reinterpret_cast<rx_input*>(a) = g_input; g_input.typed = 0; return 0; }
        case RX_KEYBOARD: if (rx::on_keyboard) rx::on_keyboard(a != 0); return 0;
        case RX_WEB: return rx::page_call(a, b, c, [](const char* s) { say(s); });
        case RX_SECRET: { static SRWLOCK m = SRWLOCK_INIT; if (b < 0 || b >= RXS_COUNT || d < 0) return -1; Lock l(m); std::string& kept = rx::secrets[b];
            if (a == RXS_LOAD) { if (kept.size() > size_t(d)) return i64(kept.size()); memcpy(reinterpret_cast<void*>(c), kept.data(), kept.size()); return i64(kept.size()); }
            if (a != RXS_SAVE || !rx::secret_save) return -1; kept.assign(reinterpret_cast<const char*>(c), size_t(d)); static std::atomic<int> waiting[RXS_COUNT]; if (waiting[b].exchange(1)) return 0; // one writer each; it takes the newest
            HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD { const int w = int(reinterpret_cast<i64>(p)); Sleep(100); waiting[w] = 0; std::string s; { Lock l(m); s = rx::secrets[w]; } static SRWLOCK one = SRWLOCK_INIT; Lock o(one); if (!rx::secret_save(w, s)) say(w ? "Rokori's storage could not be saved" : "the sign-in could not be saved"); SecureZeroMemory(s.data(), s.size()); return 0; }, reinterpret_cast<void*>(b), 0, nullptr); if (!t) { waiting[b] = 0; return -1; } CloseHandle(t); return 0; }
        case RX_EVENTS: return rx::take_events(reinterpret_cast<rx_event*>(a), int(b));
        case RX_FAST_CLOCK: return reinterpret_cast<i64>(&fast_clock);
        case RX_BUSY: return rx::busiest_worker();
        case RX_LEAVE: if (!a) return rx::leaving == 1; { int one = 1; rx::leaving.compare_exchange_strong(one, b ? 2 : 3); } return 0;
        case RX_DISPLAY: return i64(rx::refresh_rate * 1000 + .5f);
        case RX_TEXT: rx::show_text(reinterpret_cast<const rx_text*>(a)); return 0;
        case RX_AUDIO: return rx::audio_call(a, b, c, d, [](const char* s) { say(s); });
        case RX_DLADDR: return k_dladdr(u64(a), reinterpret_cast<void**>(b));
    }
    { Lock l(g_unknownLock); if (!g_unknown.insert(n).second) return -ENOSYS_; }
    say("system call " + std::to_string(n) + " (" + hex(u64(a)) + ", " + hex(u64(b)) + ", " + hex(u64(c)) + ") is not written yet"); return -ENOSYS_;
}

volatile LONG g_faults;
LONG CALLBACK on_fault(EXCEPTION_POINTERS* e) {
    auto* r = e->ExceptionRecord; auto* c = e->ContextRecord; const DWORD k = r->ExceptionCode;
    if (k == 0x406D1388 || k == 0x40010006 || k == 0x4001000A) return EXCEPTION_CONTINUE_SEARCH; // thread names and debug text
    rx::ForeignStack fs;
    if (k < 0x80000000) { static volatile LONG soft; if (InterlockedIncrement(&soft) <= 6) say("Windows raised " + hex(k) + ", step " + std::to_string(rx::progress)); return EXCEPTION_CONTINUE_SEARCH; } // Windows' own code, such as RPC, raises and handles these
    const LONG count = InterlockedIncrement(&g_faults); if (count > 12) return EXCEPTION_CONTINUE_SEARCH;
    if (rx::note && rx::progress >= 0 && k != 0xE06D7363) { char b[160]; snprintf(b, sizeof b, "[INFO] Last exception 0x%08lx at 0x%llx, address 0x%llx, step %lld", k, u64(c->Rip), r->NumberParameters > 1 ? u64(r->ExceptionInformation[1]) : 0, rx::progress); rx::note(1, b); } // first, in case the rest fails
    if (k == 0xE06D7363) { say("C++ exception, step " + std::to_string(rx::progress)); return EXCEPTION_CONTINUE_SEARCH; } // normal in Windows' own code
    say(std::string(TlsGetValue(g_selfSlot) ? "" : "(Windows thread) ") + "FAULT " + hex(k) + " at " + rx::where(c->Rip) + ", address " + hex(r->NumberParameters > 1 ? r->ExceptionInformation[1] : 0) + ", step " + std::to_string(rx::progress));
    say(" rax " + hex(c->Rax) + " rbx " + hex(c->Rbx) + " rcx " + hex(c->Rcx) + " rdx " + hex(c->Rdx) + " rsi " + hex(c->Rsi) + " rdi " + hex(c->Rdi));
    MEMORY_BASIC_INFORMATION m{}; VirtualQuery(P(c->Rsp), &m, sizeof m); const u64 hi = m.State == MEM_COMMIT ? u64(m.BaseAddress) + m.RegionSize : 0; std::string s; int n = 0; // the stack may be one of the engine's own
    for (u64 p = c->Rsp; p + 8 <= hi && n < 16 && p < c->Rsp + 8192; p += 8) { auto w = rx::where(*reinterpret_cast<u64*>(p)); if (w.find('+') != w.npos) { s += " " + w; ++n; } }
    say(" stack" + s); return EXCEPTION_CONTINUE_SEARCH;
}

bool g_ready; // the Android library has started
struct RunArg { std::function<void()>* fn; };
DWORD WINAPI run_main(void* p) {
    { auto* h = new Host; enlist(h); TlsSetValue(g_selfSlot, h); } elf::ThreadBlock block(g_guard, g.reg);
    // The thread that starts the library is set up by rx_init. Every later one needs its own Android thread record, or the first library call reads address 0.
    void* record = nullptr; const bool later = g_ready;
    if (later) { auto attach = reinterpret_cast<void* (SYSV*)()>(g_libc->find("rx_attach_thread")); record = attach ? attach() : nullptr; if (!record) { say("thread: could not make an Android thread record"); return 43; } }
    (*static_cast<RunArg*>(p)->fn)();
    if (record) reinterpret_cast<void(SYSV*)(void*)>(g_libc->find("rx_detach_thread"))(record);
    auto* h = &self(); if (h->timer) CloseHandle(h->timer); delist(h); delete h; TlsSetValue(g_selfSlot, nullptr); return 0;
}
} // namespace

extern "C" __declspec(dllimport) void* WINAPI AddVectoredExceptionHandler(ULONG, LONG(CALLBACK*)(EXCEPTION_POINTERS*)); // allowed on the console, hidden by the headers
namespace rx {
void (*note)(int, const char*); volatile long long progress = -1; void (*on_keyboard)(bool); float refresh_rate = 60; std::string secrets[RXS_COUNT]; bool (*secret_save)(int, const std::string&);
std::wstring host_file(const char* p) { return host_path(p); }
void set_input(const rx_input& given) { rx_input in = given; pad_apply(in); page_input(in); Lock l(g_inputLock); rx_input n = in; n.typed = g_input.typed; memcpy(n.text, g_input.text, sizeof n.text); for (int i = 0; i < in.typed && n.typed < int(sizeof n.text); ++i) n.text[n.typed++] = in.text[i]; g_input = n; }
void prepare(void (*log)(std::string const&)) { g.log = log; g_tpSlot = TlsAlloc(); g_selfSlot = TlsAlloc(); AddVectoredExceptionHandler(1, on_fault); }
unsigned long run(std::function<void()> fn, size_t stack) {
    if (!g_guard) { BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&g_guard), 8, 2); g_guard &= ~0xFFull; } // a zero low byte stops string overruns, as on Linux
    RunArg a{&fn}; HANDLE h = CreateThread(nullptr, stack, run_main, &a, 0, nullptr); if (!h) return ~0ul;
    DWORD code = 1; WaitForSingleObject(h, INFINITE); GetExitCodeThread(h, &code); CloseHandle(h); return code;
}
void* resolve(const char* name) { void* p = g_libc ? g_libc->find((std::string("bx_") + name).c_str()) : nullptr; return p || !g_libc || !strncmp(name, "rx_", 3) ? p : g_libc->find(name); }
void publish(elf::Image const* m, const char* name) { if (!strcmp(name, "libroblox.so")) g_hideLinks = true; /* see links.h */ Lock l(g_libLock); g_libs.push_back({m, name}); }
std::string where(uint64_t a) { Lock l(g_libLock); for (auto& m : g_libs) if (a - u64(m.image->base()) < m.image->span()) return m.name + "+" + hex(a - u64(m.image->base())); return hex(a); }
long long voice_patience = 25000000000;
std::atomic<int> leaving{0}; std::atomic<unsigned long> engine_thread{0}, drawing_thread{0}; std::atomic<unsigned> frame_blocks{0}; std::atomic<unsigned long long> frames_begun{0};
namespace {
#include "watch.h"
}
long long busiest_worker() { return busiest(); }
int leave_game(int ms) { int none = leaving; if (none != 1) leaving = 1; for (; ms > 0 && leaving == 1; ms -= 10) Sleep(10); return leaving.exchange(0); }
Waits::Waits() { auto* h = static_cast<Host*>(TlsGetValue(g_selfSlot)); was = h ? h->call : -1; if (h) h->call = 20000; } Waits::~Waits() { if (auto* h = static_cast<Host*>(TlsGetValue(g_selfSlot))) h->call = was; }
void watch() { static std::atomic<bool> once_{false}; if (!once_.exchange(true)) if (HANDLE t = CreateThread(nullptr, 0, watch_main, nullptr, 0, nullptr)) CloseHandle(t); }
void dump_threads() {
    struct Seen { DWORD id; std::string name; i64 call; u64 rip, on; int held; std::vector<u64> stack; }; std::vector<Seen> all;
    { Lock l(g_hostLock); for (auto* h : g_hosts) {
        if (h->id == GetCurrentThreadId()) continue; HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, h->id); if (!t) continue; Seen s{h->id, h->name, h->call, 0, 0, 0, {}}; s.stack.reserve(4096); // nothing may allocate while a thread is stopped
        if (SuspendThread(t) != DWORD(-1)) { alignas(16) CONTEXT c{}; c.ContextFlags = CONTEXT_CONTROL; if (GetThreadContext(t, &c)) { s.rip = c.Rip; for (u64 p = c.Rsp & ~7ull; p >= h->lo && p + 8 <= h->hi && s.stack.size() < 4096; p += 8) s.stack.push_back(*reinterpret_cast<u64*>(p)); } if (h->call == 202 && h->on) { s.on = u64(h->on); s.held = *reinterpret_cast<volatile int*>(h->on); } ResumeThread(t); } CloseHandle(t); all.push_back(std::move(s)); } }
    say("---- " + std::to_string(all.size()) + " Android threads"); for (auto& s : all) { std::string o = "thread " + std::to_string(s.id) + " " + s.name + " call " + std::to_string(s.call) + (s.on ? " waits on " + where(s.on) + " = " + hex(u64(uint32_t(s.held))) + " (thread " + std::to_string(s.held & 0x3FFFFFFF) + "?)" : "") + " at " + where(s.rip) + " |"; int n = 0; for (u64 v : s.stack) { auto w = where(v); if (w.rfind("libroblox", 0) == 0 || w.rfind("rxjava", 0) == 0) { o += " " + w; if (++n == 14) break; } } say(o); }
}
void* counted(const char* name, void* p) {
#ifdef RX_STATS
    MEMORY_BASIC_INFORMATION m; if (!p || !VirtualQuery(p, &m, sizeof m) || !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY))) return p; Lock l(g_countLock); ULONG old;
    if (!g_counted) { g_thunks = static_cast<unsigned char*>(VirtualAllocFromApp(nullptr, 65536 + 4096 * sizeof(Counted), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)); g_counted = reinterpret_cast<Counted*>(g_thunks + 65536); } if (g_counts >= 4000) return p;
    for (int i = 0; i < g_counts; ++i) if (*g_counted[i].name == name) return g_thunks + 16 * i; Counted& c = g_counted[g_counts]; c.to = p; c.name = new std::string(name); unsigned char* t = g_thunks + 16 * g_counts++;
    VirtualProtectFromApp(g_thunks, 65536, PAGE_READWRITE, &old); const int a = int(reinterpret_cast<unsigned char*>(&c) - (t + 7)), b = int(reinterpret_cast<unsigned char*>(&c.to) - (t + 13)); const unsigned char code[13] = {0x48, 0xFF, 0x05, (unsigned char)a, (unsigned char)(a >> 8), (unsigned char)(a >> 16), (unsigned char)(a >> 24), 0xFF, 0x25, (unsigned char)b, (unsigned char)(b >> 8), (unsigned char)(b >> 16), (unsigned char)(b >> 24)}; memcpy(t, code, 13); VirtualProtectFromApp(g_thunks, 65536, PAGE_EXECUTE_READ, &old); FlushInstructionCache(GetCurrentProcess(), t, 16); return t;
#else
    (void)name; return p;
#endif
}
void on_missing(const char* name) { say(std::string("stopped: ") + name + " is not written yet"); ExitThread(42); }

bool start(Config const& c, const uint8_t* file, size_t size, std::string& e) {
    g = c;
    if (g_tpSlot >= 64) { e = "no direct thread slot left"; return false; } // the first 64 sit at a fixed place in the thread block
    g_libc = new elf::Image; auto r = g_libc->load(file, size, [](const char*) -> void* { return nullptr; }, on_missing, c.reg);
    if (!r.ok) { e = r.error; return false; }
    g_init = reinterpret_cast<decltype(g_init)>(g_libc->find("rx_init")); if (!g_init) { e = "no rx_init"; return false; }
    if (void* p = g_libc->find("bx___stack_chk_guard")) memcpy(p, &g_guard, 8);
    publish(g_libc, "libc.so"); CreateDirectoryW(c.root.c_str(), nullptr);
    for (int i = 0; i < 3; ++i) put(std::make_shared<Obj>(Std, i ? 1 : 0));
    static uint8_t seed[16]; BCryptGenRandom(nullptr, seed, 16, 2);
    static void* block[] = {const_cast<char*>("HOME=/data"), const_cast<char*>("TMPDIR=/data/cache"), const_cast<char*>("ANDROID_ROOT=/system"), nullptr,
        P(6), P(4096), P(25), seed, P(11), P(10000), P(12), P(10000), P(13), P(10000), P(14), P(10000), P(23), nullptr, nullptr, nullptr}; // page size, random seed, ids
    g_init(block, reinterpret_cast<void*>(&dispatch), 0x1480 + 8ull * g_tpSlot); g_ready = true; g_faults = 0; // faults provoked on purpose by the start-up probes do not count
    return true;
}
} // namespace rx
