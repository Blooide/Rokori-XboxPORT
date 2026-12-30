// Windows test of the Android layer. Usage: host_test rxlibc.so libc_test.so [libroblox.so [rxjava.so]]
#include "../android/kernel.h"
#include "../android/keys.h"
#include "../android/cores.h"
#include "../android/gl.h"
#include "../android/apk.h"
#include <winsock2.h>
#include <windows.h>
#include <audioclient.h>
#include "../android/audio.h"
#include "../android/page.h"
#include <cstdio>
#include <cstring>
#include <memory>
#include <vector>
static void log_line(std::string const& s);
static volatile bool g_landed, g_shot;
static elf::Image* g_java; // loaded once, as in the app
// Presses RX_KEYS once the landing page is up, or Home for a saved sign-in: D U L R A B X Y, W S H J push the left stick up, down, left, right, '_' waits a second, '?' asks the permission questions, 'G' makes a game session and 'Q' leaves it, 'O' reports a sign-out, small letters and digits type, '!' saves a picture.
static DWORD WINAPI keys(void*) {
    char sc[4000] = ""; GetEnvironmentVariableA("RX_KEYS", sc, sizeof sc); while (!g_landed) Sleep(100); rx_input in{}; in.pad = 1; rx::set_input(in); Sleep(1500);
    for (char* p = sc; *p; ++p) {
        if (*p == '(') { // keyboard and mouse: (at 640 360) (by 10 0) (b 0) a click, (b 1 1) down, (b 1 0) up, (w 1) wheel, (k 17) a key, (k 17 1) down, (k 17 0) up: PC scan codes, 256 more for the later keys; (move 100) that many small moves; (c) the frame counter; (z) lets go of all
            char w[8] = ""; int a = 0, b = 0; const int got = sscanf(p + 1, "%7[a-z] %d %d", w, &a, &b); const std::string k = w; if (k == "at") rx::mouse_at(float(a), float(b)); else if (k == "by") rx::mouse_move(float(a), float(b)); else if (k == "w") rx::mouse_wheel(float(a)); else if (k == "c") rxgl::counter(!rxgl::counter()); else if (k == "z") rx::release_keys();
            else if (k == "ask") log_line(std::string("asked about an update: ") + (rx::ask_update() ? "yes" : "no")); else if (k == "app") { if (g_java) rx::run([=] { reinterpret_cast<void(SYSV*)(int)>(g_java->find("rxj_test_app"))(a); }); } else if (k == "busy") SetEnvironmentVariableA("RX_BUSYTEST", std::to_string(a).c_str()); /* how busy the scripts pretend to be from now on */ else if (k == "say") rx::say_next("Update coming!", "Closing Rokori for the update..."); else if (k == "leave") { const auto t = GetTickCount64(); const int r = rx::leave_game(3000); log_line("left: " + std::to_string(r) + " after " + std::to_string(GetTickCount64() - t) + " ms"); } else if (k == "tell") log_line("answer " + std::to_string(rx::update_answer()) + (rx::asking_update() ? ", the card is up" : ", no card")); // the card about an update
            else if (k == "hold") { in.buttons = a == 1 ? RXB_A : a == 2 ? RXB_B : 0; for (int i = 0; i < b; i += 8) { rx::set_input(in); Sleep(8); } in.buttons = 0; } // as the app does: told again and again
            else if (k == "move") for (int i = 0; i < a; ++i) { rx::mouse_move(i % 100 < 50 ? 4.0f : -4.0f, 0); Sleep(8); } else if (k == "b" || k == "k") for (int d = got == 3 ? b : 1, e = got == 3 ? b : 0; d >= e; --d) { if (k == "b") rx::mouse_button(a, d); else rx::key_event(unsigned(a & 255), a > 255, d); Sleep(90); }
            while (*p && *p != ')') ++p; if (!*p) break; Sleep(60); continue; }
        if (*p == '_') { Sleep(1000); continue; } if (*p == 'G' || *p == 'Q') { const long long place = *p == 'G' ? 1818 : 0; if (g_java) rx::run([=] { reinterpret_cast<void(SYSV*)(long long)>(g_java->find("rxj_test_game"))(place); }); continue; } if (*p == 'P' || *p == 'M' || *p == 'N') { const int what = *p == 'P' ? 0 : *p == 'M' ? 1 : 2; if (g_java) rx::run([=] { reinterpret_cast<void(SYSV*)(int)>(g_java->find("rxj_test_app"))(what); }); continue; } if (*p == 'O') { if (g_java) rx::run([] { reinterpret_cast<void(SYSV*)()>(g_java->find("rxj_test_sign_out"))(); }); continue; } if (*p == '?') { if (g_java) rx::run([] { reinterpret_cast<void(SYSV*)()>(g_java->find("rxj_ask_permissions"))(); }); continue; } if (*p == '!') { g_shot = true; for (int i = 0; g_shot && i < 40; ++i) Sleep(100); continue; }
        in.lx = *p == 'H' ? -1.0f : *p == 'J' ? 1.0f : 0; in.ly = *p == 'W' ? 1.0f : *p == 'S' ? -1.0f : 0; in.buttons = *p == 'A' ? RXB_A : *p == 'B' ? RXB_B : *p == 'X' ? RXB_X : *p == 'Y' ? RXB_Y : *p == 'D' ? RXB_DOWN : *p == 'U' ? RXB_UP : *p == 'L' ? RXB_LEFT : *p == 'R' ? RXB_RIGHT : 0; in.typed = 0;
        if (!in.buttons && !in.lx && !in.ly) { in.typed = 1; in.text[0] = *p == '~' ? 13 : *p == '<' ? 8 : *p; } rx::set_input(in); in.typed = 0; Sleep(in.lx || in.ly ? 250 : 120); in.buttons = 0; in.lx = in.ly = 0; rx::set_input(in); Sleep(400);
    } log_line("keys done"); return 0;
}
static void log_line(std::string const& s) { if (s.find("app ready: Landing") != s.npos || s.find("app ready: Home") != s.npos) g_landed = true; printf("%s\n", s.c_str()); fflush(stdout); }
static std::vector<uint8_t> slurp(const char* p) { std::vector<uint8_t> v; FILE* f = nullptr; if (!fopen_s(&f, p, "rb") && f) { fseek(f, 0, SEEK_END); v.resize(size_t(ftell(f))); fseek(f, 0, SEEK_SET); fread(v.data(), 1, v.size(), f); fclose(f); } return v; }
static void* find(const char* n) { void* p = rx::resolve(n); return p ? p : rxgl::resolve(n); }
static void frame(unsigned long long n) {
    if (n <= 3 || n % 60 == 0) log_line("frame " + std::to_string(n));
    static int shots; if (g_shot) { g_shot = false; if (++shots) { int w, h; std::string px; if (!rxgl::screenshot(w, h, px)) return; char name[40]; snprintf(name, sizeof name, "shot%02d.ppm", shots); FILE* f = nullptr; if (fopen_s(&f, name, "wb") || !f) return; fprintf(f, "P6 %d %d 255\n", w, h); for (int y = h - 1; y >= 0; --y) for (int x = 0; x < w; ++x) fwrite(px.data() + (size_t(y) * w + x) * 4, 1, 3, f); fclose(f); } }
}
static const GUID kEnumClass = {0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}}, kEnumIid = {0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}};
struct Device : IUnknown { virtual HRESULT __stdcall Activate(REFIID, DWORD, void*, void**) = 0; }; // hidden from apps by the headers, and only the test uses them
struct Devices : IUnknown { virtual HRESULT __stdcall EnumAudioEndpoints(int, DWORD, void**) = 0; virtual HRESULT __stdcall GetDefaultAudioEndpoint(int, int, Device**) = 0; };
static volatile bool g_gone; // RX_LOSEMIC: the microphone goes away for 2.5 seconds
static IAudioClient* open_device(bool mic, long& hr) { if (g_gone && mic) { hr = E_FAIL; return nullptr; } // desktop Windows' way to the default device; the app uses another
    Devices* e = nullptr; Device* d = nullptr; IAudioClient* c = nullptr; hr = CoCreateInstance(kEnumClass, nullptr, CLSCTX_ALL, kEnumIid, reinterpret_cast<void**>(&e)); if (FAILED(hr)) return nullptr;
    hr = e->GetDefaultAudioEndpoint(mic ? 1 : 0, 0, &d); if (SUCCEEDED(hr)) { hr = d->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&c)); d->Release(); } e->Release(); return c;
}
// View + Menu, and the way of keys and mouse to Android. No engine needed.
static void check_keys() {
    int bad = 0; auto must = [&](bool ok, const char* what) { if (!ok) { ++bad; log_line(std::string("FAIL keys: ") + what); } }; const unsigned V = RXB_VIEW, M = RXB_MENU, A = RXB_A;
    struct Step { double from; unsigned b; }; auto play = [](std::vector<Step> s, double end, std::vector<std::pair<double, int>>& did) { rx::Hold h; std::vector<std::pair<double, unsigned>> out; unsigned now = 0; size_t k = 0; for (double t = 10; t < 10 + end; t += .002) { while (k < s.size() && t >= 10 + s[k].from) now = s[k++].b; unsigned b = now; if (int r = h.step(b, t)) did.push_back({t - 10, r}); if (out.empty() || out.back().second != b) out.push_back({t - 10, b}); } return out; };
    std::vector<std::pair<double, int>> did; auto near_ = [](double a, double b) { return a > b - .01 && a < b + .01; };
    auto o = play({{.1, V}, {.15, V | M}, {1.5, V}, {1.6, 0}}, 3, did); must(did.size() == 1 && did[0].second == rx::Hold::Counter && near_(did[0].first, 1.15), "one second shows the counter, once"); must(o.size() == 1, "Rokori sees neither button of a hold");
    did.clear(); o = play({{.1, M}, {.2, V | M}, {5, 0}}, 6, did); must(did.size() == 2 && did[1].second == rx::Hold::Leave && near_(did[1].first, 3.2), "three seconds leave"); must(o.size() == 1, "nor of a long one");
    did.clear(); o = play({{.1, V | M}, {.9, 0}}, 2, did); must(did.empty() && o.size() == 1, "less than a second does nothing");
    did.clear(); o = play({{.1, M}, {.5, 0}}, 1, did); must(did.empty() && o.size() == 3 && near_(o[1].first, .22) && o[1].second == M && near_(o[2].first, .5), "Menu alone arrives, a moment later"); did.clear(); o = play({{.1, M}, {.16, 0}}, 1, did); must(o.size() == 3 && o[1].second == M && o[2].first - o[1].first > .05, "so does a short tap");
    did.clear(); o = play({{.1, A}, {.2, A | V | M}, {.4, A}, {.6, 0}}, 1, did); must(o.size() == 3 && o[1].second == A && near_(o[2].first, .6), "other buttons are left alone");
    rx_event e[64]; auto take = [&] { return rx::take_events(e, 64); }; take(); rx::key_event(0x11, false, true); rx::key_event(0x11, false, true); rx::key_event(0x48, true, true); rx::mouse_move(1, 2); rx::mouse_move(3, 4); rx::mouse_button(0, true); rx::mouse_move(5, 0); rx::key_event(0x11, false, false); rx::key_event(0x7F, false, true);
    int k = take(); must(k == 6 && e[0].a == 17 && e[0].b == 1 && e[1].a == 103 && e[2].kind == RXE_MOVE && e[2].x == 4 && e[2].y == 6 && e[3].kind == RXE_BUTTON && e[4].x == 5 && e[5].a == 17 && !e[5].b, "events keep their order, repeats are dropped, moves add up");
    rx::release_keys(); k = take(); must(k == 2 && e[0].a == 103 && !e[0].b && e[1].kind == RXE_BUTTON && !e[1].b, "losing the keyboard lets everything go"); if (!bad) log_line("PASS keys, mouse and the View + Menu hold");
}
#include "pad_test.h"
int main(int n, char** v) {
    rx::activate_audio = open_device; { char m[8] = ""; if (GetEnvironmentVariableA("RX_NOMIC", m, sizeof m)) rx::microphone_access = [](bool) { return -1; }; }
    for (int i = 0; i < RXS_COUNT; ++i) { auto s = slurp(i ? "test_storage.bin" : "test_secret.bin"); rx::secrets[i].assign(s.begin(), s.end()); } // plain, tests only: the app encrypts them
    rx::secret_save = [](int which, const std::string& s) { FILE* f = nullptr; if (fopen_s(&f, which ? "test_storage.bin" : "test_secret.bin", "wb") || !f) return false; const bool ok = fwrite(s.data(), 1, s.size(), f) == s.size(); return fclose(f) == 0 && ok; };
    if (GetEnvironmentVariableA("RX_WEB", nullptr, 0)) rx::http_get = [](const std::string& url, int& status, std::string& body) { // through tests/web_helper.py
        SOCKET s = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(18099); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); std::string r; char b[8192]; int k;
        if (!connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a)) { const std::string q = url + "\n"; send(s, q.data(), int(q.size()), 0); while ((k = recv(s, b, sizeof b, 0)) > 0) r.append(b, k); } closesocket(s);
        status = atoi(r.c_str()); const size_t e = r.find('\n'); body = e == r.npos ? "" : r.substr(e + 1); return status != 0; };
    if (GetEnvironmentVariableA("RX_LOSEMIC", nullptr, 0)) CloseHandle(CreateThread(nullptr, 0, [](void*) -> DWORD { Sleep(9000); g_gone = true; rx::lose_microphone = true; Sleep(2500); g_gone = false; return 0; }, nullptr, 0, nullptr));
    check_keys(); log_line(rx::use_all_cores());
    rx::prepare(log_line); int bad = 1;
    CloseHandle(CreateThread(nullptr, 0, [](void*) -> DWORD { char b[16] = ""; GetEnvironmentVariableA("RX_DUMP", b, sizeof b); Sleep(b[0] ? atoi(b) * 1000 : 200000); for (int i = 0; i < 4; ++i) { rx::dump_threads(); Sleep(700); } return 0; }, nullptr, 0, nullptr));
    CloseHandle(CreateThread(nullptr, 0, keys, nullptr, 0, nullptr));
    DWORD code = rx::run([&] {
        rx::Config c; c.root = L"rx_root"; c.log = log_line; c.memoryLimit = 5ull << 30; c.namesAreLocal = GetEnvironmentVariableW(L"RX_RELAY", nullptr, 0) != 0; std::string e; auto d = slurp(v[1]);
        if (!rx::start(c, d.data(), d.size(), e)) { log_line("FAIL start: " + e); return; }
        auto t = slurp(v[2]); auto& test = *new elf::Image; auto r = test.load(t.data(), t.size(), rx::resolve, rx::on_missing, c.reg);
        for (auto& m : r.missing) log_line("missing " + m);
        if (!r.ok) { log_line("FAIL load: " + r.error); return; }
        rx::publish(&test, "libc_test.so"); { char s[16], n[16]; if (GetEnvironmentVariableA("RX_NETDIFF", s, 16) && GetEnvironmentVariableA("RX_NETSTEPS", n, 16)) { reinterpret_cast<void(SYSV*)(int, int)>(test.find("t_diff"))(atoi(s), atoi(n)); return; } if (GetEnvironmentVariableA("RX_DEEP", n, 16)) { bad = reinterpret_cast<int(SYSV*)(int)>(test.find("t_memory"))(atoi(n)); return; } } bad = reinterpret_cast<int(SYSV*)()>(test.find("t_run"))(); log_line(std::to_string(bad) + " failures in the C library tests"); if (GetEnvironmentVariableA("RX_VOICETEST", nullptr, 0)) { rx::voice_patience = 500000000; auto voice = reinterpret_cast<int(SYSV*)(int)>(test.find("t_voice")); const int v = voice(0); rx::publish(&test, "libroblox.so"); const int w = voice(1), x = voice(1); log_line(v || w || x ? "FAIL voice " + std::to_string(v) + " " + std::to_string(w) + " " + std::to_string(x) : "PASS voice: the list is hidden from the engine for good, one game after another"); }
    });
    // Like the app, which starts Rokori on a second thread after the library checks have ended, and may run the sound test on another before that.
    for (int part = 0; part < 2; ++part)
    if (!code) code = rx::run([&] {
        std::string e; rx::Config c;
        char sec[8] = ""; GetEnvironmentVariableA("RX_SOUND", sec, sizeof sec); const int seconds = atoi(sec); if (part ? seconds && !strcmp(v[3], "x") : !seconds) return;
        if (!part && n > 4) { // sound only, without the engine
            auto j = slurp(v[4]); auto& java = *new elf::Image; auto s = java.load(j.data(), j.size(), rx::resolve, rx::on_missing, c.reg); for (auto& m : s.missing) log_line("java library misses " + m); if (!s.ok) { log_line("FAIL java library: " + s.error); return; }
            rx::publish(&java, "rxjava.so"); java.run_initializers(); g_java = &java; if (seconds == 6) { rx::font_dir = L"fonts"; bad += pad_test(java); return; } if (seconds == 7) { const int g = reinterpret_cast<int(SYSV*)(int)>(java.find("rxj_sound_stress"))(40); log_line(g == 40 ? "PASS sound opened and closed 40 times" : "FAIL sound stress"); return; } if (seconds == 9) { log_line("java library loaded early, no sound"); return; } if (seconds == 8) { // Rokori's storage: what an earlier start wrote must be there, and a deleted key must be gone
                auto get = reinterpret_cast<int(SYSV*)(long long, const char*, char*, size_t, int*, size_t*)>(java.find("cordial_local_storage_get")); auto set = reinterpret_cast<int(SYSV*)(long long, const char*, const char*, size_t)>(java.find("cordial_local_storage_set")); auto del = reinterpret_cast<int(SYSV*)(long long, const char*)>(java.find("cordial_local_storage_delete"));
                char b[64]; int found = 0; size_t len = 0; get(777, "probe", b, sizeof b, &found, &len); const bool same = found && len == 5 && !memcmp(b, "a\0b\nc", 5); int gone = 1; get(777, "deleted", b, sizeof b, &gone, &len); log_line(!found ? "storage: first start, nothing there" : same && !gone ? "PASS storage kept across starts" : "FAIL storage"); set(777, "deleted", "x", 1); set(777, "probe", "a\0b\nc", 5); del(777, "deleted"); Sleep(500); return; } const int r = reinterpret_cast<int(SYSV*)(int)>(java.find("rxj_sound_test"))(seconds); log_line(std::string(r & 1 ? "PASS" : "FAIL") + " sound out"); log_line(std::string(r & 2 ? "PASS" : "FAIL") + " microphone in"); log_line(std::string(r & 4 ? "FAIL" : "PASS") + " queued sound"); return;
        }
        if (n > 3 && !bad) {
            auto g = slurp(v[3]); rxgl::Config gc; gc.angle = LoadLibraryW(L"libGLESv2.dll"); gc.width = 1280; gc.height = 720; gc.log = log_line; { char h[4] = ""; gc.direct12 = GetEnvironmentVariableA("RX_DIRECT12", h, sizeof h) ? atoi(h) : -1; if (GetEnvironmentVariableA("RX_WINDOW", h, sizeof h)) gc.window = reinterpret_cast<void*>(1); } { char r[8] = ""; if (GetEnvironmentVariableA("RX_REFRESHES", r, sizeof r)) gc.refreshes = atoi(r); } gc.plain_buffers = GetEnvironmentVariableA("RX_PLAINMAP", nullptr, 0) != 0; { char h[4] = ""; if (GetEnvironmentVariableA("RX_AHEAD", h, sizeof h)) gc.head_start = atoi(h); if (GetEnvironmentVariableA("RX_STREAM", h, sizeof h)) gc.own_thread = atoi(h) != 0; if (GetEnvironmentVariableA("RX_DEEP", h, sizeof h)) gc.ahead = atoi(h); } gc.frame = frame; if (!rxgl::start(gc, e)) { log_line("FAIL graphics: " + e + " " + std::to_string(GetLastError())); bad = 1; return; }
            auto& eng = *new elf::Image; // never unloaded: its threads keep running
            auto q = eng.load(g.data(), g.size(), [](const char* n) { return rx::counted(n, find(n)); }, rx::on_missing, c.reg); g = {};
            if (!q.ok) { log_line("FAIL engine: " + q.error); bad = 1; return; }
            rx::publish(&eng, "libroblox.so"); log_line("engine base " + std::to_string((unsigned long long)eng.base())); log_line("engine loaded: " + std::to_string(q.resolved) + " of " + std::to_string(q.functions) + " imports found"); auto t0 = GetTickCount64();
            for (size_t i = 0; i < eng.initializer_count(); ++i) { rx::progress = (long long)i; eng.run_initializer(i); }
            log_line("PASS all " + std::to_string(eng.initializer_count()) + " constructors ran in " + std::to_string(GetTickCount64() - t0) + " ms");
            if (n > 4) {
                rx::progress = 100000; const bool had = g_java != nullptr; if (!had) g_java = new elf::Image; auto& java = *g_java;
                if (!had) { auto j = slurp(v[4]); auto s = java.load(j.data(), j.size(), rx::resolve, rx::on_missing, c.reg); for (auto& m : s.missing) log_line("java library misses " + m); if (!s.ok) { log_line("FAIL java library: " + s.error); bad = 1; return; } rx::publish(&java, "rxjava.so"); java.run_initializers(); }
                int rc = reinterpret_cast<int(SYSV*)()>(java.find("rxj_load"))();
                char b[64]; snprintf(b, sizeof b, "JNI_OnLoad returned 0x%x", rc); log_line((rc > 0 ? "PASS " : "FAIL ") + std::string(b)); if (rc <= 0) bad = 1; if (n > 5 && rc > 0) {
                    std::string pe = v[5]; std::wstring ap(pe.begin(), pe.end()); if (!apk::unpack_assets(ap, L"rx_root\\data\\assets", log_line, e)) { log_line("FAIL assets: " + e); bad = 1; return; }
                    rx::progress = 200000; reinterpret_cast<int(SYSV*)(int, int, const char*)>(java.find("rxj_run"))(1280, 720, "2.742.0.1059");
                }
            }
        }
    });
    if (code) printf("ended with code %lu at step %lld\n", code, (long long)rx::progress);
    fflush(stdout); TerminateProcess(GetCurrentProcess(), bad || code ? 1 : 0); return 0;
}
