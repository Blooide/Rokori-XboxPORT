// Rokori-Xbox stage 4 prototype: native UWP shell plus hardware and engine-loading tests.
// It contains no Rokori client code and does not pretend to log in or play.
#include <windows.h>
#include <memoryapi.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi1_3.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <memorybuffer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.ApplicationModel.Activation.h>
#include <winrt/Windows.ApplicationModel.Core.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Input.h>
#include <winrt/Windows.Gaming.Input.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Audio.h>
#include <winrt/Windows.Media.Devices.h>
#include <winrt/Windows.Media.Capture.h>
#include <winrt/Windows.Media.Render.h>
#include <winrt/Windows.Networking.Sockets.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.ViewManagement.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.Core.h>
#include <winrt/Windows.UI.Input.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>
#include <winrt/Windows.Web.Http.Filters.h>
#include <winrt/Windows.Security.Authorization.AppCapabilityAccess.h>
#include <winrt/Windows.Security.Cryptography.h>
#include <winrt/Windows.Security.Cryptography.DataProtection.h>
#include <winrt/Windows.Graphics.Display.Core.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include "engine_test.h"
#include "versions.h"
#include "../android/keys.h"
#include "../android/gl.h"
#include "gles_test.h"
#include "../android/kernel.h"
#include "../android/audio.h"
#include "../android/page.h"
#include "../android/pad.h"
#include "../android/canvas.h"

using namespace winrt;
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::ApplicationModel::Activation;
using namespace winrt::Windows::ApplicationModel::Core;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Gaming::Input;
using namespace winrt::Windows::UI::Core;
namespace WM = winrt::Windows::Media;

