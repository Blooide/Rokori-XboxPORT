// Runs the ELF loader and the Android library on the console, then Rokori's engine.
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>
#include "engine_test.h"
#include "../android/kernel.h"
#include "../android/cores.h"
#include "../android/gl.h"
#include "../android/apk.h"

using i64 = long long; // "long" is 32-bit here but 64-bit in Android code
static void (*g_say)(std::wstring const&);
static elf::ThreadRegister g_reg; // set before any test thread starts
static std::wstring wide(std::string const& s) { return std::wstring(s.begin(), s.end()); }

static bool ReadWhole(std::wstring const& path, std::vector<uint8_t>& out, DWORD& err) {
    HANDLE f = CreateFile2(path.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr);
    if (f == INVALID_HANDLE_VALUE) { err = GetLastError(); return false; }
    FILE_STANDARD_INFO in{}; bool ok = GetFileInformationByHandleEx(f, FileStandardInfo, &in, sizeof in) && in.EndOfFile.QuadPart < (1ll << 30);
    if (ok) {
        out.resize(size_t(in.EndOfFile.QuadPart)); size_t at = 0; DWORD n = 0;
        while (at < out.size() && (ok = ReadFile(f, out.data() + at, DWORD((std::min)(out.size() - at, size_t(16) << 20)), &n, nullptr)) && n) at += n;
        ok = ok && at == out.size();
    }
    err = ok ? 0 : GetLastError(); CloseHandle(f); return ok;
}

// The thread ends here: longjmp cannot unwind through Android code on Windows.
static char g_missing[256];
static void OnMissing(const char* name) { strncpy_s(g_missing, name, _TRUNCATE); ExitThread(42); }
SYSV static i64 HostMix(i64 a, i64 b, i64 c, i64 d, i64 e, i64 f, i64 g, i64 h, double x) { return a + b * 10 + c + d + e + f + g + h * 100 + i64(x * 1000); }
SYSV static i64 Callback(i64 a, double d) { return a * i64(d); }
SYSV static void GuardFail() { OnMissing("stack guard failure"); }

// Android code does not probe large stack frames, so its threads need the whole stack committed up front.
static DWORD RunAndroidThread(LPTHREAD_START_ROUTINE fn, void* arg) {
    HANDLE h = CreateThread(nullptr, 1 << 20, fn, arg, 0, nullptr); if (!h) return 1;
    DWORD code = 1; WaitForSingleObject(h, INFINITE); GetExitCodeThread(h, &code); CloseHandle(h); return code;
}
template <class F> static F fn(elf::Image& m, const char* n) { return reinterpret_cast<F>(m.find(n)); }

static DWORD WINAPI SelfTestThread(void* p) {
    auto& m = *static_cast<elf::Image*>(p); int bad = 0;
    auto check = [&](bool ok, const wchar_t* w) { if (!ok) { ++bad; g_say(std::wstring(L"[FAIL] Android code: ") + w); } };
    elf::ThreadBlock block(0x1122334455667788, g_reg);
    m.run_initializers();
    check(fn<i64(SYSV*)()>(m, "st_constructor")() == 77, L"constructor");
    check(fn<i64(SYSV*)(int)>(m, "st_tables")(1) == 64 + 'b', L"relocated tables");
    check(fn<i64(SYSV*)(int)>(m, "st_guard")(3) == 63 * 32 + 192, L"stack guard");
    check(fn<i64(SYSV*)()>(m, "st_thread")() == i64(elf::ThreadBlock::identity(g_reg)), L"thread identity");
    check(fn<i64(SYSV*)(i64)>(m, "st_host")(1) == HostMix(1, 2, 3, 4, 5, 6, 7, 8, .5) + 1, L"call to host");
    check(fn<i64(SYSV*)(void*, double)>(m, "st_callback")(reinterpret_cast<void*>(&Callback), 5.0) == 202, L"callback");
    return bad ? 1 : 0;
}
static DWORD WINAPI MissingThread(void* p) {
    elf::ThreadBlock block(1, g_reg); fn<void(SYSV*)()>(*static_cast<elf::Image*>(p), "st_missing")(); return 1;
}

void RunSelfTest(std::wstring const& dir, elf::ThreadRegister reg, void (*log)(std::wstring const&)) {
    g_say = log; g_reg = reg; std::vector<uint8_t> d; DWORD err = 0;
    if (!ReadWhole(dir + L"\\selftest.so", d, err)) { log(L"[FAIL] Android code: selftest.so error " + std::to_wstring(err)); return; }
    elf::Image m;
    auto r = m.load(d.data(), d.size(), [](const char* n) -> void* {
        if (!strcmp(n, "host_mix")) return reinterpret_cast<void*>(&HostMix);
        if (!strcmp(n, "__stack_chk_fail")) return reinterpret_cast<void*>(&GuardFail);
        return nullptr;
    }, OnMissing, reg);
    if (!r.ok) { log(L"[FAIL] Android code: " + wide(r.error)); return; }
    for (auto n : {"st_constructor", "st_tables", "st_guard", "st_thread", "st_host", "st_callback", "st_missing"})
        if (!m.find(n)) { log(L"[FAIL] Android code: no " + wide(n)); return; }
    log(L"[INFO] Android code: loaded, running it now");
    DWORD a = RunAndroidThread(SelfTestThread, &m), b = RunAndroidThread(MissingThread, &m);
    bool named = b == 42 && !strcmp(g_missing, "not_there_yet");
    log(!a && named ? L"[PASS] Android code runs on this console" : L"[FAIL] Android code: codes " + std::to_wstring(a) + L", " + std::to_wstring(b));
}

