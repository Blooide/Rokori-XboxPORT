#include "versions.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "../android/apk.h"
namespace versions {
namespace {
struct Item { std::wstring file; std::string mark, name; bool has() const { return !file.empty(); } };
struct State { Item now, before; std::string refused; int tries = 0; bool proved = true; int next = 0; } g; Setup s;
SRWLOCK g_lock = SRWLOCK_INIT; struct Lock { Lock() { AcquireSRWLockExclusive(&g_lock); } ~Lock() { ReleaseSRWLockExclusive(&g_lock); } };
std::wstring wide(std::string const& t) { return std::wstring(t.begin(), t.end()); } // plain letters only: see clean
std::string clean(std::string const& t) { std::string o; for (char c : t) if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '.' || c == '-') o += c; return o.substr(0, 80); }
std::wstring full(std::wstring const& f) { return s.dir + L"\\" + f; }
bool there(std::wstring const& f) { return !f.empty() && GetFileAttributesW(full(f).c_str()) != INVALID_FILE_ATTRIBUTES; }
std::string shown(Item const& i) { return !i.has() ? "" : (i.name.empty() ? "unknown" : i.name) + (i.mark.empty() ? "" : " (" + i.mark.substr(0, 4) + ")"); }
void save() { // in one step, so that a start cut short finds the old notes or the new ones
    std::string t = "rokori-versions 1\n"; auto item = [&](const char* k, Item const& i) { if (i.has()) t += std::string(k) + " " + std::string(i.file.begin(), i.file.end()) + " " + (i.mark.empty() ? "?" : i.mark) + " " + (i.name.empty() ? "?" : i.name) + "\n"; };
    item("now", g.now); item("before", g.before); if (!g.refused.empty()) t += "refused " + g.refused + "\n"; t += "proved " + std::to_string(g.proved) + "\ntries " + std::to_string(g.tries) + "\nnext " + std::to_string(g.next) + "\n";
    const auto to = full(L"versions.txt"), part = to + L".part"; HANDLE h = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (h == INVALID_HANDLE_VALUE) return; DWORD n = 0; const bool ok = WriteFile(h, t.data(), DWORD(t.size()), &n, nullptr) && n == t.size() && FlushFileBuffers(h); CloseHandle(h);
    if (!ok || !MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) s.log(L"[INFO] The notes about Rokori's versions could not be saved, error " + std::to_wstring(GetLastError()));
}
void read() {
    g = {}; HANDLE h = CreateFile2(full(L"versions.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); if (h == INVALID_HANDLE_VALUE) return; std::string t(8192, 0); DWORD n = 0; ReadFile(h, t.data(), DWORD(t.size()), &n, nullptr); CloseHandle(h); t.resize(n); if (t.rfind("rokori-versions 1\n", 0)) return;
    for (size_t p = t.find('\n') + 1; p < t.size();) {
        size_t e = t.find('\n', p); if (e == t.npos) break; std::vector<std::string> w; for (size_t i = p; i < e;) { size_t k = (std::min)(t.find(' ', i), e); w.push_back(clean(t.substr(i, k - i))); i = k + 1; } p = e + 1; if (w.size() < 2) continue;
        if ((w[0] == "now" || w[0] == "before") && w.size() == 4) (w[0] == "now" ? g.now : g.before) = {wide(w[1]), w[2], w[3]}; else if (w[0] == "refused") g.refused = w[1]; else if (w[0] == "proved") g.proved = w[1] != "0"; else if (w[0] == "tries") g.tries = atoi(w[1].c_str()); else if (w[0] == "next") g.next = atoi(w[1].c_str());
    }
}
std::string engine_name(std::string const& n) { return std::count(n.begin(), n.end(), '.') == 2 ? n.substr(0, n.rfind('.')) + ".0" + n.substr(n.rfind('.')) : n; } // as Rokori's own app tells it: 2.742.1059 is 2.742.0.1059
}
void open(Setup const& given) {
    Lock l; s = given; read(); if (!there(g.now.file)) g.now = {}; if (!there(g.before.file)) g.before = {};
    if (!g.now.has() && there(L"Rokori.apk")) g.now.file = L"Rokori.apk"; // from version 0.9 of this app
    if (!g.now.has() && g.before.has()) { g.now = g.before; g.before = {}; g.proved = true; g.tries = 0; } if (!g.before.has()) g.proved = true;
    if (!g.proved && g.tries >= 2) { s.log(L"[FAIL] Rokori " + wide(shown(g.now)) + L" did not run in two starts, so back to " + wide(shown(g.before)) + L". Please send this report: this app may need a change for the new version"); const auto bad = g.now.file; g.refused = g.now.mark; g.now = g.before; g.before = {}; g.proved = true; g.tries = 0; save(); DeleteFileW(full(bad).c_str()); }
    WIN32_FIND_DATAW d; HANDLE f = FindFirstFileExW(full(L"Rokori-*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, 0); if (f == INVALID_HANDLE_VALUE) return; // what an update cut short left behind
    do { const std::wstring n = d.cFileName; if (n != g.now.file && n != g.before.file && ((n.size() > 4 && n.substr(n.size() - 4) == L".apk") || (n.size() > 5 && n.substr(n.size() - 5) == L".part"))) DeleteFileW(full(n).c_str()); } while (FindNextFileW(f, &d)); FindClose(f);
}
bool have() { Lock l; return g.now.has(); }
bool news(std::string& mark, uint64_t& size) {
    std::string m; if (!s.look(m, size)) return false; mark = clean(m); if (mark.empty()) return false; Item now; std::string refused; { Lock l; now = g.now; refused = g.refused; }
    if (now.has() && now.mark.empty() && mark.size() == 32) { now.mark = apk::md5(full(now.file)); Lock l; if (g.now.file == now.file) { g.now.mark = now.mark; save(); } } // a copy from before these notes: the fingerprint is the file's MD5
    return mark != now.mark && mark != refused;
}
bool update() {
    const std::wstring fresh = L"Rokori-new.apk"; std::string mark, err; if (!s.fetch(full(fresh), mark)) return false; const auto sum = apk::md5(full(fresh)); mark = clean(mark); if (mark.empty()) mark = sum; Item now; { Lock l; now = g.now; }
    apk::About a, old; bool ok = apk::verify(full(fresh), s.certificate, err) && apk::about(full(fresh), a, err);
    if (ok && a.package != s.package) { ok = false; err = "it is another app, " + clean(a.package); } if (ok && !a.engine) { ok = false; err = "it holds no engine for this processor"; }
    if (ok && now.has()) { std::string e; if (apk::about(full(now.file), old, e) && a.code < old.code) { ok = false; err = "it is older than the one here"; } }
    if (!ok) { s.log(L"[FAIL] The downloaded Rokori is not used: " + std::wstring(err.begin(), err.end())); DeleteFileW(full(fresh).c_str()); if (sum == mark) { Lock l; g.refused = mark; save(); } return false; } // exactly what the server has, so another download would not help
    const std::wstring file = L"Rokori-" + wide(mark) + L".apk"; if (file == now.file || !MoveFileExW(full(fresh).c_str(), full(file).c_str(), MOVEFILE_REPLACE_EXISTING)) { s.log(L"[FAIL] The new Rokori could not be put in place, error " + std::to_wstring(GetLastError())); DeleteFileW(full(fresh).c_str()); return false; }
    Lock l; const bool good = g.proved || !g.before.has(); /* one that never proved itself is not worth keeping */ const Item gone = good ? g.before : g.now; if (good) g.before = g.now; if (good && g.before.has() && g.before.name.empty()) g.before.name = clean(old.name); g.now = {file, mark, clean(a.name)}; g.refused.clear(); g.tries = 0; g.proved = !g.before.has(); save();
    if (gone.has() && gone.file != g.now.file && gone.file != g.before.file) DeleteFileW(full(gone.file).c_str()); s.log(L"[PASS] Rokori " + wide(shown(g.now)) + L" is in place, signed by Rokori"); return true;
}
bool use(Copy& c) {
    Item now; { Lock l; now = g.now; } if (!now.has()) return false; std::string err; apk::About a;
    if (!apk::verify(full(now.file), s.certificate, err) || !apk::about(full(now.file), a, err)) {
        s.log(L"[FAIL] Rokori's app file cannot be used and is removed: " + std::wstring(err.begin(), err.end())); DeleteFileW(full(now.file).c_str()); { Lock l; g.now = g.before; g.before = {}; g.proved = true; g.tries = 0; save(); } return have() && use(c); }
    Lock l; g.now.name = clean(a.name); if (!g.proved) ++g.tries; save(); c.path = full(now.file); c.version = engine_name(g.now.name); c.trial = !g.proved; s.log(L"[PASS] Rokori " + wide(shown(g.now)) + L", signed by Rokori" + (c.trial ? L"; its first run here, the one before is kept" : L"")); return true;
}
void proved() { Lock l; if (g.proved && !g.tries) return; g.proved = true; g.tries = 0; save(); s.log(L"[PASS] The new Rokori runs"); }
std::string name() { Lock l; return shown(g.now); }
std::string other() { Lock l; return shown(g.before); }
bool swap() { Lock l; if (!g.before.has()) return false; const Item was = g.now; g.refused = was.mark; std::swap(g.now, g.before); g.proved = true; g.tries = 0; save(); s.log(L"[INFO] From now on Rokori " + wide(shown(g.now))); return true; } // the one left is not offered again
void set_next(int what) { Lock l; g.next = what; save(); }
int take_next() { Lock l; const int n = g.next; if (n) { g.next = 0; save(); } return n; }
}