struct Log {
    winrt::slim_mutex m; // not std::mutex: its layout differs from the 2017 runtime library
    std::wstring text;
    HANDLE file = INVALID_HANDLE_VALUE; // written line by line, so a crash of the app still leaves the last step behind
    std::atomic<bool> playing{false};   // then without waiting for the disk, which takes milliseconds from whichever of Rokori's threads had something to say
    void add(std::wstring const& s) {
        winrt::slim_lock_guard l(m); text += s + L"\n";
        if (file != INVALID_HANDLE_VALUE) { auto u = winrt::to_string(s) + "\r\n"; DWORD n; WriteFile(file, u.data(), (DWORD)u.size(), &n, nullptr); if (!playing) FlushFileBuffers(file); }
    }
    // Two fixed lines that are overwritten in place, for the last step before a crash. No locks and no memory allocation.
    HANDLE raw = INVALID_HANDLE_VALUE; LONGLONG rows = 0; static constexpr int kRow = 160;
    void open_rows(std::wstring const& path) {
        winrt::slim_lock_guard l(m); if (file == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER z{}, at{}; SetFilePointerEx(file, z, &at, FILE_CURRENT); rows = at.QuadPart; std::string blank; for (int i = 0; i < 2; ++i) blank += std::string(kRow - 2, ' ') + "\r\n";
        DWORD n; WriteFile(file, blank.data(), DWORD(blank.size()), &n, nullptr); raw = CreateFile2(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, OPEN_EXISTING, nullptr);
    }
    void row(int i, const char* s) {
        if (raw == INVALID_HANDLE_VALUE) return; char b[kRow]; memset(b, ' ', sizeof b); size_t k = strlen(s); memcpy(b, s, k < kRow - 2 ? k : kRow - 2); b[kRow - 2] = '\r'; b[kRow - 1] = '\n';
        OVERLAPPED o{}; const LONGLONG at = rows + i * kRow; o.Offset = DWORD(at); o.OffsetHigh = DWORD(at >> 32); DWORD n; WriteFile(raw, b, kRow, &n, &o);
    }
    std::wstring get() { winrt::slim_lock_guard l(m); return text; }
} g_log;

static std::wstring hex(HRESULT hr) { wchar_t b[16]; swprintf_s(b, L"0x%08X", (unsigned)hr); return b; }

// Generated code must be written while RW, then flipped to RX: W and X are never held together.
static void ProbeJit() {
    static const unsigned char code[] = {0xB8, 0x2A, 0, 0, 0, 0xC3}; // mov eax,42; ret
    void* p = VirtualAllocFromApp(nullptr, 4096, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) { g_log.add(L"[FAIL] JIT: VirtualAllocFromApp error " + std::to_wstring(GetLastError())); return; }
    memcpy(p, code, sizeof code);
    ULONG old = 0;
    if (!VirtualProtectFromApp(p, 4096, PAGE_EXECUTE_READ, &old)) {
        g_log.add(L"[FAIL] JIT: VirtualProtectFromApp error " + std::to_wstring(GetLastError()));
    } else {
        FlushInstructionCache(GetCurrentProcess(), p, sizeof code);
        int r = reinterpret_cast<int (*)()>(p)();
        g_log.add(r == 42 ? L"[PASS] JIT: RW->RX code executed" : L"[FAIL] JIT: wrong result");
    }
    VirtualFree(p, 0, MEM_RELEASE);
}

// Android x86-64 code finds per-thread data through the FS register. Use FS if the console really lets us set it and keeps
// it across thread switches; otherwise the loader points those reads at GS, using a spare slot in Windows' own thread block.
static std::atomic<uint32_t> g_regLost{0}, g_regChecks{0};
static elf::ThreadRegister g_reg = elf::ThreadRegister::Gs;
static HANDLE g_regReady; // signalled once g_reg is final
struct RegJob { elf::ThreadRegister reg; uint64_t id; };
static DWORD WINAPI RegWorker(void* arg) {
    const auto job = *static_cast<RegJob*>(arg);
    // FS is never read through after it is lost: its base would be invalid.
    elf::ThreadBlock block(job.id, job.reg);
    const auto who = elf::ThreadBlock::identity(job.reg); const auto end = GetTickCount64() + 2000;
    for (uint32_t i = 0; GetTickCount64() < end; ++i) {
        for (volatile int spin = 0; spin < 2000; spin = spin + 1) {}
        if (i % 16 == 0) Sleep(1); else if (i % 4 == 0) SwitchToThread();
        if (i % 64 == 0) { // system calls and library lookups, which may use the same slot for a moment
            WIN32_FILE_ATTRIBUTE_DATA d; GetFileAttributesExW(L"no-such-file", GetFileExInfoStandard, &d);
            if (void* p = VirtualAllocFromApp(nullptr, 65536, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)) VirtualFree(p, 0, MEM_RELEASE);
            if (HMODULE m = LoadPackagedLibrary(L"no-such-library.dll", 0)) FreeLibrary(m);
        }
        ++g_regChecks;
        if (job.reg == elf::ThreadRegister::Fs ? !elf::ThreadBlock::fs_base_is(who) : elf::ThreadBlock::guard(job.reg) != job.id || elf::ThreadBlock::identity(job.reg) != who) { ++g_regLost; break; }
    }
    return 0;
}
static bool RegisterHolds(elf::ThreadRegister reg, const wchar_t* name) {
    g_regLost = g_regChecks = 0; HANDLE t[24]; RegJob jobs[24]; DWORD n = 0; // more threads than cores, to force preemption
    for (uint64_t i = 0; i < 24; ++i) {
        jobs[n] = {reg, 0x1234567800000000ull + i};
        if (HANDLE h = CreateThread(nullptr, 0, RegWorker, &jobs[n], 0, nullptr)) t[n++] = h;
    }
    if (n) WaitForMultipleObjects(n, t, TRUE, INFINITE);
    for (DWORD i = 0; i < n; ++i) CloseHandle(t[i]);
    const bool ok = n == 24 && g_regChecks > 0 && g_regLost == 0;
    g_log.add((ok ? L"[PASS] " : L"[FAIL] ") + std::wstring(name) + L": lost on " + std::to_wstring(g_regLost.load()) + L" of " + std::to_wstring(n) +
              L" threads, " + std::to_wstring(g_regChecks.load()) + L" checks");
    return ok;
}
static bool ProbeThreadRegister() {
    const bool flag = IsProcessorFeaturePresent(PF_RDWRFSGSBASE_AVAILABLE), runs = elf::ThreadBlock::fs_works();
    g_log.add(std::wstring(L"[INFO] FS register: Windows says ") + (flag ? L"yes" : L"no") + L", running the instructions " + (runs ? L"worked" : L"failed"));
    bool ok = runs && RegisterHolds(elf::ThreadRegister::Fs, L"FS register kept");
    if (ok) g_reg = elf::ThreadRegister::Fs; else ok = RegisterHolds(elf::ThreadRegister::Gs, L"GS slot kept");
    g_log.add(!ok ? L"[FAIL] No usable thread register" : g_reg == elf::ThreadRegister::Fs ? L"[INFO] Using FS: the engine stays unmodified" : L"[INFO] Using GS: FS reads are redirected in memory");
    return ok;
}

static void ProbeMemory() {
    auto lim = winrt::Windows::System::MemoryManager::AppMemoryUsageLimit();
    SYSTEM_INFO si; GetNativeSystemInfo(&si);
    g_log.add(L"[INFO] Memory limit " + std::to_wstring(lim >> 20) + L" MiB, logical CPUs " +
              std::to_wstring(si.dwNumberOfProcessors) + (lim < (4ull << 30) ? L"  -> set app type to GAME in Dev Home" : L""));
}

static void ProbeD3D12() {
    const D3D_FEATURE_LEVEL lv[] = {D3D_FEATURE_LEVEL_12_1, D3D_FEATURE_LEVEL_12_0, D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    for (auto l : lv)
        if (SUCCEEDED(D3D12CreateDevice(nullptr, l, __uuidof(ID3D12Device), nullptr))) {
            g_log.add(L"[PASS] D3D12 feature level " + hex(l)); return;
        }
    g_log.add(L"[FAIL] D3D12: no device");
}

static IAsyncAction ProbeNetwork() {
    try {
        winrt::Windows::Networking::Sockets::DatagramSocket udp;
        co_await udp.BindServiceNameAsync(L"");
        g_log.add(L"[PASS] UDP bound to port " + std::wstring(udp.Information().LocalPort()));
    } catch (hresult_error const& e) { g_log.add(L"[FAIL] UDP " + hex(e.code())); }
    try {
        winrt::Windows::Web::Http::HttpClient c;
        auto r = co_await c.GetAsync(Uri(L"https://www.rokori.com/"), winrt::Windows::Web::Http::HttpCompletionOption::ResponseHeadersRead);
        g_log.add(L"[INFO] https://www.rokori.com/ answered HTTP " + std::to_wstring((int)r.StatusCode()));
    } catch (hresult_error const& e) { g_log.add(L"[FAIL] HTTPS " + hex(e.code())); }
}

// Opens the console's sound devices for the Android side. The paths name "the default device", which Windows moves along when the player changes it.
static CoreDispatcher g_dispatcher{nullptr}; // the window's thread, where the system may ask the player something
struct Opened : implements<Opened, IActivateAudioInterfaceCompletionHandler, IAgileObject> { HANDLE done = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); ~Opened() { CloseHandle(done); } HRESULT __stdcall ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) noexcept { SetEvent(done); return S_OK; } };
static IAudioClient* OpenDevice(const wchar_t* id, long& hr) {
    auto h = make_self<Opened>(); com_ptr<IActivateAudioInterfaceAsyncOperation> op; hr = ActivateAudioInterfaceAsync(id, __uuidof(IAudioClient), nullptr, h.get(), op.put()); if (FAILED(hr)) return nullptr;
    if (WaitForSingleObject(h->done, 10000)) { hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT); return nullptr; }
    HRESULT got = E_FAIL; com_ptr<::IUnknown> u; hr = op->GetActivateResult(&got, u.put()); if (SUCCEEDED(hr)) hr = got; IAudioClient* c = nullptr; if (SUCCEEDED(hr)) hr = u->QueryInterface(__uuidof(IAudioClient), reinterpret_cast<void**>(&c)); return SUCCEEDED(hr) ? c : nullptr;
}
struct Consent { HANDLE done = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); std::atomic<long> hr{E_ACCESSDENIED}; };
static fire_and_forget AskForMicrophone(std::shared_ptr<Consent> c) { // the system's own question; asked once, then remembered by the system
    try { WM::Capture::MediaCaptureInitializationSettings s; s.StreamingCaptureMode(WM::Capture::StreamingCaptureMode::Audio); WM::Capture::MediaCapture m; co_await m.InitializeAsync(s); m.Close(); c->hr = S_OK; } catch (hresult_error const& e) { c->hr = e.code(); }
    SetEvent(c->done);
}
static IAudioClient* OpenAudio(bool microphone, long& hr) {
    if (microphone) {
        static winrt::slim_mutex m; static bool allowed = false; winrt::slim_lock_guard l(m);
        if (!allowed) { auto c = std::make_shared<Consent>(); try { g_dispatcher.RunAsync(CoreDispatcherPriority::Normal, [c] { AskForMicrophone(c); }); } catch (hresult_error const& e) { hr = e.code(); return nullptr; }
            if (WaitForSingleObject(c->done, 60000)) { hr = HRESULT_FROM_WIN32(ERROR_TIMEOUT); return nullptr; } if (FAILED(hr = c->hr)) return nullptr; allowed = true; }
    }
    if (auto* p = OpenDevice(microphone ? L"{2EEF81BE-33FA-4800-9670-1CD474972C3F}" : L"{E6327CAD-DCEC-4949-AE8A-991E976A79D2}", hr)) return p;
    try { auto id = microphone ? WM::Devices::MediaDevice::GetDefaultAudioCaptureId(WM::Devices::AudioDeviceRole::Default) : WM::Devices::MediaDevice::GetDefaultAudioRenderId(WM::Devices::AudioDeviceRole::Default); return id.empty() ? nullptr : OpenDevice(id.c_str(), hr); } catch (hresult_error const& e) { hr = e.code(); return nullptr; }
}
// What the system says about the microphone, for Rokori's own question. May ask the player, who answers in a window of the system's.
static int MicrophoneAccess(bool ask) {
    try { try { init_apartment(); } catch (hresult_error const&) {}
        using namespace winrt::Windows::Security::Authorization::AppCapabilityAccess; const auto now = AppCapability::Create(L"microphone").CheckAccess(); if (now == AppCapabilityAccessStatus::Allowed) return 1; if (now != AppCapabilityAccessStatus::UserPromptRequired) return -1; if (!ask) return 0;
        auto c = std::make_shared<Consent>(); g_dispatcher.RunAsync(CoreDispatcherPriority::Normal, [c] { AskForMicrophone(c); }); if (WaitForSingleObject(c->done, 30000)) return 0; return SUCCEEDED(c->hr) ? 1 : -1;
    } catch (hresult_error const&) { return 0; }
}
static bool HasMicrophone() { try { return !WM::Devices::MediaDevice::GetDefaultAudioCaptureId(WM::Devices::AudioDeviceRole::Default).empty(); } catch (hresult_error const&) { return false; } }

static void Say(std::wstring const& s) { g_log.add(s); }
static std::wstring g_packageDir, g_localDir;
static uint64_t g_memory = 0;
static bool g_regOk = false;
static DWORD WINAPI StartupTests(void*) {
    g_regOk = ProbeThreadRegister();
    if (g_regOk) RunSelfTest(g_packageDir, g_reg, Say);
    if (g_regOk) g_regOk = StartAndroid(g_packageDir, g_localDir, g_memory, g_reg, Say);
    SetEvent(g_regReady); return 0;
}
static std::atomic<bool> g_loading{false};

