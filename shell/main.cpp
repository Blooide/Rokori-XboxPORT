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
    HANDLE file = INVALID_HANDLE_VALUE; // written line by line, so a crash still leaves the last step on disk
    void add(std::wstring const& s) {
        winrt::slim_lock_guard l(m); text += s + L"\n";
        if (file != INVALID_HANDLE_VALUE) { auto u = winrt::to_string(s) + "\r\n"; DWORD n; WriteFile(file, u.data(), (DWORD)u.size(), &n, nullptr); FlushFileBuffers(file); }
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
static std::wstring g_padFile;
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
        static H::HttpClient c = [] { H::Filters::HttpBaseProtocolFilter f; f.CacheControl().ReadBehavior(H::Filters::HttpCacheReadBehavior::NoCache); f.CacheControl().WriteBehavior(H::Filters::HttpCacheWriteBehavior::NoCache); f.AllowUI(false); H::HttpClient x(f); x.DefaultRequestHeaders().UserAgent().TryParseAdd(L"Rokori-Xbox/0.9.1"); return x; }();
        auto op = c.GetAsync(Uri(to_hstring(url))); if (op.wait_for(std::chrono::seconds(15)) != AsyncStatus::Completed) { op.Cancel(); return false; }
        auto r = op.GetResults(); status = int(r.StatusCode()); auto b = r.Content().ReadAsBufferAsync().get(); body.assign(reinterpret_cast<const char*>(b.data()), b.Length()); return true;
    } catch (hresult_error const&) { return false; }
}
static DWORD WINAPI EngineThread(void*) {
    init_apartment(); WaitForSingleObject(g_regReady, INFINITE); if (!g_regOk) { g_loading = false; return 0; }
    const auto apk = g_localDir + L"\\Rokori.apk"; bool ok = GetFileAttributesW(apk.c_str()) != INVALID_FILE_ATTRIBUTES;
    if (!ok) { g_log.add(L"[INFO] Downloading Rokori's official app from setup.rokori.com (316 MB, once)"); ok = Download(L"https://setup.rokori.com/Rokori.apk", apk, true); }
    if (ok) {
        CreateDirectoryW((g_localDir + L"\\android").c_str(), nullptr); CreateDirectoryW((g_localDir + L"\\android\\data").c_str(), nullptr); g_log.add(L"[INFO] Getting Rokori's settings");
        Download(L"https://clientsettingscdn.rokori.com/v2/settings/application/AndroidApp", g_localDir + L"\\android\\data\\client_settings.json", false);
        rx::on_keyboard = [](bool on) { g_keyboard = on; }; rx::http_get = HttpGet; rx::secret_save = SecretSave; for (int i = 0; i < RXS_COUNT; ++i) SecretLoad(i);
        RokoriHost h{g_packageDir, g_localDir, g_window, 1920, 1080, OnWindowThread, ReleaseWindow, nullptr}; RunRokori(h, g_reg, Say); if (g_mode != Menu) g_mode = Failed;
    }
    g_loading = false; return 0;
}
static DWORD WINAPI SoundThread(void*) { init_apartment(); WaitForSingleObject(g_regReady, INFINITE); if (g_regOk) RunSoundTest(g_packageDir, g_reg, Say); g_loading = false; return 0; }
static void Spawn(LPTHREAD_START_ROUTINE f) { if (HANDLE h = CreateThread(nullptr, 0, f, nullptr, 0, nullptr)) CloseHandle(h); }

