// Which copy of Rokori's app is used, and how a newer one takes its place. No window and no network code in here, so that all of it can be tested.
//
// Rokori replaces its app under the same address, at times without a new version number, so the server's fingerprint (its ETag) tells whether there is news.
// A copy is used only if Rokori's own key signed it (apk::verify), at every start. The one before is kept: a new one that twice does not get as far as 300
// frames is given up, and not taken again until Rokori has another. All of it is written down in LocalState\versions.txt.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
namespace versions {
struct Setup {
    std::wstring dir;                          // LocalState
    const char *certificate, *package;         // whose app it must be: SHA-256 of the signing certificate; the app's own name
    std::function<bool(std::string& mark, uint64_t& size)> look;          // asks the server what it has now
    std::function<bool(std::wstring const& to, std::string& mark)> fetch; // downloads it; says why not in the log itself
    void (*log)(std::wstring const&);
};
void open(Setup const& s);                     // reads what is there; goes back to the copy before if the new one failed
bool have();                                   // whether there is a copy to play
bool news(std::string& mark, uint64_t& size);  // whether the server has one that is neither ours nor known to fail
bool update();                                 // downloads, checks and puts it in place. False: everything is as it was
struct Copy { std::wstring path; std::string version; bool trial = false; }; // version: as the engine wants it, "2.742.0.1059"; trial: it has not proved itself yet
bool use(Copy& c);                             // checks the copy in use and counts the start. False: it was damaged and is gone; see have()
void proved();                                 // it drew 300 frames
std::string name();                            // "2.742.1059 (e420)", or ""
std::string other();                           // the one kept beside it, or ""
bool swap();                                   // changes over to that one, at the player's wish
void set_next(int what); int take_next();      // a note for the next start of the program: 1 update and play at once, 2 play at once. Taking it clears it
}