// ---- Rokori ----
enum Mode { Menu, HandOver, Playing, Failed }; static std::atomic<int> g_mode{Menu};
static winrt::slim_mutex g_jobLock; static std::function<void()> g_job; static HANDLE g_jobDone, g_released; static void* g_window; static std::atomic<bool> g_keyboard{false};
static std::wstring g_padFile; static int g_refreshes = 1; // screen refreshes for each of Rokori's frames
static void OnWindowThread(std::function<void()> f) { { winrt::slim_lock_guard l(g_jobLock); ResetEvent(g_jobDone); g_job = std::move(f); } WaitForSingleObject(g_jobDone, INFINITE); }
static void ReleaseWindow() { g_mode = HandOver; WaitForSingleObject(g_released, INFINITE); }

// Downloads to a temporary name first, so a broken download is never mistaken for a whole file.
static bool Download(const wchar_t* url, std::wstring const& to, bool progress) {
    try {
        winrt::Windows::Web::Http::HttpClient c; auto r = c.GetAsync(Uri(url), winrt::Windows::Web::Http::HttpCompletionOption::ResponseHeadersRead).get();
        if (!r.IsSuccessStatusCode()) { g_log.add(L"[FAIL] Download refused, HTTP " + std::to_wstring((int)r.StatusCode())); return false; }
        uint64_t total = 0; if (auto n = r.Content().Headers().ContentLength()) total = n.Value(); auto in = r.Content().ReadAsInputStreamAsync().get(); const auto part = to + L".part";
        HANDLE f = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (f == INVALID_HANDLE_VALUE) { g_log.add(L"[FAIL] Cannot write a file, error " + std::to_wstring(GetLastError())); return false; }
        winrt::Windows::Storage::Streams::Buffer b(1 << 20); uint64_t got = 0, told = 0; bool ok = true;
        for (;;) { auto x = in.ReadAsync(b, b.Capacity(), winrt::Windows::Storage::Streams::InputStreamOptions::Partial).get(); if (!x.Length()) break; DWORD w = 0; ok = WriteFile(f, x.data(), x.Length(), &w, nullptr) && w == x.Length(); if (!ok) break; got += w; if (progress && got - told >= 50ull << 20) { told = got; g_log.add(L"[INFO] Downloaded " + std::to_wstring(got >> 20) + L" of " + std::to_wstring(total >> 20) + L" MB"); } }
        CloseHandle(f); if (!ok || (total && got != total)) { g_log.add(L"[FAIL] Download stopped early"); DeleteFileW(part.c_str()); return false; }
        return MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
    } catch (hresult_error const& e) { g_log.add(L"[FAIL] Download " + hex(e.code())); return false; }
}
// The saved sign-in and Rokori's own storage. Windows encrypts them for this player on this console; neither is ever logged.
static std::wstring SecretFile(int which) { return g_localDir + (which == RXS_SIGN_IN ? L"\\sign-in.bin" : L"\\storage.bin"); }
static bool SecretSave(int which, const std::string& s) {
    if (s.empty()) return DeleteFileW(SecretFile(which).c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND; // Windows refuses to encrypt nothing
    namespace C = winrt::Windows::Security::Cryptography; try { try { init_apartment(); } catch (hresult_error const&) {}
        auto b = C::CryptographicBuffer::CreateFromByteArray(array_view<const uint8_t>(reinterpret_cast<const uint8_t*>(s.data()), uint32_t(s.size()))); auto e = C::DataProtection::DataProtectionProvider(L"LOCAL=user").ProtectAsync(b).get(); const auto to = SecretFile(which), part = to + L".part";
        HANDLE f = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (f == INVALID_HANDLE_VALUE) return false; DWORD w = 0; const bool ok = WriteFile(f, e.data(), e.Length(), &w, nullptr) && w == e.Length() && FlushFileBuffers(f); CloseHandle(f); return ok && MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
    } catch (hresult_error const& e) { g_log.add(L"[FAIL] Saving the sign-in " + hex(e.code())); return false; }
}
static void SecretLoad(int which) {
    namespace C = winrt::Windows::Security::Cryptography; HANDLE f = CreateFile2(SecretFile(which).c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); if (f == INVALID_HANDLE_VALUE) return; LARGE_INTEGER n{}; std::vector<uint8_t> d; DWORD got = 0; if (GetFileSizeEx(f, &n) && n.QuadPart > 0 && n.QuadPart < 32 << 20) { d.resize(size_t(n.QuadPart)); if (!ReadFile(f, d.data(), DWORD(d.size()), &got, nullptr) || got != d.size()) d.clear(); } CloseHandle(f); if (d.empty()) return;
    try { auto p = C::DataProtection::DataProtectionProvider().UnprotectAsync(C::CryptographicBuffer::CreateFromByteArray(d)).get(); rx::secrets[which].assign(reinterpret_cast<const char*>(p.data()), p.Length()); } catch (hresult_error const& e) { g_log.add(L"[INFO] The saved sign-in could not be read, so Rokori will ask again: " + hex(e.code())); }
}
// One web request for android/page.cpp, on its own thread. Nothing is kept: the answer to the same question changes.
static bool HttpGet(const std::string& url, int& status, std::string& body) {
    namespace H = winrt::Windows::Web::Http; status = 0; body.clear();
    try { try { init_apartment(); } catch (hresult_error const&) {}
        static H::HttpClient c = [] { H::Filters::HttpBaseProtocolFilter f; f.CacheControl().ReadBehavior(H::Filters::HttpCacheReadBehavior::NoCache); f.CacheControl().WriteBehavior(H::Filters::HttpCacheWriteBehavior::NoCache); f.AllowUI(false); H::HttpClient x(f); x.DefaultRequestHeaders().UserAgent().TryParseAdd(L"Rokori-Xbox/1.0.6"); return x; }();
        auto op = c.GetAsync(Uri(to_hstring(url))); if (op.wait_for(std::chrono::seconds(15)) != AsyncStatus::Completed) { op.Cancel(); return false; }
        auto r = op.GetResults(); status = int(r.StatusCode()); auto b = r.Content().ReadAsBufferAsync().get(); body.assign(reinterpret_cast<const char*>(b.data()), b.Length()); return true;
    } catch (hresult_error const&) { return false; }
}
static void Spawn(LPTHREAD_START_ROUTINE f) { if (HANDLE h = CreateThread(nullptr, 0, f, nullptr, 0, nullptr)) CloseHandle(h); }
// ---- which way Rokori draws, chosen in the menu ----
static std::atomic<bool> g_oldWay{false}; static std::wstring WayFile() { return g_localDir + L"\\graphics.txt"; }
static void LoadWay() { HANDLE f = CreateFile2(WayFile().c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); char b[4] = ""; DWORD n = 0; if (f != INVALID_HANDLE_VALUE) { ReadFile(f, b, 2, &n, nullptr); CloseHandle(f); } g_oldWay = !strcmp(b, "11"); }
static void ChangeWay() { // choosing Direct3D 12 also forgives it earlier failures
    g_oldWay = !g_oldWay; HANDLE f = CreateFile2(WayFile().c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (f != INVALID_HANDLE_VALUE) { DWORD n; WriteFile(f, g_oldWay ? "11" : "12", 2, &n, nullptr); CloseHandle(f); } if (!g_oldWay) DeleteFileW((g_localDir + L"\\android\\data\\cache\\direct12.txt").c_str()); g_log.add(g_oldWay ? L"[INFO] Graphics from now on: the old way, Direct3D 11" : L"[INFO] Graphics from now on: DirectX 12");
}
// ---- Rokori's updates: see versions.h ----
static const wchar_t kRokori[] = L"https://setup.rokori.com/Rokori.apk";
static std::atomic<int> g_ask{0}; /* the menu's question: 1 up, 2 now, 3 later */ static std::atomic<ULONGLONG> g_askUntil{0}; static std::atomic<uint64_t> g_got{0}, g_all{0}; static std::atomic<bool> g_fetching{false}, g_skip{false}, g_updateNow{false}, g_playOnly{false}; static std::string g_later; // the version put off until the next start
static winrt::Windows::Web::Http::HttpClient FreshClient() { namespace H = winrt::Windows::Web::Http; H::Filters::HttpBaseProtocolFilter f; f.CacheControl().ReadBehavior(H::Filters::HttpCacheReadBehavior::NoCache); f.CacheControl().WriteBehavior(H::Filters::HttpCacheWriteBehavior::NoCache); f.AllowUI(false); return H::HttpClient(f); }
static std::string Mark(winrt::Windows::Web::Http::HttpResponseMessage const& r) { return r.Headers().HasKey(L"ETag") ? to_string(r.Headers().Lookup(L"ETag")) : std::string(); }
static bool AskServer(std::string& mark, uint64_t& size) {
    namespace H = winrt::Windows::Web::Http; try { auto c = FreshClient(); auto op = c.SendRequestAsync(H::HttpRequestMessage(H::HttpMethod::Head(), Uri(kRokori)), H::HttpCompletionOption::ResponseHeadersRead); if (op.wait_for(std::chrono::seconds(8)) != AsyncStatus::Completed) { op.Cancel(); g_log.add(L"[INFO] No answer about updates of Rokori"); return false; }
        auto r = op.GetResults(); if (!r.IsSuccessStatusCode()) { g_log.add(L"[INFO] No answer about updates of Rokori, HTTP " + std::to_wstring(int(r.StatusCode()))); return false; } mark = Mark(r); size = 0; if (auto k = r.Content()) if (auto n = k.Headers().ContentLength()) size = n.Value(); return !mark.empty();
    } catch (hresult_error const& e) { g_log.add(L"[INFO] No answer about updates of Rokori, " + hex(e.code())); return false; }
}
static bool FetchRokori(std::wstring const& to, std::string& mark) { // stops when the player says so, or when nothing comes for 45 seconds
    namespace H = winrt::Windows::Web::Http; namespace St = winrt::Windows::Storage::Streams; const auto part = to + L".part"; HANDLE f = INVALID_HANDLE_VALUE; bool ok = false; g_got = 0; g_all = 0; g_skip = false; g_fetching = true; const auto t0 = GetTickCount64(); std::wstring why;
    try { auto c = FreshClient(); auto op = c.GetAsync(Uri(kRokori), H::HttpCompletionOption::ResponseHeadersRead);
        if (op.wait_for(std::chrono::seconds(45)) != AsyncStatus::Completed) { op.Cancel(); why = L"no answer"; }
        else { auto r = op.GetResults(); if (!r.IsSuccessStatusCode()) why = L"HTTP " + std::to_wstring(int(r.StatusCode())); else { mark = Mark(r); if (auto n = r.Content().Headers().ContentLength()) g_all = n.Value(); auto in = r.Content().ReadAsInputStreamAsync().get();
            f = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (f == INVALID_HANDLE_VALUE) why = L"cannot write a file, error " + std::to_wstring(GetLastError()); St::Buffer b(1 << 20); auto came = std::make_shared<winrt::handle>(CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS)); // an operation takes one waiter only, so it reports here
            while (why.empty()) { auto rd = in.ReadAsync(b, b.Capacity(), St::InputStreamOptions::Partial); ResetEvent(came->get()); rd.Completed([came](auto&&, AsyncStatus) { SetEvent(came->get()); }); for (int i = 0; i < 180 && !g_skip && WaitForSingleObject(came->get(), 250) == WAIT_TIMEOUT; ++i) {} const AsyncStatus s = rd.Status(); if (g_skip) { rd.Cancel(); why = L"put off by the player"; break; } if (s != AsyncStatus::Completed) { rd.Cancel(); why = L"the connection broke off"; break; }
                auto x = rd.GetResults(); if (!x.Length()) { ok = !g_all || g_got == g_all; if (!ok) why = L"it stopped early"; break; } DWORD w = 0; if (!WriteFile(f, x.data(), x.Length(), &w, nullptr) || w != x.Length()) { why = L"cannot write, error " + std::to_wstring(GetLastError()); break; } g_got += w; } } }
    } catch (hresult_error const& e) { ok = false; why = hex(e.code()); }
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f); g_fetching = false; if (ok && !MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) { ok = false; why = L"error " + std::to_wstring(GetLastError()); }
    if (ok) g_log.add(L"[INFO] Downloaded " + std::to_wstring(g_got >> 20) + L" MB in " + std::to_wstring((GetTickCount64() - t0) / 1000) + L" seconds; checking Rokori's signature"); else { DeleteFileW(part.c_str()); g_log.add((g_skip ? L"[INFO] Download: " : L"[FAIL] Download: ") + why); } return ok;
}
static bool AskInMenu() { g_askUntil = GetTickCount64() + 15000; g_ask = 1; while (g_ask == 1 && GetTickCount64() < g_askUntil) Sleep(30); return g_ask.exchange(0) != 3; } // without an answer it updates
static void OpenVersions() { versions::Setup s; s.dir = g_localDir; s.certificate = "836d0ca5ee0d91631ea6b1c1a3a9c6478674b158a2e644d7c7431a50b5bed6f4"; s.package = "com.rokori.client"; s.look = AskServer; s.fetch = FetchRokori; s.log = Say; versions::open(s); }
// Leaves a running game first: only then does Rokori write down its settings. A game that does not answer is not waited for longer than this.
static void LeaveGame(int ms) { if (g_mode != Playing) return; const int r = rx::leave_game(ms); g_log.add(r == 2 ? L"[INFO] Rokori saved its settings" : r == 3 ? L"[INFO] No game was running, so there were no settings to save" : L"[INFO] Rokori did not save its settings in time"); }
static void Quit() { try { g_dispatcher.RunAsync(CoreDispatcherPriority::High, [] { CoreApplication::Exit(); }); Sleep(2000); } catch (hresult_error const&) {} CoreApplication::Exit(); } // on the window's thread, as the menu does it
static void Leave() { static std::atomic<bool> once{false}; if (once.exchange(true)) return; Spawn([](void*) -> DWORD { try { init_apartment(); } catch (hresult_error const&) {} rx::say_next("Goodbye!", "Saving your settings..."); LeaveGame(3000); Quit(); return 0; }); }
// The Xbox puts the app to sleep, or closes it, from its own menu: it does not say which. A game does not survive the sleep, as its connection ends.
static winrt::fire_and_forget LeaveBeforeSleep(winrt::Windows::ApplicationModel::SuspendingOperation op) { auto wait = op.GetDeferral(); co_await winrt::resume_background(); LeaveGame(2500); wait.Complete(); }
// Asks the Xbox to start this app anew. Comes back only if it does not; then with the reason.
static std::wstring Restart() {
        std::wstring why = L"no answer"; try { HANDLE done = CreateEventExW(nullptr, nullptr, 0, EVENT_ALL_ACCESS); g_dispatcher.RunAsync(winrt::Windows::UI::Core::CoreDispatcherPriority::Normal, [&why, done] { [](std::wstring* w, HANDLE d) -> winrt::fire_and_forget { try { auto r = co_await CoreApplication::RequestRestartAsync(L""); *w = L"reason " + std::to_wstring(int(r)); } catch (hresult_error const& e) { *w = hex(e.code()); } SetEvent(d); }(&why, done); }); WaitForSingleObject(done, 10000); } catch (hresult_error const& e) { why = hex(e.code()); }
        return why;
}
// After trouble with the graphics Rokori may run on without a picture. Rather than a black screen, the app starts again, the old way, and goes on by itself.
static DWORD WINAPI PictureThread(void*) {
    try { init_apartment(); } catch (hresult_error const&) {} for (;;) { Sleep(1000); if (g_mode != Playing || !rxgl::stuck()) continue; g_log.add(L"[FAIL] No picture for 20 seconds after trouble with the graphics. Starting again, the old way"); versions::set_next(2); LeaveGame(2000); const auto why = Restart(); g_log.add(L"[INFO] The console does not restart this app by itself, " + why + L", so it closes. Open it again, please"); Quit(); return 0; }
}
// While Rokori runs, half-hourly. A running program cannot change its engine, so an update means a new start.
static DWORD WINAPI NewsThread(void*) {
    try { init_apartment(); } catch (hresult_error const&) {}
    for (;;) {
        Sleep(30 * 60000); if (g_mode != Playing || !(g_oldWay || rxgl::direct12_settled())) continue; std::string mark; uint64_t size = 0; if (!versions::news(mark, size) || mark == g_later) continue;
        while (!rx::ask_update()) Sleep(5000); g_log.add(L"[INFO] Rokori has an update; the player is asked"); int a; while (!(a = rx::update_answer())) Sleep(50); g_later = mark; g_log.add(a == 1 ? L"[INFO] The player wants the update now" : L"[INFO] The update waits until the next start"); if (a != 1) continue;
        versions::set_next(1); rx::say_next("Update coming!", "Closing Rokori for the update..."); LeaveGame(3000); Sleep(1500); // the sign-in is saved every two seconds at the latest
        const auto why = Restart();
        g_log.add(L"[INFO] The console does not restart this app by itself, " + why); rx::say_next("Update coming!", "Please open Rokori-Xbox again. The update then starts by itself."); Sleep(6000); Quit(); return 0;
    }
}
static DWORD WINAPI EngineThread(void*) {
    init_apartment(); WaitForSingleObject(g_regReady, INFINITE); if (!g_regOk) { g_loading = false; return 0; }
    const bool now = g_updateNow.exchange(false); std::string mark; uint64_t size = 0; versions::Copy copy; bool ok = false; g_log.add(L"[INFO] Looking for an update of Rokori");
    if (versions::have() && !g_playOnly.exchange(false)) {
        if (!versions::news(mark, size)) {}
        else if (!now && !(g_oldWay || rxgl::direct12_settled())) g_log.add(L"[INFO] Rokori has an update. It is offered at the next start: first the new graphics have to show that they work here"); // one new thing at a time
        else { g_log.add(L"[INFO] Rokori has an update, " + std::to_wstring(size >> 20) + L" MB"); if (now || AskInMenu()) versions::update(); else g_later = mark; }
    }
    for (int i = 0; i < 2 && !ok; ++i) { if (!versions::have()) { g_log.add(L"[INFO] Downloading Rokori's official app from setup.rokori.com"); if (!versions::update()) break; } ok = versions::use(copy); }
    if (ok) {
        CreateDirectoryW((g_localDir + L"\\android").c_str(), nullptr); CreateDirectoryW((g_localDir + L"\\android\\data").c_str(), nullptr); g_log.add(L"[INFO] Getting Rokori's settings");
        Download(L"https://clientsettingscdn.rokori.com/v2/settings/application/AndroidApp", g_localDir + L"\\android\\data\\client_settings.json", false);
        rx::on_keyboard = [](bool on) { g_keyboard = on; }; rx::http_get = HttpGet; rx::secret_save = SecretSave; for (int i = 0; i < RXS_COUNT; ++i) SecretLoad(i);
        Spawn(NewsThread); Spawn(PictureThread);
        RokoriHost h{g_packageDir, g_localDir, copy.path, copy.version, copy.trial, g_window, 1920, 1080, OnWindowThread, ReleaseWindow, nullptr, versions::proved, g_refreshes, g_oldWay}; RunRokori(h, g_reg, Say); if (g_mode != Menu) g_mode = Failed;
    }
    g_loading = false; return 0;
}
// While the controller setup is open, the Android side tells what it gets. Rokori follows if the setup came before its first start.
static rx_seen g_seen; static std::atomic<bool> g_play{false};
static DWORD WINAPI PadThread(void*) { init_apartment(); WaitForSingleObject(g_regReady, INFINITE); if (g_regOk) RunPadProbe(g_packageDir, g_reg, Say, &g_seen); while (!g_seen.stop) Sleep(20); if (g_play) return EngineThread(nullptr); g_loading = false; return 0; }
static DWORD WINAPI SoundThread(void*) { init_apartment(); WaitForSingleObject(g_regReady, INFINITE); if (g_regOk) RunSoundTest(g_packageDir, g_reg, Say); g_loading = false; return 0; }

