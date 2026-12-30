// Keyboard and mouse on their way from Windows to Android, and the two things that holding View + Menu does. Knows nothing of windows, so tests can use it.
#pragma once
#include "guest/rx.h"
namespace rx {
void key_event(unsigned scan, bool extended, bool down); // Windows' scan code. Repeats and doubles are dropped
void mouse_move(float dx, float dy);         // in pixels of Rokori's picture
void mouse_at(float x, float y);             // the same, as a place: for a mouse that only says where it is
void mouse_button(int which, bool down);     // 0 left, 1 right, 3 middle: Android's numbers less one, as Rokori's app sends them
void mouse_wheel(float notches);             // away from the player is positive
void release_keys();                         // the app lost the keyboard: whatever is held is let go
int take_events(rx_event* to, int room);     // for RX_EVENTS
// View and Menu together: one second shows or hides the frame counter, three seconds leave Rokori. Rokori sees neither button while both are held, and one
// alone reaches it a moment later (0.12 s), so that reaching for both does not open its menu.
class Hold { public: enum { Nothing, Counter, Leave }; int step(unsigned& buttons, double now);
private: bool both_ = false, told_[2]{}; double since_ = 0, first_ = -1, tapEnd_ = 0; unsigned tap_ = 0, seen_ = 0; };
}
