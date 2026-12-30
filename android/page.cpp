#include "page.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <map>
#include <memory>
#include <vector>
#include "canvas.h"
#include "gl.h"
#include "guest/json.h"
#include "kernel.h"
#include "../third_party/qrcodegen/qrcodegen.hpp"
namespace rx { std::wstring font_dir; bool (*http_get)(const std::string&, int&, std::string&); }
namespace {
struct Lock { SRWLOCK& l; explicit Lock(SRWLOCK& x) : l(x) { AcquireSRWLockExclusive(&l); } ~Lock() { ReleaseSRWLockExclusive(&l); } };
void (*g_log)(const char*); void say(const std::string& s) { if (g_log) g_log(("page: " + s).c_str()); }

struct Card { std::string title, status, link; std::vector<std::string> lines; std::string foot = "B   Close"; };
void show(const Card& c) {
    const int H = (std::max)(480, rxgl::height()); const float k = H / 1080.0f, pad = 56 * k, qr = c.link.empty() ? 0 : 420 * k; const int w = int(1240 * k), h = int((c.link.empty() ? 360 : 532) * k);
    auto p = std::make_shared<Canvas>(w, h); p->box(0, 0, float(w), float(h), 28 * k, 0x1B1C21); float x = pad;
    if (qr > 0) { p->box(pad, pad, pad + qr, pad + qr, 16 * k, 0xFFFFFF);
        try { auto q = qrcodegen::QrCode::encodeText(c.link.c_str(), qrcodegen::QrCode::Ecc::MEDIUM); const int n = q.getSize() + 8 /* the quiet zone the standard asks for */; const int m = (std::max)(1, int(qr / n)); const int o = int(pad + (qr - m * n) / 2) + 4 * m;
            for (int j = 0; j < q.getSize(); ++j) for (int i = 0; i < q.getSize(); ++i) if (q.getModule(i, j)) for (int b = 0; b < m; ++b) for (int a = 0; a < m; ++a) p->dot(o + i * m + a, o + j * m + b, 0x000000, 1); } catch (std::exception const&) { say("the code could not be drawn"); }
        x += qr + pad; }
    float y = pad + 44 * k; p->text(c.title, x, y, 44 * k, true, 0xFFFFFF); y += 30 * k; for (auto& s : c.lines) { y += 50 * k; p->text(s, x, y, 32 * k, false, 0xD5D7DD); }
    p->text(c.status, x, h - pad - 52 * k, 30 * k, true, 0x8AB4FF); p->text(c.foot, x, h - pad, 28 * k, false, 0x9A9DA6);
    rxgl::show(1, p->px.data(), w, h, (rxgl::width() - w) / 2, (rxgl::height() - h) / 2);
}

// ---- pages ----
SRWLOCK g_lock = SRWLOCK_INIT; int g_ask, g_answer; ULONGLONG g_askedAt, g_heldFrom; /* the question about an update: 1 while it is up */ int g_serial; bool g_up; std::string g_url; std::deque<std::pair<int, std::string>> g_events;
bool current(int s) { Lock l(g_lock); return g_up && g_serial == s; }
void tell_engine(int s, int kind, std::string m) { Lock l(g_lock); if (g_serial == s) g_events.emplace_back(kind, std::move(m)); }
void update(int s, const Card& c) { if (current(s)) show(c); if (!current(s)) { Lock l(g_lock); if (!g_up) rxgl::show(1, nullptr, 0, 0, 0, 0); } }
bool pause(int s, int ms) { for (; ms > 0 && current(s); ms -= 50) Sleep(50); return current(s); }
bool ends(const std::string& s, const std::string& t) { return s.size() >= t.size() && !s.compare(s.size() - t.size(), t.size(), t); }
std::string host_of(const std::string& url) { if (url.compare(0, 8, "https://")) return {}; const size_t e = url.find_first_of("/?#:@", 8); return url.substr(8, e == url.npos ? url.npos : e - 8); }
bool rokori(const std::string& url) { const auto h = host_of(url); return h == "rokori.com" || ends(h, ".rokori.com") || h == "rokori.link"; }
std::string attribute(const std::string& html, const char* n) { const std::string k = std::string(n) + "=\""; size_t i = html.find(k); if (i == html.npos) return {}; i += k.size(); const size_t e = html.find('"', i); return e == html.npos ? std::string() : html.substr(i, e - i); }
std::string parameter(const std::string& url, const char* n) {
    size_t i = url.find('?'); const std::string k = std::string(n) + "="; while (i != url.npos) { ++i; if (!url.compare(i, k.size(), k)) { i += k.size(); std::string o; for (; i < url.size() && url[i] != '&' && url[i] != '#'; ++i) { unsigned v; if (url[i] == '%' && i + 2 < url.size() && sscanf(url.c_str() + i + 1, "%2x", &v) == 1) { o += char(v); i += 2; } else o += url[i] == '+' ? ' ' : url[i]; } return o; } i = url.find('&', i); } return {};
}
std::string feature(const std::string& body) { return "{\"moduleID\":\"Navigation\",\"functionName\":\"navigateToFeature\",\"params\":{\"params\":" + body + "},\"callbackID\":null}"; } // exactly what Rokori's page hands its app
void robot_test(int s, const std::string& url) {
    Card c; c.title = "Rokori's robot test"; c.lines = {"Getting the test ready..."}; update(s, c); int st = 0; std::string page;
    bool got = false; for (int i = 0; i < 3 && !got && current(s); ++i) { got = rx::http_get(url, st, page) && st == 200; if (!got) pause(s, 1000); }
    const std::string link = attribute(page, "data-link"), action = attribute(page, "data-action"); const bool good = got && rokori(link) && !action.empty() && action.find_first_not_of("abcdefghijklmnopqrstuvwxyz-") == action.npos;
    unsigned char r[16]; if (!good || BCryptGenRandom(nullptr, r, sizeof r, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) { say(got ? "Rokori's test page offers no link for a phone" : "Rokori's test page did not load, HTTP " + std::to_string(st)); c.lines = {"The test could not be opened.", "Check the connection, then try again."}; update(s, c); return; }
    std::string once; for (unsigned char b : r) { char t[3]; snprintf(t, sizeof t, "%02x", b); once += t; } // the one-time number; never logged
    tell_engine(s, RXWE_MESSAGE, feature("{\"feature\":\"CaptchaShown\"}"));
    c.link = link + "/captcha/" + action + "/" + once; c.lines = {"1.  Scan the code with your phone.", "2.  Pass the test on the page that opens.", "3.  Come back here. Rokori carries on by itself."}; c.status = "Waiting for your phone..."; update(s, c); say("the robot test is waiting for a phone");
    const std::string ask = "https://" + host_of(url) + "/v1/captcha/handoff/" + once + "?action=" + action; int bad = 0;
    for (const ULONGLONG t0 = GetTickCount64(); pause(s, 1500);) {
        if (GetTickCount64() - t0 > 10 * 60000) { c.link.clear(); c.status.clear(); c.lines = {"The code has expired.", "Close this and sign in again."}; update(s, c); say("no answer in ten minutes"); return; }
        std::string a, token; if (!rx::http_get(ask, st, a) || st != 200) { if (++bad == 3) say("asking for the result failed, HTTP " + std::to_string(st)); continue; }
        if (!json_string(a, "token", token) || token.empty()) continue; say("the robot test was passed on the phone");
        c.link.clear(); c.lines = {"Passed. Signing in..."}; c.status.clear(); update(s, c);
        tell_engine(s, RXWE_MESSAGE, feature("{\"feature\":\"CaptchaSuccess\",\"captchaData\":{\"captchaId\":" + json_quote(parameter(url, "hybrid-return-captcha-id")) + ",\"captchaToken\":" + json_quote(token) + ",\"captchaProvider\":\"PROVIDER_ARKOSE_LABS\"}}"));
        if (pause(s, 4000)) { Lock l(g_lock); if (g_serial == s) { g_up = false; rxgl::show(1, nullptr, 0, 0, 0, 0); } } return;
    }
}
struct Job { int serial; std::string url, title; };
DWORD WINAPI worker(void* v) {
    std::unique_ptr<Job> j(static_cast<Job*>(v)); const std::string plain = j->url.substr(0, j->url.find_first_of("?#"));
    if (rokori(j->url) && plain.find("/captcha/app/") != plain.npos) { robot_test(j->serial, j->url); return 0; }
    // Any other page: its plain address only. What follows a "?" can hold a ticket that should not be shown on a screen.
    Card c; c.title = j->title.empty() ? "Open this on your phone" : j->title; const bool full = plain == j->url; if (host_of(plain).empty()) c.lines = {"This page cannot be opened here."}; else { c.link = plain; c.lines = {"Scan the code to open the page", "on your phone."}; if (!full) c.status = "You may have to sign in there."; } update(j->serial, c); return 0;
}
}
long long rx::page_call(long long op, long long a, long long b, void (*log)(const char*)) {
    g_log = log;
    switch (op) {
        case RXW_HAS: return http_get != nullptr;
        case RXW_OPEN: { if (!http_get) return 0; auto* j = new Job{0, reinterpret_cast<const char*>(a), reinterpret_cast<const char*>(b)}; { Lock l(g_lock); if (g_up && g_url == j->url) { delete j; return 1; } /* the engine asks twice; a new code would spoil the one being scanned */ if (g_ask) { g_ask = 0; g_answer = 2; } g_url = j->url; j->serial = ++g_serial; g_up = true; g_events.clear(); } HANDLE t = CreateThread(nullptr, 0, worker, j, 0, nullptr); if (!t) { delete j; return 0; } CloseHandle(t); return 1; }
        case RXW_CLOSE: { Lock l(g_lock); ++g_serial; g_up = false; g_events.clear(); rxgl::show(1, nullptr, 0, 0, 0, 0); return 1; }
        case RXW_NEXT: { Lock l(g_lock); if (g_events.empty()) return RXWE_NONE; auto e = std::move(g_events.front()); g_events.pop_front(); if (e.second.size() >= size_t(b)) return RXWE_NONE; memcpy(reinterpret_cast<void*>(a), e.second.c_str(), e.second.size() + 1); return e.first; }
    }
    return -1;
}
namespace {
void ask_card(const std::string& status) { Card c; c.title = "Update coming!"; c.lines = {"Rokori has a new version. Updating closes this game."}; c.status = status; c.foot = "Hold A   Update now          B   Later"; show(c); }
void answered(int a) { g_ask = 0; g_answer = a; g_heldFrom = 0; rxgl::show(1, nullptr, 0, 0, 0, 0); } // with g_lock held
}
bool rx::ask_update() { Lock l(g_lock); if (g_up || g_ask) return false; g_ask = 1; g_answer = 0; g_askedAt = GetTickCount64(); g_heldFrom = 0; ask_card("No answer: it waits until you start Rokori again."); return true; }
void rx::answer_update(bool now) { Lock l(g_lock); if (g_ask) answered(now ? 1 : 2); }
bool rx::asking_update() { Lock l(g_lock); return g_ask != 0; }
int rx::update_answer() { Lock l(g_lock); const int a = g_answer; g_answer = 0; return a; }
void rx::say_next(const std::string& title, const std::string& line) { Card c; c.title = title; c.lines = {line}; c.foot = ""; Lock l(g_lock); show(c); }
bool rx::page_input(rx_input& in) {
    static bool taken = false, was = false, held = true; Lock l(g_lock); const bool b = in.buttons & RXB_B; const auto t = GetTickCount64();
    if (g_ask) { // a button that was already down when the card came does not count, nor does a short A: players press it all the time
        const bool a = in.buttons & RXB_A; if (t - g_askedAt < 700) held = true; else if (!a && !b) held = false; if (held || !a) { if (g_heldFrom) { g_heldFrom = 0; ask_card("Hold A a little longer to update."); } } else if (!g_heldFrom) { g_heldFrom = t; ask_card("Keep holding A..."); }
        if (g_heldFrom && t - g_heldFrom >= 1000) answered(1); else if ((!held && b) || t - g_askedAt > 60000) answered(2); taken = true; }
    else if (g_up) { if (b && !was) { ++g_serial; g_up = false; g_events.clear(); g_events.emplace_back(RXWE_CLOSED, ""); rxgl::show(1, nullptr, 0, 0, 0, 0); } taken = true; } else if (!in.buttons) taken = false;
    was = b; if (!taken) return false; const int pad = in.pad; in = {}; in.pad = pad; return true; // also until the button is let go, so that the engine never sees that press
}
void rx::show_text(const rx_text* t) {
    if (!t) { rxgl::show(0, nullptr, 0, 0, 0, 0); return; } const int w = int(t->w), h = int(t->h); if (w < 8 || h < 8 || w > 4096 || h > 2048) { rxgl::show(0, nullptr, 0, 0, 0, 0); return; }
    Canvas c(w, h); std::string s = t->text; if (t->secret) { std::string dots; for (size_t i = 0; i < letters(s).size(); ++i) dots += "\xE2\x80\xA2"; s = dots; } const float size = (std::max)(10.0f, t->size);
    const float len = c.width(s, size, false), x = len > w - 4 ? w - 4 - len : 0; c.text(s, x, h / 2.0f + size * .35f, size, false, unsigned(t->colour) & 0xFFFFFF); c.box(x + len + 1, h / 2.0f - size * .55f, x + len + 1 + (std::max)(1.5f, size / 14), h / 2.0f + size * .55f, 0.6f, unsigned(t->colour) & 0xFFFFFF); rxgl::show(0, c.px.data(), w, h, int(t->x), int(t->y));
}
void rx::draw_counter(float fps, float worst) {
    const float k = (std::max)(480, rxgl::height()) / 1080.0f; char a[24], b[48] = ""; if (fps < 0) snprintf(a, sizeof a, "-- FPS"); else { snprintf(a, sizeof a, "%d FPS", int(fps + .5f)); if (fps < 5) snprintf(b, sizeof b, "nothing moves"); else snprintf(b, sizeof b, "slowest %.0f ms", worst); }
    const int w = int(300 * k), h = int(46 * k); Canvas c(w, h); c.box(0, 0, float(w), float(h), 10 * k, 0x101114, .78f); const unsigned col = fps < 5 ? 0xF2F3F5 : fps >= 55 ? 0x5FD38D : fps >= 28 ? 0xFFC46B : 0xFF7A7A; c.text(a, 14 * k, 32 * k, 26 * k, true, col); c.text(b, 128 * k, 31 * k, 19 * k, false, 0xC9CCD4); rxgl::show(2, c.px.data(), w, h, int(24 * k), (std::max)(480, rxgl::height()) - h - int(24 * k)); // bottom left: games keep their menu and chat buttons at the top
}