// About 2 ms, precisely: Sleep would last a whole system tick, and a stick that is read unevenly makes the camera stutter at any frame rate.
static void ShortRest() { static HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS); LARGE_INTEGER due; due.QuadPart = -20000; if (t && SetWaitableTimerEx(t, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(t, 20); else Sleep(2); }
// Which of the processor's cores are there, and which are kept for this app: for the report.
static void ProbeCores() {
    ULONG n = 0; GetSystemCpuSetInformation(nullptr, 0, &n, GetCurrentProcess(), 0); std::vector<unsigned char> b(n); if (!n || !GetSystemCpuSetInformation(reinterpret_cast<PSYSTEM_CPU_SET_INFORMATION>(b.data()), n, &n, GetCurrentProcess(), 0)) { g_log.add(L"[INFO] Cores: not told, error " + std::to_wstring(GetLastError())); return; }
    std::wstring all, ours, taken; for (ULONG at = 0; at < n;) { auto* c = reinterpret_cast<SYSTEM_CPU_SET_INFORMATION*>(b.data() + at); if (!c->Size) break; const auto i = std::to_wstring(c->CpuSet.LogicalProcessorIndex) + L" "; all += i; if (c->CpuSet.AllocatedToTargetProcess) ours += i; else if (c->CpuSet.Allocated) taken += i; at += c->Size; }
    g_log.add(L"[INFO] Cores " + all + L"; kept for us: " + (ours.empty() ? L"none " : ours) + L"; kept for others: " + (taken.empty() ? L"none" : taken));
}
struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    com_ptr<ID3D11Device> dev; com_ptr<ID3D11DeviceContext> ctx; com_ptr<IDXGISwapChain1> sc;
    com_ptr<ID2D1DeviceContext> d2d; com_ptr<IDWriteTextFormat> font; com_ptr<ID2D1SolidColorBrush> brush;
    com_ptr<ID2D1Bitmap1> picture; std::unique_ptr<rx::PadScreen> setup; ULONGLONG setupAt = 0; std::vector<uint32_t> turned; // the controller setup, while it is open
    bool visible = true, closed = false; int sel = 0; GamepadButtons prev{};

    IFrameworkView CreateView() { return *this; }
    void Initialize(CoreApplicationView const& v) {
        v.Activated([](auto&&, auto&&) { CoreWindow::GetForCurrentThread().Activate(); });
        CoreApplication::Suspending([this](auto&&, winrt::Windows::ApplicationModel::SuspendingEventArgs const& a) {
            if (g_mode == Playing) LeaveBeforeSleep(a.SuspendingOperation());
            if (dev) { if (auto d = dev.try_as<IDXGIDevice3>()) d->Trim(); }
        });
    }
    void Load(hstring const&) {}
    void Uninitialize() {}
    void SetWindow(CoreWindow const& w) {
        w.VisibilityChanged([this](auto&&, VisibilityChangedEventArgs const& a) { visible = a.Visible(); });
        w.Closed([this](auto&&, auto&&) { closed = true; });
        // Without this, B leaves the app.
        SystemNavigationManager::GetForCurrentView().BackRequested([](auto&&, BackRequestedEventArgs const& a) { a.Handled(true); });
        w.CharacterReceived([this](auto&&, CharacterReceivedEventArgs const& a) { if (g_mode == Playing) { wchar_t c[2] = {wchar_t(a.KeyCode()), 0}; typed += winrt::to_string(c); } }); // never logged
        ListenKeysAndMouse(w); CreateGraphics(w);
    }
    // ---- keyboard and mouse ----
    // Both ways a window hears of keys are used, as each leaves some out (Alt and F10 the first); rx::key_event drops doubles. The controller's buttons come
    // this way too, without a scan code. The mouse is best heard as movement, which goes on when the pointer has reached an edge; a console that offers no
    // movement still says where the pointer is. Windows' own pointer is hidden while Rokori plays: the engine draws one.
    int menuKey = 0; bool moves = false;
    void Key(winrt::Windows::System::VirtualKey k, CorePhysicalKeyStatus const& s, bool down) {
        if (!s.ScanCode || (int(k) >= 195 && int(k) <= 218)) return; if (g_mode == Playing) { if (down && rx::asking_update()) { using V = winrt::Windows::System::VirtualKey; if (!s.WasKeyDown && (k == V::Enter || k == V::Escape)) rx::answer_update(k == V::Enter); return; } rx::key_event(s.ScanCode, s.IsExtendedKey, down); return; }
        if (down && !s.WasKeyDown) { using V = winrt::Windows::System::VirtualKey; if (k == V::Down) menuKey = 1; else if (k == V::Up) menuKey = 2; else if (k == V::Enter) menuKey = 3; else if (k == V::Escape) menuKey = 4; }
    }
    void Mouse(CoreWindow const& w, winrt::Windows::UI::Input::PointerPoint const& p) {
        if (g_mode != Playing || p.PointerDevice().PointerDeviceType() != winrt::Windows::Devices::Input::PointerDeviceType::Mouse) return;
        if (!moves) { auto b = w.Bounds(); if (b.Width > 0 && b.Height > 0) rx::mouse_at(p.Position().X * 1920 / b.Width, p.Position().Y * 1080 / b.Height); }
        auto q = p.Properties(); rx::mouse_button(0, q.IsLeftButtonPressed()); rx::mouse_button(1, q.IsRightButtonPressed()); rx::mouse_button(3, q.IsMiddleButtonPressed());
    }
    void ListenKeysAndMouse(CoreWindow const& w) {
        w.KeyDown([this](auto&&, KeyEventArgs const& a) { Key(a.VirtualKey(), a.KeyStatus(), true); }); w.KeyUp([this](auto&&, KeyEventArgs const& a) { Key(a.VirtualKey(), a.KeyStatus(), false); });
        w.Dispatcher().AcceleratorKeyActivated([this](auto&&, AcceleratorKeyEventArgs const& a) { using T = CoreAcceleratorKeyEventType; const T k = a.EventType(); if (k == T::KeyDown || k == T::SystemKeyDown) Key(a.VirtualKey(), a.KeyStatus(), true); else if (k == T::KeyUp || k == T::SystemKeyUp) Key(a.VirtualKey(), a.KeyStatus(), false); });
        w.PointerMoved([this](CoreWindow const& s, PointerEventArgs const& a) { Mouse(s, a.CurrentPoint()); }); w.PointerPressed([this](CoreWindow const& s, PointerEventArgs const& a) { Mouse(s, a.CurrentPoint()); }); w.PointerReleased([this](CoreWindow const& s, PointerEventArgs const& a) { Mouse(s, a.CurrentPoint()); });
        w.PointerWheelChanged([](auto&&, PointerEventArgs const& a) { auto q = a.CurrentPoint().Properties(); if (g_mode == Playing && !q.IsHorizontalMouseWheel()) rx::mouse_wheel(q.MouseWheelDelta() / 120.0f); });
        w.Activated([](auto&&, WindowActivatedEventArgs const& a) { if (a.WindowActivationState() == CoreWindowActivationState::Deactivated) rx::release_keys(); });
        try { winrt::Windows::Devices::Input::MouseDevice::GetForCurrentView().MouseMoved([this](auto&&, winrt::Windows::Devices::Input::MouseEventArgs const& a) { if (g_mode != Playing) return; if (!moves) { moves = true; g_log.add(L"[INFO] The mouse reports its movement"); } auto d = a.MouseDelta(); rx::mouse_move(float(d.X), float(d.Y)); }); }
        catch (hresult_error const& e) { g_log.add(L"[INFO] No mouse movement offered: " + hex(e.code())); }
    }
    void DropGraphics() { picture = nullptr; d2d->SetTarget(nullptr); brush = nullptr; font = nullptr; d2d = nullptr; sc = nullptr; ctx->ClearState(); ctx->Flush(); ctx = nullptr; dev = nullptr; }
    static rx_input ReadPad() {
        rx_input in{}; auto pads = Gamepad::Gamepads(); if (!pads.Size()) return in; auto r = pads.GetAt(0).GetCurrentReading(); in.pad = 1; auto has = [&](GamepadButtons b) { return (r.Buttons & b) == b; };
            const std::pair<GamepadButtons, unsigned> map[] = {{GamepadButtons::A, RXB_A}, {GamepadButtons::B, RXB_B}, {GamepadButtons::X, RXB_X}, {GamepadButtons::Y, RXB_Y}, {GamepadButtons::LeftShoulder, RXB_LB}, {GamepadButtons::RightShoulder, RXB_RB}, {GamepadButtons::View, RXB_VIEW}, {GamepadButtons::Menu, RXB_MENU},
                {GamepadButtons::LeftThumbstick, RXB_LS}, {GamepadButtons::RightThumbstick, RXB_RS}, {GamepadButtons::DPadUp, RXB_UP}, {GamepadButtons::DPadDown, RXB_DOWN}, {GamepadButtons::DPadLeft, RXB_LEFT}, {GamepadButtons::DPadRight, RXB_RIGHT}};
            for (auto& m : map) if (has(m.first)) in.buttons |= m.second;
            in.lx = float(r.LeftThumbstickX); in.ly = float(r.LeftThumbstickY); in.rx = float(r.RightThumbstickX); in.ry = float(r.RightThumbstickY); /* dead zones: android/pad.cpp */ in.lt = float(r.LeftTrigger); in.rt = float(r.RightTrigger);
        return in;
    }
    // ---- controller setup: android/pad.h draws and decides, this shows it ----
    void OpenSetup(bool play) { memset(static_cast<void*>(&g_seen), 0, sizeof g_seen); g_play = play; setup = std::make_unique<rx::PadScreen>(); setupAt = GetTickCount64(); g_log.add(L"[INFO] Controller setup"); Spawn(PadThread); }
    void Setup() {
        const auto now = GetTickCount64(); const double dt = (std::min)(.1, double(now - setupAt) / 1000); setupAt = now; const rx_input in = ReadPad(); rx::set_input(in); const int key = menuKey; menuKey = 0; const int r = key == 4 ? setup->leave() : setup->feed(in, g_seen, dt);
        if (setup->save_now) { setup->save_now = false; const bool ok = rx::pad_save(g_padFile); int other = 0; for (int i = 0; i < rx::PAD_KEYS; ++i) other += rx::pad.map[i] != i; wchar_t b[200]; swprintf_s(b, L"%s Controller settings: dead zones %.0f%% and %.0f%%, middles %.2f %.2f and %.2f %.2f, %d buttons changed", ok ? L"[INFO]" : L"[FAIL] Not saved.", rx::pad.dead[0] * 100, rx::pad.dead[1] * 100, rx::pad.centre[0][0], rx::pad.centre[0][1], rx::pad.centre[1][0], rx::pad.centre[1][1], other); g_log.add(b); }
        if (r != rx::PadScreen::Open) { setup.reset(); rx::set_input(rx_input{}); g_seen.stop = 1; return; }
        const auto& px = setup->draw(); const uint32_t w = rx::PadScreen::W, h = rx::PadScreen::H; turned.resize(size_t(w) * h); for (size_t i = 0; i < turned.size(); ++i) turned[i] = 0xFF000000u | px[i * 4] << 16 | px[i * 4 + 1] << 8 | px[i * 4 + 2];
        if (!picture) { D2D1_BITMAP_PROPERTIES1 bp{{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}, 96, 96, D2D1_BITMAP_OPTIONS_NONE, nullptr}; check_hresult(d2d->CreateBitmap(D2D1_SIZE_U{w, h}, nullptr, 0, &bp, picture.put())); } check_hresult(picture->CopyFromMemory(nullptr, turned.data(), w * 4));
        d2d->BeginDraw(); d2d->DrawBitmap(picture.get(), D2D1_RECT_F{0, 0, 1920, 1080}, 1, D2D1_BITMAP_INTERPOLATION_MODE_LINEAR); check_hresult(d2d->EndDraw()); check_hresult(sc->Present(1, 0));
    }
    // While Rokori has the window: run its window jobs and pass on the controller and typing.
    void PlayTick(CoreWindow const& w) {
        { std::function<void()> j; { winrt::slim_lock_guard l(g_jobLock); j = std::move(g_job); g_job = nullptr; } if (j) { j(); SetEvent(g_jobDone); } }
        static bool shown = false; if (bool want = g_keyboard; want != shown) { shown = want; try { auto pane = winrt::Windows::UI::ViewManagement::InputPane::GetForCurrentView(); bool r = want ? pane.TryShow() : pane.TryHide(); if (want) g_log.add(std::wstring(L"[INFO] On-screen keyboard ") + (r ? L"opened" : L"refused")); } catch (hresult_error const& e) { g_log.add(L"[INFO] On-screen keyboard " + hex(e.code())); } }
        rx_input in = ReadPad();
        if (in.pad) {
            static rx::Hold hold; static LARGE_INTEGER hz; if (!hz.QuadPart) QueryPerformanceFrequency(&hz); LARGE_INTEGER t; QueryPerformanceCounter(&t);
            switch (hold.step(in.buttons, double(t.QuadPart) / double(hz.QuadPart))) { case rx::Hold::Counter: rxgl::counter(!rxgl::counter()); break; case rx::Hold::Leave: Leave(); break; default: break; }
        }
        const auto n = (std::min)(typed.size(), sizeof in.text); memcpy(in.text, typed.data(), n); in.typed = int(n); typed.clear(); rx::set_input(in); (void)w;
    }
    std::string typed;
    void CreateGraphics(CoreWindow const& w) {
        check_hresult(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
                                        nullptr, 0, D3D11_SDK_VERSION, dev.put(), nullptr, ctx.put()));
        auto dx = dev.as<IDXGIDevice1>();
        com_ptr<IDXGIAdapter> ad; check_hresult(dx->GetAdapter(ad.put()));
        com_ptr<IDXGIFactory2> fac; check_hresult(ad->GetParent(__uuidof(IDXGIFactory2), fac.put_void()));
        DXGI_SWAP_CHAIN_DESC1 d{}; d.Width = 1920; d.Height = 1080; d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT; d.BufferCount = 2; d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
        check_hresult(fac->CreateSwapChainForCoreWindow(dev.get(), static_cast<::IUnknown*>(winrt::get_abi(w)), &d, nullptr, sc.put()));
        com_ptr<ID2D1Factory1> f; D2D1_FACTORY_OPTIONS o{};
        check_hresult(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &o, f.put_void()));
        com_ptr<ID2D1Device> dd; check_hresult(f->CreateDevice(dx.get(), dd.put()));
        check_hresult(dd->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, d2d.put()));
        com_ptr<IDXGISurface> surf; check_hresult(sc->GetBuffer(0, __uuidof(IDXGISurface), surf.put_void()));
        D2D1_BITMAP_PROPERTIES1 bp{{DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE}, 96, 96,
                                   D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, nullptr};
        com_ptr<ID2D1Bitmap1> bmp; check_hresult(d2d->CreateBitmapFromDxgiSurface(surf.get(), &bp, bmp.put()));
        d2d->SetTarget(bmp.get());
        D2D1_COLOR_F white{1, 1, 1, 1};
        check_hresult(d2d->CreateSolidColorBrush(white, brush.put()));
        com_ptr<IDWriteFactory> dw;
        check_hresult(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<::IUnknown**>(dw.put_void())));
        check_hresult(dw->CreateTextFormat(L"Segoe UI", nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                           DWRITE_FONT_STRETCH_NORMAL, 28, L"en-us", font.put()));
        DXGI_ADAPTER_DESC ds; if (SUCCEEDED(ad->GetDesc(&ds))) g_log.add(L"[INFO] GPU " + std::wstring(ds.Description));
    }
    void Text(std::wstring const& s, float x, float y, D2D1_COLOR_F c) {
        brush->SetColor(c);
        d2d->DrawText(s.c_str(), (UINT32)s.size(), font.get(), D2D1_RECT_F{x, y, 1860, 1040}, brush.get());
    }
    // A window can have one swap chain, so ours is let go while ANGLE draws, then made again.
    void GraphicsTest() {
        auto w = CoreWindow::GetForCurrentThread(); g_log.add(L"[INFO] Graphics test started");
        DropGraphics();
        const bool ok = RunGlesTest(winrt::get_abi(w), [] { CoreWindow::GetForCurrentThread().Dispatcher().ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent); }, Say);
        g_log.add(ok ? L"[PASS] Graphics test finished" : L"[FAIL] Graphics test finished with failures"); CreateGraphics(w);
    }
    void Input(GamepadReading const& r) {
        auto hit = [&](GamepadButtons b) { return (r.Buttons & b) == b && (prev & b) != b; };
        const int key = menuKey; menuKey = 0;
        const bool yes = hit(GamepadButtons::A) || key == 3, no = hit(GamepadButtons::B) || key == 4;
        if (g_ask == 1 && (yes || no)) { g_ask = yes ? 2 : 3; prev = r.Buttons; return; } if (g_fetching && no && versions::have()) g_skip = true;
        if (hit(GamepadButtons::DPadDown) || key == 1) sel = (sel + 1) % 8;
        if (hit(GamepadButtons::DPadUp) || key == 2) sel = (sel + 7) % 8;
        if (yes) {
            if (sel == 1 && !g_loading.exchange(true)) OpenSetup(false);
            if (sel == 2 && !g_loading) ChangeWay();
            if (sel == 3 && !g_loading) versions::swap();
            if (sel == 4) ProbeNetwork();
            if (sel == 5 && !g_loading.exchange(true)) Spawn(SoundThread);
            if (sel == 0 && !g_loading.exchange(true)) { if (!rx::pad.set && Gamepad::Gamepads().Size()) OpenSetup(true); else Spawn(EngineThread); } // the setup comes once, before the first start
            if (sel == 6) GraphicsTest();
            if (sel == 7) CoreApplication::Exit();
        }
        prev = r.Buttons;
    }
    void Run() {
        g_packageDir = Package::Current().InstalledLocation().Path();
        g_localDir = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path();
        const auto report = g_localDir + L"\\report.txt"; MoveFileExW(report.c_str(), (g_localDir + L"\\report-previous.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        g_log.file = CreateFile2(report.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        g_log.add(L"[INFO] Rokori-Xbox 1.0.6"); g_log.open_rows(report); rx::note = [](int i, const char* s) { g_log.row(i, s); };
        g_memory = winrt::Windows::System::MemoryManager::AppMemoryUsageLimit();
        ProbeMemory(); ProbeJit(); ProbeD3D12(); ProbeCores();
        g_jobDone = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); g_released = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
        g_regReady = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
        OpenVersions(); LoadWay(); Spawn(StartupTests); if (const int next = versions::take_next()) { g_updateNow = next == 1; g_playOnly = next == 2; if (!g_loading.exchange(true)) Spawn(EngineThread); }
        LARGE_INTEGER fq, last, now; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&last);
        double acc = 0, worst = 0, showFps = 0, showWorst = 0; int n = 0;
        std::wstring items[] = {L"Start Rokori", L"Controller setup", L"", L"", L"Network probe", L"Sound and microphone test", L"Graphics test (15 seconds)", L"Exit"};
        auto win = CoreWindow::GetForCurrentThread(); auto disp = win.Dispatcher(); g_window = winrt::get_abi(win); g_dispatcher = disp; rx::activate_audio = OpenAudio; rx::has_microphone = HasMicrophone; rx::microphone_access = MicrophoneAccess; rx::font_dir = g_packageDir + L"\\fonts"; g_padFile = g_localDir + L"\\controller.txt"; if (rx::pad_load(g_padFile)) g_log.add(L"[INFO] Controller settings loaded");
        try { if (auto h = winrt::Windows::Graphics::Display::Core::HdmiDisplayInformation::GetForCurrentView()) { auto m = h.GetCurrentDisplayMode(); if (m.RefreshRate() > 20 && m.RefreshRate() < 250) { g_refreshes = (std::max)(1, int(m.RefreshRate() / 60 + .5)); rx::refresh_rate = float(m.RefreshRate() / g_refreshes); } g_log.add(L"[INFO] Screen " + std::to_wstring(m.ResolutionWidthInRawPixels()) + L"x" + std::to_wstring(m.ResolutionHeightInRawPixels()) + L" at " + std::to_wstring(m.RefreshRate()) + L" Hz"); } } catch (hresult_error const& e) { g_log.add(L"[INFO] Screen rate unknown, 60 Hz assumed " + hex(e.code())); }
        while (!closed) {
            if (g_mode == HandOver) { DropGraphics(); g_mode = Playing; win.PointerCursor(nullptr); SetEvent(g_released); g_log.playing = true; }
            if (g_mode == Playing) { disp.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent); PlayTick(win); ShortRest(); QueryPerformanceCounter(&last); continue; }
            if (g_mode == Failed) { g_mode = Menu; g_log.playing = false; win.PointerCursor(CoreCursor(CoreCursorType::Arrow, 0)); CreateGraphics(win); }
            if (!visible) { disp.ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending); QueryPerformanceCounter(&last); continue; }
            disp.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            GamepadReading r{}; auto pads = Gamepad::Gamepads(); bool pad = pads.Size() > 0;
            if (pad) r = pads.GetAt(0).GetCurrentReading(); if (setup) { Setup(); prev = r.Buttons; QueryPerformanceCounter(&last); continue; } Input(r); if (setup) continue;
            QueryPerformanceCounter(&now);
            double ms = 1000.0 * (now.QuadPart - last.QuadPart) / fq.QuadPart; last = now;
            acc += ms; worst = (std::max)(worst, ms);
            if (++n == 60) { showFps = 60000.0 / acc; showWorst = worst; acc = worst = 0; n = 0; }
            d2d->BeginDraw();
            D2D1_COLOR_F bg{0.05f, 0.06f, 0.09f, 1};
            d2d->Clear(bg);
            Text(L"Rokori-Xbox prototype. Hold View + Menu while playing: 1 second for the frame counter, 3 seconds to leave", 60, 40, {1, 1, 1, 1});
            wchar_t b[256]; swprintf_s(b, L"Shell %.1f FPS, worst frame %.1f ms   Pad %s   LX %.2f LY %.2f RX %.2f RY %.2f", showFps, showWorst,
                                       pad ? L"connected" : L"none", r.LeftThumbstickX, r.LeftThumbstickY, r.RightThumbstickX, r.RightThumbstickY);
            Text(b, 60, 90, {0.6f, 0.8f, 1, 1});
            { const auto a = versions::name(), o = versions::other(); items[2] = g_oldWay ? L"Graphics: the old way, Direct3D 11. Press A for DirectX 12" : L"Graphics: DirectX 12. Press A for the old way"; items[3] = L"Rokori version " + (a.empty() ? L"none yet, it is downloaded at the first start" : std::wstring(a.begin(), a.end())) + (o.empty() ? L"" : L". Press A to change to " + std::wstring(o.begin(), o.end())); }
            for (int i = 0; i < 8; ++i)
                Text((i == sel ? L"> " : L"   ") + items[i], 60, 140.0f + 40 * i, i == sel ? D2D1_COLOR_F{0.4f, 1, 0.5f, 1} : D2D1_COLOR_F{0.8f, 0.8f, 0.8f, 1});
            auto all = g_log.get(); for (size_t lines = std::count(all.begin(), all.end(), L'\n'); lines > 15; --lines) all.erase(0, all.find(L'\n') + 1);
            Text(all, 60, 470, {0.9f, 0.9f, 0.9f, 1});
            if (g_ask == 1 || g_fetching) { // over the rest
                brush->SetColor({0.11f, 0.11f, 0.13f, 1}); d2d->FillRectangle(D2D1_RECT_F{340, 320, 1580, 760}, brush.get()); const auto left = g_askUntil > GetTickCount64() ? (g_askUntil - GetTickCount64()) / 1000 + 1 : 0; const uint64_t got = g_got, all = g_all;
                if (g_ask == 1) { Text(L"Update coming!", 400, 370, {1, 1, 1, 1}); Text(L"Rokori has a new version.", 400, 430, {0.84f, 0.84f, 0.87f, 1}); Text(L"It updates by itself in " + std::to_wstring(left) + L" seconds.", 400, 480, {0.54f, 0.7f, 1, 1}); Text(L"A   Update now          B   Later, play the version you have", 400, 670, {0.8f, 0.8f, 0.8f, 1}); }
                else { Text(versions::have() ? L"Updating Rokori" : L"Downloading Rokori", 400, 370, {1, 1, 1, 1}); Text(std::to_wstring(got >> 20) + L" of " + (all ? std::to_wstring(all >> 20) : L"?") + L" MB", 400, 430, {0.84f, 0.84f, 0.87f, 1}); brush->SetColor({0.25f, 0.25f, 0.3f, 1}); d2d->FillRectangle(D2D1_RECT_F{400, 520, 1520, 544}, brush.get()); brush->SetColor({0.4f, 1, 0.5f, 1}); if (all) d2d->FillRectangle(D2D1_RECT_F{400, 520, 400 + 1120 * float(double(got) / double(all)), 544}, brush.get()); if (versions::have()) Text(L"B   Stop, play the version you have", 400, 670, {0.8f, 0.8f, 0.8f, 1}); }
            }
            check_hresult(d2d->EndDraw());
            check_hresult(sc->Present(1, 0));
        }
    }
};

int __stdcall wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    PrepareAndroid();
    init_apartment();
    CoreApplication::Run(make<App>());
    return 0;
}
