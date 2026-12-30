#pragma once
// When Rokori's menu is started again. Seen on the console in every report since 0.9.8: once the avatar shop or the avatar editor has been open, the menu's
// scripts need 85 to 94% of a core for good, on every page and in every game after it, and every frame waits for them: 38 to 46 frames a second instead of 60.
// What they do is not known; a menu that was started anew is quiet again. So it is started anew, once, when the player comes back to Home from there: the
// page they would see next anyway. Not on another page (it always opens on Home), not while a game is being joined, not while the microphone is open.
#include <atomic>
#include <string_view>
struct MenuRule {
    std::atomic<bool> shop{false}, home{false}, joining{false}; std::atomic<long> home_since{0};
    void page(std::string_view p, long now) { // from the engine's threads: what it says as each page is ready
        if (p == "Home") { if (!home) home_since = now; home = true; joining = false; }
        else if (p == "HomeContainer" || p == "RootSwitchNavigator") {} // around a page, not one
        else { home = false; if (p == "Catalog" || p == "AvatarEditor" || p == "AvatarExperienceRoot") shop = true; else if (p == "Startup") shop = false; } // Startup: a new menu
    }
    void join() { joining = true; }
    // busy: how many samples in a row, 2 s apart, the scripts needed most of a core. touched: when the player last pressed or moved something.
    bool due(long now, int busy, long touched, bool talking) const {
        if (!shop || !home || joining || talking || busy < 3 || now - home_since < 400) return false;
        return now - home_since < 3000 || now - touched >= 1500; // on arriving, or in a quiet moment
    }
};
