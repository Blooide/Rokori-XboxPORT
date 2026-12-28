// Web pages the engine wants shown. The Xbox app has no web view, so the player opens them on a phone: a card with a QR code is drawn over the
// picture. For Rokori's robot test this uses the hand-over that Rokori's own page offers to apps that cannot show the test: the page's one-time
// link is opened in any browser, a person passes the real test there, and Rokori gives the result to whoever holds the one-time number.
#pragma once
#include <string>
#include "guest/rx.h"
namespace rx {
extern bool (*http_get)(const std::string& url, int& status, std::string& body); // supplied by the program; null: no web pages
long long page_call(long long op, long long a, long long b, void (*log)(const char*));
bool page_input(rx_input& in);  // while a card is up the controller belongs to it: B closes it. Returns true if it took the input
void show_text(const rx_text* t); // what is being typed, drawn over its box; null hides it
}