static int g_passed;
static void FromAndroid(std::string const& s) { // the tests' many passes are counted, everything else is logged
    if (s.rfind("I/test: PASS", 0) == 0) { ++g_passed; return; }
    static const ULONGLONG from = GetTickCount64(); std::wstring w = wide(s); // with the time where it tells how long joining and leaving take
    for (const char* t : {"[roblox] experience st", "[roblox] game loaded", "[roblox] lua app returned", "[roblox] app ready: Home", "the picture stood still", "I/start: leaving the game", "I/start: the menu's scripts"}) if (s.rfind(t, 0) == 0) { while (!w.empty() && w.back() == L'\n') w.pop_back(); w += L" [" + std::to_wstring((GetTickCount64() - from) / 1000) + L"." + std::to_wstring((GetTickCount64() - from) / 100 % 10) + L" s]"; break; }
    if (g_say) g_say(L"[ANDROID] " + w); // null until the first test: a fault that early must not cause another
}
static bool g_started;
void PrepareAndroid() { rx::prepare(FromAndroid); }
bool StartAndroid(std::wstring const& package, std::wstring const& local, uint64_t memory, elf::ThreadRegister reg, void (*log)(std::wstring const&)) {
    g_say = log; bool ok = false;
    DWORD code = rx::run([&] {
        std::vector<uint8_t> lib, test; DWORD err = 0;
        if (!ReadWhole(package + L"\\rxlibc.so", lib, err) || !ReadWhole(package + L"\\libc_test.so", test, err)) { log(L"[FAIL] Android library file, error " + std::to_wstring(err)); return; }
        rx::Config c; c.root = local + L"\\android"; c.memoryLimit = memory; c.log = FromAndroid; c.reg = reg; std::string e;
        if (!rx::start(c, lib.data(), lib.size(), e)) { log(L"[FAIL] Android library: " + wide(e)); return; }
        g_started = true; auto& m = *new elf::Image; auto r = m.load(test.data(), test.size(), rx::resolve, rx::on_missing, reg);
        if (!r.ok || !r.missing.empty()) { log(L"[FAIL] Android library test did not load " + wide(r.error)); return; }
        rx::publish(&m, "libc_test.so"); log(L"[INFO] Testing the Android library");
        int bad = fn<int(SYSV*)()>(m, "t_run")(); ok = !bad;
        log((ok ? L"[PASS] Android library: " : L"[FAIL] Android library: ") + std::to_wstring(g_passed) + L" checks passed, " + std::to_wstring(bad) + L" failed");
    });
    if (code) log(L"[FAIL] Android library test ended early, code " + std::to_wstring(code));
    return ok && !code;
}