// About 2 ms, precisely: Sleep would last a whole system tick, and a stick that is read unevenly makes the camera stutter at any frame rate.
static void ShortRest() { static HANDLE t = CreateWaitableTimerExW(nullptr, nullptr, 2 /* high resolution */, TIMER_ALL_ACCESS); LARGE_INTEGER due; due.QuadPart = -20000; if (t && SetWaitableTimerEx(t, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(t, 20); else Sleep(2); }
struct App : implements<App, IFrameworkViewSource, IFrameworkView> {
    com_ptr<ID3D11Device> dev; com_ptr<ID3D11DeviceContext> ctx; com_ptr<IDXGISwapChain1> sc;
    com_ptr<ID2D1DeviceContext> d2d; com_ptr<IDWriteTextFormat> font; com_ptr<ID2D1SolidColorBrush> brush;
    bool visible = true, closed = false; int sel = 0; GamepadButtons prev{};

    IFrameworkView CreateView() { return *this; }
    void Initialize(CoreApplicationView const& v) {
        v.Activated([](auto&&, auto&&) { CoreWindow::GetForCurrentThread().Activate(); });
        CoreApplication::Suspending([this](auto&&, auto&&) {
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
        CreateGraphics(w);
    }
    void DropGraphics() { d2d->SetTarget(nullptr); brush = nullptr; font = nullptr; d2d = nullptr; sc = nullptr; ctx->ClearState(); ctx->Flush(); ctx = nullptr; dev = nullptr; }
    // While Rokori has the window: run its window jobs and pass on the controller and typing.
    void PlayTick(CoreWindow const& w) {
        { std::function<void()> j; { winrt::slim_lock_guard l(g_jobLock); j = std::move(g_job); g_job = nullptr; } if (j) { j(); SetEvent(g_jobDone); } }
        static bool shown = false; if (bool want = g_keyboard; want != shown) { shown = want; try { auto pane = winrt::Windows::UI::ViewManagement::InputPane::GetForCurrentView(); bool r = want ? pane.TryShow() : pane.TryHide(); if (want) g_log.add(std::wstring(L"[INFO] On-screen keyboard ") + (r ? L"opened" : L"refused")); } catch (hresult_error const& e) { g_log.add(L"[INFO] On-screen keyboard " + hex(e.code())); } }
        rx_input in{}; auto pads = Gamepad::Gamepads();
        if (pads.Size()) {
            auto r = pads.GetAt(0).GetCurrentReading(); in.pad = 1; auto has = [&](GamepadButtons b) { return (r.Buttons & b) == b; };
            const std::pair<GamepadButtons, unsigned> map[] = {{GamepadButtons::A, RXB_A}, {GamepadButtons::B, RXB_B}, {GamepadButtons::X, RXB_X}, {GamepadButtons::Y, RXB_Y}, {GamepadButtons::LeftShoulder, RXB_LB}, {GamepadButtons::RightShoulder, RXB_RB}, {GamepadButtons::View, RXB_VIEW}, {GamepadButtons::Menu, RXB_MENU},
                {GamepadButtons::LeftThumbstick, RXB_LS}, {GamepadButtons::RightThumbstick, RXB_RS}, {GamepadButtons::DPadUp, RXB_UP}, {GamepadButtons::DPadDown, RXB_DOWN}, {GamepadButtons::DPadLeft, RXB_LEFT}, {GamepadButtons::DPadRight, RXB_RIGHT}};
            for (auto& m : map) if (has(m.first)) in.buttons |= m.second;
            in.lx = float(r.LeftThumbstickX); in.ly = float(r.LeftThumbstickY); in.rx = float(r.RightThumbstickX); in.ry = float(r.RightThumbstickY); /* dead zones: android/pad.cpp */ in.lt = float(r.LeftTrigger); in.rt = float(r.RightTrigger);
            static ULONGLONG held = 0; if ((in.buttons & (RXB_VIEW | RXB_MENU)) != (RXB_VIEW | RXB_MENU)) held = 0; else if (!held) held = GetTickCount64(); else if (GetTickCount64() - held > 2000) CoreApplication::Exit(); // View + Menu for two seconds leaves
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
        if (hit(GamepadButtons::DPadDown)) sel = (sel + 1) % 5;
        if (hit(GamepadButtons::DPadUp)) sel = (sel + 4) % 5;
        if (hit(GamepadButtons::A)) {
            if (sel == 1) ProbeNetwork();
            if (sel == 2 && !g_loading.exchange(true)) Spawn(SoundThread);
            if (sel == 0 && !g_loading.exchange(true)) Spawn(EngineThread);
            if (sel == 3) GraphicsTest();
            if (sel == 4) CoreApplication::Exit();
        }
        prev = r.Buttons;
    }
    void Run() {
        g_packageDir = Package::Current().InstalledLocation().Path();
        g_localDir = winrt::Windows::Storage::ApplicationData::Current().LocalFolder().Path();
        const auto report = g_localDir + L"\\report.txt"; MoveFileExW(report.c_str(), (g_localDir + L"\\report-previous.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
        g_log.file = CreateFile2(report.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, CREATE_ALWAYS, nullptr);
        g_log.add(L"[INFO] Rokori-Xbox 0.9.1"); g_log.open_rows(report); rx::note = [](int i, const char* s) { g_log.row(i, s); };
        g_memory = winrt::Windows::System::MemoryManager::AppMemoryUsageLimit();
        ProbeMemory(); ProbeJit(); ProbeD3D12();
        g_jobDone = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS); g_released = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
        g_regReady = CreateEventExW(nullptr, nullptr, CREATE_EVENT_MANUAL_RESET, EVENT_ALL_ACCESS);
        Spawn(StartupTests);
        LARGE_INTEGER fq, last, now; QueryPerformanceFrequency(&fq); QueryPerformanceCounter(&last);
        double acc = 0, worst = 0, showFps = 0, showWorst = 0; int n = 0;
        const wchar_t* items[] = {L"Start Rokori", L"Network probe", L"Sound and microphone test", L"Graphics test (15 seconds)", L"Exit"};
        auto win = CoreWindow::GetForCurrentThread(); auto disp = win.Dispatcher(); g_window = winrt::get_abi(win); g_dispatcher = disp; rx::activate_audio = OpenAudio; rx::has_microphone = HasMicrophone; rx::microphone_access = MicrophoneAccess; rx::font_dir = g_packageDir + L"\\fonts"; g_padFile = g_localDir + L"\\controller.txt"; if (rx::pad_load(g_padFile)) g_log.add(L"[INFO] Controller settings loaded");
        try { if (auto h = winrt::Windows::Graphics::Display::Core::HdmiDisplayInformation::GetForCurrentView()) { auto m = h.GetCurrentDisplayMode(); if (m.RefreshRate() > 20 && m.RefreshRate() < 250) rx::refresh_rate = float(m.RefreshRate()); g_log.add(L"[INFO] Screen " + std::to_wstring(m.ResolutionWidthInRawPixels()) + L"x" + std::to_wstring(m.ResolutionHeightInRawPixels()) + L" at " + std::to_wstring(m.RefreshRate()) + L" Hz"); } } catch (hresult_error const& e) { g_log.add(L"[INFO] Screen rate unknown, 60 Hz assumed " + hex(e.code())); }
        while (!closed) {
            if (g_mode == HandOver) { DropGraphics(); g_mode = Playing; SetEvent(g_released); }
            if (g_mode == Playing) { disp.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent); PlayTick(win); ShortRest(); QueryPerformanceCounter(&last); continue; }
            if (g_mode == Failed) { g_mode = Menu; CreateGraphics(win); }
            if (!visible) { disp.ProcessEvents(CoreProcessEventsOption::ProcessOneAndAllPending); QueryPerformanceCounter(&last); continue; }
            disp.ProcessEvents(CoreProcessEventsOption::ProcessAllIfPresent);
            GamepadReading r{}; auto pads = Gamepad::Gamepads(); bool pad = pads.Size() > 0;
            if (pad) { r = pads.GetAt(0).GetCurrentReading(); Input(r); }
            QueryPerformanceCounter(&now);
            double ms = 1000.0 * (now.QuadPart - last.QuadPart) / fq.QuadPart; last = now;
            acc += ms; worst = (std::max)(worst, ms);
            if (++n == 60) { showFps = 60000.0 / acc; showWorst = worst; acc = worst = 0; n = 0; }
            d2d->BeginDraw();
            D2D1_COLOR_F bg{0.05f, 0.06f, 0.09f, 1};
            d2d->Clear(bg);
            Text(L"Rokori-Xbox prototype. Choose Start Rokori. To leave Rokori, hold View + Menu for two seconds", 60, 40, {1, 1, 1, 1});
            wchar_t b[256]; swprintf_s(b, L"Shell %.1f FPS, worst frame %.1f ms   Pad %s   LX %.2f LY %.2f RX %.2f RY %.2f", showFps, showWorst,
                                       pad ? L"connected" : L"none", r.LeftThumbstickX, r.LeftThumbstickY, r.RightThumbstickX, r.RightThumbstickY);
            Text(b, 60, 90, {0.6f, 0.8f, 1, 1});
            for (int i = 0; i < 5; ++i)
                Text((i == sel ? L"> " : L"   ") + std::wstring(items[i]), 60, 160.0f + 45 * i, i == sel ? D2D1_COLOR_F{0.4f, 1, 0.5f, 1} : D2D1_COLOR_F{0.8f, 0.8f, 0.8f, 1});
            auto all = g_log.get(); for (size_t lines = std::count(all.begin(), all.end(), L'\n'); lines > 16; --lines) all.erase(0, all.find(L'\n') + 1);
            Text(all, 60, 440, {0.9f, 0.9f, 0.9f, 1});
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
