// The controller between Windows and Android: drift, dead zones and changed buttons are dealt with here, before Android code sees anything.
// Also the setup screen, as a plain picture, so that the app only has to show it and tests can look at it.
#pragma once
#include <string>
#include <vector>
#include "guest/rx.h"
namespace rx {
enum { PAD_KEYS = 14 };
struct PadSettings { float dead[2] = {0.12f, 0.12f}, centre[2][2] = {}; unsigned char map[PAD_KEYS] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13}; bool set = false; }; // map: which button each real button acts as; set: chosen or skipped by the player
extern PadSettings pad;                     // in use; belongs to the thread that calls set_input
void pad_apply(rx_input& in);               // from what the controller says to what Rokori should see
bool pad_save(const std::wstring& file); bool pad_load(const std::wstring& file); // a damaged file is refused and changes nothing
class PadScreen {
public:
    enum { Open, Finished, Skipped }; enum { W = 1280, H = 720 };
    PadScreen(); int feed(const rx_input& real, const rx_seen& android, double seconds); // once a frame, after set_input
    int leave();                                // as if skipped: everything as it was before
    const std::vector<unsigned char>& draw();   // RGBA
    bool save_now = false;                      // set when the player confirms; the app saves and clears it
private:
    enum Page { Rest, Test, Adjust, Buttons, Press } page_ = Rest; PadSettings before_; rx_input in_{}, was_{}; rx_seen seen_{}; double rest_ = 0, holdGo_ = 0, holdSkip_ = 0, wait_ = 0, repeat_ = 0; double sum_[4]{}; float low_[4]{}, high_[4]{}; int n_ = 0, sel_ = 0, target_ = 0, ticks_ = 0; double quiet_ = 0;
    unsigned tested_ = 0, armed_ = 0; float peak_[4]{}; bool confirmed_ = false, drift_[2]{}; std::string note_; std::vector<unsigned char> px_;
    void go(Page p); bool hit(unsigned b) const { return (in_.buttons & ~was_.buttons) & b; }
};
}
