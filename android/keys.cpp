#include "keys.h"
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <vector>
namespace {
SRWLOCK g_lock = SRWLOCK_INIT; std::vector<rx_event> g_events; bool g_down[256], g_pressed[8];
struct Lock { Lock() { AcquireSRWLockExclusive(&g_lock); } ~Lock() { ReleaseSRWLockExclusive(&g_lock); } };
void add(rx_event e) { // the lock is held. A mouse moves up to a thousand times a second: moves in a row are one
    if (!g_events.empty() && g_events.back().kind == e.kind && (e.kind == RXE_MOVE || e.kind == RXE_WHEEL)) { g_events.back().x += e.x; g_events.back().y += e.y; return; }
    if (!g_events.empty() && g_events.back().kind == e.kind && e.kind == RXE_AT) { g_events.back() = e; return; } if (g_events.size() < 1024) g_events.push_back(e);
}
// Linux numbers its keys as the first PC keyboards did, so plain scan codes stay. The keys that came later (E0 in front) have numbers of their own.
int linux_code(unsigned s, bool e) {
    if (!e) return s > 0 && s <= 88 ? int(s) : 0; static const unsigned char t[][2] = {{0x1C, 96}, {0x1D, 97}, {0x35, 98}, {0x38, 100}, {0x47, 102}, {0x48, 103}, {0x49, 104}, {0x4B, 105}, {0x4D, 106}, {0x4F, 107}, {0x50, 108}, {0x51, 109}, {0x52, 110}, {0x53, 111}, {0x5B, 125}, {0x5C, 126}, {0x5D, 127}};
    for (auto& k : t) if (k[0] == s) return k[1]; return 0;
}
}
void rx::key_event(unsigned scan, bool extended, bool down) { const int c = linux_code(scan & 0xFF, extended); if (!c) return; Lock l; if (g_down[c] == down) return; g_down[c] = down; add({RXE_KEY, c, down, 0, 0}); }
void rx::mouse_move(float dx, float dy) { if (dx || dy) { Lock l; add({RXE_MOVE, 0, 0, dx, dy}); } }
void rx::mouse_at(float x, float y) { Lock l; add({RXE_AT, 0, 0, x, y}); }
void rx::mouse_button(int which, bool down) { if (which < 0 || which > 7) return; Lock l; if (g_pressed[which] == down) return; g_pressed[which] = down; add({RXE_BUTTON, which, down, 0, 0}); }
void rx::mouse_wheel(float n) { if (n) { Lock l; add({RXE_WHEEL, 0, 0, n, 0}); } }
void rx::release_keys() { Lock l; for (int c = 0; c < 256; ++c) if (g_down[c]) { g_down[c] = false; add({RXE_KEY, c, 0, 0, 0}); } for (int b = 0; b < 8; ++b) if (g_pressed[b]) { g_pressed[b] = false; add({RXE_BUTTON, b, 0, 0, 0}); } }
int rx::take_events(rx_event* to, int room) { Lock l; const int n = (std::min)(room, int(g_events.size())); if (n <= 0) return 0; memcpy(to, g_events.data(), size_t(n) * sizeof *to); g_events.erase(g_events.begin(), g_events.begin() + n); return n; }
int rx::Hold::step(unsigned& b, double now) {
    const unsigned both = RXB_VIEW | RXB_MENU, now_ = b & both; int r = Nothing; b &= ~both;
    if (now_ == both) { if (!both_) { both_ = true; since_ = now; told_[0] = told_[1] = false; } first_ = -1; tap_ = 0; const double t = now - since_; if (t >= 1 && !told_[0]) { told_[0] = true; r = Counter; } if (t >= 3 && !told_[1]) { told_[1] = true; r = Leave; } return r; }
    if (both_) { if (!now_) both_ = false; return r; } // one is still held: it was meant for us as well
    if (now_) { if (first_ < 0 || now_ != seen_) { first_ = now; seen_ = now_; } if (now - first_ >= .12) b |= now_; }
    else { if (first_ >= 0 && now - first_ < .12) { tap_ = seen_; tapEnd_ = now + .06; } first_ = -1; if (tap_) { if (now < tapEnd_) b |= tap_; else tap_ = 0; } }
    return r;
}
