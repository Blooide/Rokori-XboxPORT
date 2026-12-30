#include "pad.h"
#include "canvas.h"
#include <cstdio>
#include <cstring>
namespace rx { PadSettings pad; }
namespace {
struct Key { unsigned bit; const char *name, *mark; float x, y; }; // where each is drawn on the picture of the controller
const Key kKeys[rx::PAD_KEYS] = {{RXB_A, "A", "A", 912, 372}, {RXB_B, "B", "B", 966, 318}, {RXB_X, "X", "X", 858, 318}, {RXB_Y, "Y", "Y", 912, 264}, {RXB_LB, "Left bumper", "LB", 330, 184}, {RXB_RB, "Right bumper", "RB", 950, 184}, {RXB_VIEW, "View", "View", 590, 250}, {RXB_MENU, "Menu", "Menu", 690, 250},
    {RXB_LS, "Left stick press", "LS", 330, 560}, {RXB_RS, "Right stick press", "RS", 950, 560}, {RXB_UP, "D-pad up", "Up", 640, 330}, {RXB_DOWN, "D-pad down", "Down", 640, 430}, {RXB_LEFT, "D-pad left", "Left", 570, 380}, {RXB_RIGHT, "D-pad right", "Right", 710, 380}};
const unsigned kText = 0xF2F3F5, kSoft = 0xA6A9B2, kPanel = 0x1B1C21, kLine = 0x34363E, kBlue = 0x8AB4FF, kGreen = 0x5FD38D, kAmber = 0xFFC46B;
float size(float x, float y) { return sqrtf(x * x + y * y); }
void stick(float& x, float& y, const float* c, float dead) { x -= c[0]; y -= c[1]; const float r = size(x, y); if (r <= dead) { x = y = 0; return; }
    const float ux = x / r, uy = y / r, along = c[0] * ux + c[1] * uy, reach = sqrtf((std::max)(0.0f, along * along + 0.96f * 0.96f - c[0] * c[0] - c[1] * c[1])) - along; // how far this stick can go from its own middle this way: with drift that is less on one side, and full must stay full
    const float k = (std::min)(1.0f, (r - dead) / (std::max)(0.1f, reach - dead)) / r; x *= k; y *= k; } // starts at nothing where the dead zone ends, so a small push is a small movement
std::string percent(float v) { return std::to_string(int(v * 100 + .5f)) + "%"; }
void circle(Canvas& c, float x, float y, float r, unsigned col, float a = 1) { c.box(x - r, y - r, x + r, y + r, r, col, a); }
void middle(Canvas& c, const std::string& s, float x, float base, float z, bool bold, unsigned col) { c.text(s, x - c.width(s, z, bold) / 2, base, z, bold, col); }
}
void rx::pad_apply(rx_input& in) {
    if (!in.pad) return; stick(in.lx, in.ly, pad.centre[0], pad.dead[0]); stick(in.rx, in.ry, pad.centre[1], pad.dead[1]);
    unsigned b = 0; for (int i = 0; i < PAD_KEYS; ++i) if (in.buttons & kKeys[i].bit) b |= kKeys[pad.map[i]].bit; in.buttons = b;
}
bool rx::pad_save(const std::wstring& file) {
    char b[256]; auto m = [](float v) { return int(v * 1000 + (v < 0 ? -.5f : .5f)); }; int n = snprintf(b, sizeof b, "rxpad1 %d %d %d %d %d %d", m(pad.dead[0]), m(pad.dead[1]), m(pad.centre[0][0]), m(pad.centre[0][1]), m(pad.centre[1][0]), m(pad.centre[1][1])); for (int v : pad.map) n += snprintf(b + n, sizeof b - n, " %d", v); n += snprintf(b + n, sizeof b - n, " end\n");
    const auto part = file + L".part"; HANDLE f = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (f == INVALID_HANDLE_VALUE) return false; DWORD w = 0; const bool ok = WriteFile(f, b, DWORD(n), &w, nullptr) && w == DWORD(n); CloseHandle(f); return ok && MoveFileExW(part.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}
bool rx::pad_load(const std::wstring& file) {
    HANDLE f = CreateFile2(file.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr); if (f == INVALID_HANDLE_VALUE) return false; char b[256] = ""; DWORD got = 0; ReadFile(f, b, sizeof b - 1, &got, nullptr); CloseHandle(f);
    int v[6 + PAD_KEYS], at = 0, n = 0; if (strncmp(b, "rxpad1", 6)) return false; at = 6; for (int& x : v) { if (sscanf(b + at, "%d%n", &x, &n) != 1) return false; at += n; } if (strncmp(b + at, " end", 4)) return false;
    PadSettings s; unsigned seen = 0; for (int i = 0; i < 2; ++i) { if (v[i] < 0 || v[i] > 600) return false; s.dead[i] = v[i] / 1000.0f; } for (int i = 0; i < 4; ++i) { if (abs(v[2 + i]) > 500) return false; s.centre[i / 2][i % 2] = v[2 + i] / 1000.0f; }
    for (int i = 0; i < PAD_KEYS; ++i) { if (v[6 + i] < 0 || v[6 + i] >= PAD_KEYS) return false; s.map[i] = (unsigned char)v[6 + i]; seen |= 1u << v[6 + i]; } if (seen != (1u << PAD_KEYS) - 1) return false; // every button must still exist
    s.set = true; pad = s; return true;
}
rx::PadScreen::PadScreen() : before_(pad) { go(Rest); }
int rx::PadScreen::leave() { pad = before_; if (in_.pad) { pad.set = true; save_now = true; } return Skipped; }
void rx::PadScreen::go(Page p) { page_ = p; rest_ = holdGo_ = holdSkip_ = wait_ = 0; n_ = 0; armed_ = 0; note_.clear(); if (p != Adjust) sel_ = 0; if (p == Rest) { for (double& s : sum_) s = 0; } if (p == Test) { tested_ = 0; for (float& v : peak_) v = 0; } }
int rx::PadScreen::feed(const rx_input& real, const rx_seen& android, double dt) {
    was_ = in_; in_ = real; memcpy(&seen_, const_cast<const rx_seen*>(&android), sizeof seen_); quiet_ = seen_.ticks != ticks_ ? 0 : quiet_ + dt; ticks_ = seen_.ticks;
    if (!in_.pad) { rest_ = 0; n_ = 0; for (double& s : sum_) s = 0; holdGo_ = holdSkip_ = 0; return Open; }
    const float v[4] = {in_.lx, in_.ly, in_.rx, in_.ry};
    // Holding View leaves from the first two pages; the lists have an entry for it.
    if (page_ == Rest || page_ == Test) { holdSkip_ = in_.buttons == RXB_VIEW ? holdSkip_ + dt : 0; if (holdSkip_ >= 1) return leave(); }
    if (page_ == Rest) {
        const bool still = size(v[0], v[1]) < .4f && size(v[2], v[3]) < .4f; bool jumped = false; for (int i = 0; i < 4; ++i) { if (!n_) low_[i] = high_[i] = v[i]; low_[i] = (std::min)(low_[i], v[i]); high_[i] = (std::max)(high_[i], v[i]); jumped |= high_[i] - low_[i] > .12f; }
        if (!still || jumped) { rest_ = 0; n_ = 0; for (double& s : sum_) s = 0; note_ = "A stick moved. Let go of both."; return Open; }
        for (int i = 0; i < 4; ++i) sum_[i] += v[i]; ++n_; rest_ += dt; if (rest_ > .3) note_.clear(); if (rest_ < 2 || n_ < 10) return Open;
        for (int s = 0; s < 2; ++s) { const float cx = float(sum_[s * 2] / n_), cy = float(sum_[s * 2 + 1] / n_), noise = (std::max)(high_[s * 2] - low_[s * 2], high_[s * 2 + 1] - low_[s * 2 + 1]), off = size(cx, cy); drift_[s] = off > .08f || noise > .05f; pad.centre[s][0] = cx; pad.centre[s][1] = cy; pad.dead[s] = (std::min)(.35f, (std::max)(.08f, .06f + off * .4f + noise * 1.5f)); }
        go(Test); return Open;
    }
    if (page_ == Test) {
        tested_ |= in_.buttons; peak_[0] = (std::max)(peak_[0], size(v[0], v[1])); peak_[1] = (std::max)(peak_[1], size(v[2], v[3])); peak_[2] = (std::max)(peak_[2], in_.lt); peak_[3] = (std::max)(peak_[3], in_.rt);
        holdGo_ = in_.buttons == RXB_MENU ? holdGo_ + dt : 0; if (holdGo_ >= 1) { go(Adjust); sel_ = 0; } return Open;
    }
    if (page_ == Press) { // the next real button takes over the chosen job, and the one that had it gets the other
        wait_ += dt; if (!armed_) { if (!in_.buttons) armed_ = 1; return Open; } if (wait_ > 8) { const int t = target_; go(Buttons); sel_ = t; note_ = "Nothing was pressed, so nothing changed."; return Open; }
        for (int i = 0; i < PAD_KEYS; ++i) if (hit(kKeys[i].bit)) { for (int j = 0; j < PAD_KEYS; ++j) if (pad.map[j] == target_) { std::swap(pad.map[j], pad.map[i]); break; } const int t = target_; go(Buttons); sel_ = t; confirmed_ = false; note_ = std::string(kKeys[i].name) + " now works as " + kKeys[t].name + "."; break; } return Open;
    }
    // Lists: D-pad or left stick moves, always with the controller's real buttons, so a change of buttons can never lock the player out.
    int dx = 0, dy = 0; if (hit(RXB_UP)) dy = -1; if (hit(RXB_DOWN)) dy = 1; if (hit(RXB_LEFT)) dx = -1; if (hit(RXB_RIGHT)) dx = 1; const float cx = v[0] - pad.centre[0][0], cy = v[1] - pad.centre[0][1]; const bool pushed = fabsf(cx) > .6f || fabsf(cy) > .6f || (in_.buttons & (RXB_LEFT | RXB_RIGHT) && !dx);
    if (dx || dy) repeat_ = .35; else if (pushed) { repeat_ -= dt; if (repeat_ <= 0) { if (fabsf(cy) > .6f && fabsf(cy) >= fabsf(cx)) dy = cy > 0 ? -1 : 1; else if (fabsf(cx) > .6f) dx = cx > 0 ? 1 : -1; else if (page_ == Adjust && sel_ < 2) dx = in_.buttons & RXB_LEFT ? -1 : 1; repeat_ = repeat_ < -900 ? .35 : .12; } } else repeat_ = -1000;
    if (page_ == Buttons) {
        if (dy || dx) { sel_ = (sel_ + dy + dx * 7 + PAD_KEYS) % PAD_KEYS; note_.clear(); } if (hit(RXB_B)) { go(Adjust); sel_ = 2; return Open; } if (hit(RXB_Y)) { const PadSettings fresh; memcpy(pad.map, fresh.map, sizeof pad.map); confirmed_ = false; note_ = "All buttons are back to normal."; } if (hit(RXB_A)) { target_ = sel_; go(Press); } return Open;
    }
    if (dy) { sel_ = (sel_ + dy + 8) % 8; note_.clear(); } if (dx && sel_ < 2) { pad.dead[sel_] = (std::min)(.5f, (std::max)(.0f, pad.dead[sel_] + dx * .01f)); confirmed_ = false; }
    if (hit(RXB_A)) switch (sel_) {
        case 2: go(Buttons); break; case 3: go(Rest); break; case 4: go(Test); break;
        case 5: pad.set = true; before_ = pad; save_now = confirmed_ = true; sel_ = 6; note_ = "Saved."; break;
        case 6: if (confirmed_) return Finished; note_ = "Choose Confirm first, or Skip to leave things as they were."; sel_ = 5; break;
        case 7: return leave(); }
    return Open;
}
const std::vector<unsigned char>& rx::PadScreen::draw() {
    static Canvas c(W, H); for (size_t i = 0; i < c.px.size(); i += 4) { c.px[i] = 0x0E; c.px[i + 1] = 0x0F; c.px[i + 2] = 0x13; c.px[i + 3] = 255; }
    static const char* titles[] = {"Controller setup: sticks at rest", "Controller setup: try everything", "Controller setup: adjust", "Controller setup: buttons", "Controller setup: buttons"}; c.text(titles[page_], 60, 72, 34, true, kText);
    auto dial = [&](int s, float x, float y, float r) { // the stick as it is, its dead zone, and what is left of it after correction
        const float rx_ = s ? in_.rx : in_.lx, ry_ = s ? in_.ry : in_.ly; float ax = rx_, ay = ry_; stick(ax, ay, pad.centre[s], pad.dead[s]); circle(c, x, y, r + 2, kLine); circle(c, x, y, r, kPanel); circle(c, x + pad.centre[s][0] * r, y - pad.centre[s][1] * r, (std::max)(2.0f, pad.dead[s] * r), 0x7A5A22);
        c.box(x - r, y - .5f, x + r, y + .5f, 0, kLine); c.box(x - .5f, y - r, x + .5f, y + r, 0, kLine); circle(c, x + ax * r, y - ay * r, 9, kBlue); circle(c, x + rx_ * r, y - ry_ * r, 5, kText); };
    if (!in_.pad) { c.box(60, 110, W - 60, H - 60, 24, kPanel); middle(c, "No controller found", W / 2, 340, 40, true, kText); middle(c, "Turn one on or plug one in. It is picked up by itself.", W / 2, 390, 26, false, kSoft); middle(c, "On a keyboard, Escape leaves this page.", W / 2, 430, 26, false, kSoft); px_ = c.px; return px_; }
    if (page_ == Rest) {
        c.text("Put the controller down and let go of both sticks for two seconds. This measures drift.", 60, 116, 24, false, kSoft); dial(0, 400, 340, 130); dial(1, 880, 340, 130); middle(c, "Left stick", 400, 520, 26, true, kText); middle(c, "Right stick", 880, 520, 26, true, kText);
        c.box(340, 566, 940, 582, 8, kLine); c.box(340, 566, 340 + 600 * float((std::min)(1.0, rest_ / 2)), 582, 8, kBlue); if (!note_.empty()) middle(c, note_, W / 2, 624, 24, true, kAmber); const std::string s = "Hold View to skip"; c.text(s, W - 60 - c.width(s, 24, true), 640, 24, true, kText); if (holdSkip_ > 0) c.box(W - 260, 654, W - 260 + 200 * float((std::min)(1.0, holdSkip_)), 660, 3, kBlue);
    } else if (page_ == Test) {
        c.text("Press every button, pull both triggers and turn both sticks all the way round.", 60, 116, 24, false, kSoft);
        for (int i = 0; i < PAD_KEYS; ++i) { const Key& k = kKeys[i]; const bool on = in_.buttons & k.bit, ok = tested_ & k.bit; const float w = (std::max)(24.0f, c.width(k.mark, 22, true) / 2 + 14); c.box(k.x - w - 2, k.y - 26, k.x + w + 2, k.y + 26, 26, ok ? kGreen : kLine); c.box(k.x - w, k.y - 24, k.x + w, k.y + 24, 24, on ? kBlue : kPanel); middle(c, k.mark, k.x, k.y + 8, 22, true, on ? 0x0E0F13 : ok ? kText : kSoft); }
        dial(0, 330, 400, 96); dial(1, 950 + 170, 400, 96); const float t[2] = {in_.lt, in_.rt}; for (int s = 0; s < 2; ++s) { const float x = s ? 1040.0f : 60.0f; c.box(x, 176, x + 180, 192, 8, kLine); c.box(x, 176, x + 180 * t[s], 192, 8, peak_[2 + s] > .9f ? kGreen : kBlue); c.text(s ? "RT" : "LT", x, 168, 20, true, peak_[2 + s] > .9f ? kText : kSoft); }
        for (int s = 0; s < 2; ++s) if (drift_[s]) middle(c, "drift found, corrected", s ? 1120.0f : 330.0f, 522, 20, true, kAmber);
        int left = 0; for (auto& k : kKeys) left += !(tested_ & k.bit); for (float p : peak_) left += p <= .9f; c.text(left ? std::to_string(left) + " still to try" : "Everything works", 60, 640, 26, true, left ? kSoft : kGreen);
        const double h = (std::max)(holdGo_, holdSkip_); c.text("Hold Menu to go on    Hold View to skip", W - 60 - c.width("Hold Menu to go on    Hold View to skip", 24, true), 640, 24, true, kText); if (h > 0) c.box(W - 360, 654, W - 360 + 300 * float((std::min)(1.0, h)), 660, 3, kBlue);
    } else if (page_ == Adjust) {
        const std::string rows[8] = {"Left stick dead zone", "Right stick dead zone", "Change buttons", "Measure the sticks again", "Test again", "Confirm", "Continue", "Skip, change nothing"}; bool other = false; for (int i = 0; i < PAD_KEYS; ++i) other |= pad.map[i] != i;
        for (int i = 0; i < 8; ++i) { const float y = 130 + 58.0f * i; c.box(60, y, 640, y + 48, 12, i == sel_ ? 0x2B3040 : kPanel); if (i == sel_) c.box(60, y, 66, y + 48, 3, kBlue); c.text(rows[i], 86, y + 33, 25, i == sel_ || i == 5, i == 6 && !confirmed_ ? 0x6B6E78 : kText); std::string r; if (i < 2) r = "<  " + percent(pad.dead[i]) + "  >"; if (i == 2 && other) r = "changed"; if (i == 5 && confirmed_) r = "saved"; if (!r.empty()) c.text(r, 620 - c.width(r, 24, true), y + 33, 24, true, i < 2 ? kBlue : i == 5 ? kGreen : kAmber); }
        dial(0, 800, 300, 105); dial(1, 1080, 300, 105); middle(c, "Left", 800, 440, 24, true, kText); middle(c, "Right", 1080, 440, 24, true, kText); c.text("White is the stick, blue is what Rokori gets,", 700, 500, 22, false, kSoft); c.text("brown is the dead zone.", 700, 528, 22, false, kSoft); c.text(note_.empty() ? "Up, Down  Choose    Left, Right  Change    A  Open" : note_, 60, 632, 24, true, note_.empty() ? kText : note_ == "Saved." ? kGreen : kAmber);
    } else {
        for (int i = 0; i < PAD_KEYS; ++i) { const float x = i < 7 ? 60.0f : 660.0f, y = 130 + 62.0f * (i % 7); int by = i; for (int j = 0; j < PAD_KEYS; ++j) if (pad.map[j] == i) by = j; const bool s = page_ == Buttons && i == sel_; c.box(x, y, x + 560, y + 52, 12, s ? 0x2B3040 : kPanel); if (s) c.box(x, y, x + 6, y + 52, 3, kBlue); c.text(kKeys[i].name, x + 26, y + 35, 25, s, kText); const std::string r = std::string("press ") + kKeys[by].name; c.text(r, x + 540 - c.width(r, 22, true), y + 34, 22, true, by == i ? kSoft : kAmber); }
        if (page_ == Buttons) c.text(note_.empty() ? "A  Change    Y  All back to normal    B  Back" : note_, 60, 632, 24, true, note_.empty() ? kText : kGreen);
        else { c.box(290, 260, 990, 460, 24, 0x2B3040); middle(c, "Press the button that should work as", W / 2, 338, 28, false, kText); middle(c, kKeys[target_].name, W / 2, 396, 44, true, kBlue); }
    }
    std::string got; if (quiet_ > 1 || !seen_.ticks) got = "Android side is starting..."; else { for (auto& k : kKeys) if (seen_.keys & k.bit) got += (got.empty() ? "" : ", ") + std::string(k.name); auto two = [](float x, float y) { return percent(x) + " " + percent(y); }; if (size(seen_.lx, seen_.ly) > 0) got += (got.empty() ? "left " : ", left ") + two(seen_.lx, seen_.ly); if (size(seen_.rx, seen_.ry) > 0) got += (got.empty() ? "right " : ", right ") + two(seen_.rx, seen_.ry); if (seen_.lt > 0) got += (got.empty() ? "LT " : ", LT ") + percent(seen_.lt); if (seen_.rt > 0) got += (got.empty() ? "RT " : ", RT ") + percent(seen_.rt); if (got.empty()) got = "nothing pressed"; }
    c.text("Received by Android:", 60, 696, 22, true, kSoft); c.text(got, 290, 696, 22, false, kText); px_ = c.px; return px_;
}