// The Java stand-in, which also holds Android's sound library. Loaded once; call on an Android thread.
static elf::Image* JavaSide(std::wstring const& package, elf::ThreadRegister reg) {
    static elf::Image* java; if (java) return java; std::vector<uint8_t> d; DWORD err = 0; if (!ReadWhole(package + L"\\rxjava.so", d, err)) { g_say(L"[FAIL] Java library, error " + std::to_wstring(err)); return nullptr; }
    auto* j = new elf::Image; auto s = j->load(d.data(), d.size(), rx::resolve, rx::on_missing, reg); if (!s.ok || !s.missing.empty()) { g_say(L"[FAIL] Java library " + wide(s.error)); return nullptr; }
    rx::publish(j, "rxjava.so"); j->run_initializers(); return java = j;
}
void RunSoundTest(std::wstring const& package, elf::ThreadRegister reg, void (*log)(std::wstring const&)) {
    if (!g_started) { log(L"[FAIL] The Android library is not running"); return; } log(L"[INFO] Sound test: you should hear a soft tone for 6 seconds. Speak into the microphone meanwhile"); int r = 4; bool ran = false;
    const DWORD code = rx::run([&] { if (auto* j = JavaSide(package, reg)) { r = fn<int(SYSV*)(int)>(*j, "rxj_sound_test")(5); ran = true; } }); if (code || !ran) { log(L"[FAIL] Sound test stopped, code " + std::to_wstring(code)); return; }
    log(r & 1 ? L"[PASS] Sound goes out" : L"[FAIL] Sound does not go out"); log(r & 2 ? L"[PASS] The microphone delivers; its loudest level is in the line above" : L"[FAIL] The microphone does not deliver (none connected, or not allowed)"); if (r & 4) log(L"[FAIL] Queued sound, which voice chat uses, does not play");
}
void RunPadProbe(std::wstring const& package, elf::ThreadRegister reg, void (*log)(std::wstring const&), rx_seen* seen) {
    if (!g_started) { log(L"[FAIL] The Android library is not running"); return; } const DWORD code = rx::run([&] { if (auto* j = JavaSide(package, reg)) fn<void(SYSV*)(rx_seen*)>(*j, "rxj_pad_probe")(seen); }); if (code) log(L"[FAIL] Controller setup: the Android side stopped, code " + std::to_wstring(code));
}
static void* FindAny(const char* n) { void* p = rx::resolve(n); return p ? p : rxgl::resolve(n); }
static void (*g_firstFrame)(); static void (*g_steady)();
static void Frame(unsigned long long n) {
    static ULONGLONG t0, worst, last; const auto now = GetTickCount64(); if (n == 1) { t0 = last = now; g_say(L"[PASS] Rokori drew its first frame"); if (g_firstFrame) g_firstFrame(); return; }
    (void)worst; last = now; if (n == 300 && g_steady) g_steady(); if (n == 300 || n % 3600 == 0) g_say(L"[INFO] " + std::to_wstring(n) + L" frames in " + std::to_wstring((now - t0) / 1000) + L" seconds since the start, menus and loading included");
}
bool RunRokori(RokoriHost const& h, elf::ThreadRegister reg, void (*log)(std::wstring const&)) {
    static bool used; if (used) { log(L"[INFO] Close the app and open it again to restart Rokori"); return false; }
    if (!g_started) { log(L"[FAIL] The Android library is not running"); return false; }
    used = true; g_firstFrame = h.firstFrame; g_steady = h.steady; bool ok = false; const auto apkPath = h.apk;
    log(L"[INFO] " + wide(rx::use_all_cores()));    CloseHandle(CreateThread(nullptr, 0, [](void*) -> DWORD { // tells a hang from a crash
        long long last = -1; for (int same = 0; rx::progress < 200000;) { Sleep(1000); const long long p = rx::progress; same = p >= 0 && p == last ? same + 1 : 0; last = p; if (same == 10) { g_say(L"[INFO] No progress for 10 seconds at step " + std::to_wstring(p)); rx::dump_threads(); } } return 0; }, nullptr, 0, nullptr));
    DWORD code = rx::run([&] {
        std::string e; log(L"[INFO] Unpacking Rokori's files (only what is new)"); CreateDirectoryW((h.localDir + L"\\android\\data").c_str(), nullptr);
        if (!apk::unpack_assets(apkPath, h.localDir + L"\\android\\data\\assets", FromAndroid, e)) { log(L"[FAIL] Files: " + wide(e)); return; }
        rxgl::Config g; g.angle = LoadPackagedLibrary(L"libGLESv2.dll", 0); g.window = h.window; g.width = h.width; g.height = h.height; g.refreshes = h.refreshes; g.trial = h.trial; if (h.oldWay) g.direct12 = 0; g.on_window_thread = h.onWindowThread; g.log = FromAndroid; g.frame = Frame;
        if (!rxgl::start(g, e)) { log(L"[FAIL] Graphics: " + wide(e)); return; }
        std::vector<uint8_t> d; if (!apk::read(apkPath, "lib/x86_64/libroblox.so", d, e)) { log(L"[FAIL] Engine: " + wide(e)); return; }
        auto& eng = *new elf::Image; auto r = eng.load(d.data(), d.size(), FindAny, rx::on_missing, reg); d = {}; if (!r.ok) { log(L"[FAIL] Engine load: " + wide(r.error)); return; }
        rx::publish(&eng, "libroblox.so"); log(L"[PASS] Engine loaded, " + std::to_wstring(r.resolved) + L" of " + std::to_wstring(r.functions) + L" system functions found");
        const size_t total = eng.initializer_count(); log(L"[INFO] Running " + std::to_wstring(total) + L" start-up routines, engine at " + std::to_wstring(uint64_t(eng.base())));
        for (size_t i = 0; i < total; ++i) { rx::progress = i; if (rx::note) { char b[80]; snprintf(b, sizeof b, "[INFO] Last start-up routine begun: %zu of %zu", i, total); rx::note(0, b); } eng.run_initializer(i); } log(L"[PASS] Engine start-up routines all ran");
        rx::progress = 100000; auto* side = JavaSide(h.packageDir, reg); if (!side) return; auto& java = *side; const int jv = fn<int(SYSV*)()>(java, "rxj_load")(); if (jv <= 0) { log(L"[FAIL] JNI_OnLoad " + std::to_wstring(jv)); return; } log(L"[PASS] The engine accepted the Java side");
        h.handOver(); ok = true; rx::progress = 200000; fn<int(SYSV*)(int, int, const char*)>(java, "rxj_run")(h.width, h.height, h.version.c_str());
    }, 8 << 20);
    if (!ok && !code) log(L"[FAIL] Rokori stopped at step " + std::to_wstring(rx::progress));
    if (code) log(L"[FAIL] Rokori ended early at step " + std::to_wstring(rx::progress) + L", code " + std::to_wstring(code)); return ok && !code;
}
