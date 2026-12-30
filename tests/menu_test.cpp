// The rule in android/java/menu.h, played through with what a console's report said (1.0.5, 30 December 2026). c++ -std=c++20 tests/menu_test.cpp && ./a.out
#include "../android/java/menu.h"
#include <cstdio>
static int bad; static void is(const char* what, bool got, bool want) { if (got != want) ++bad; std::printf("%s %s\n", got == want ? "PASS" : "FAIL", what); }
int main() {
    MenuRule m; long t = 1000000; const long quiet = 0;
    auto pages = [&](std::initializer_list<const char*> l) { for (auto p : l) m.page(p, t); };
    pages({"PlatformAccountRouter", "Startup", "Home", "HomeContainer", "RootSwitchNavigator"}); is("a busy menu, the shop never opened", m.due(t + 9000, 9, quiet, false), false);
    pages({"Catalog", "LandingPageSwitchNavigator", "AvatarExperienceMainStackNavigator", "AvatarExperienceRoot", "Catalog"}); is("in the shop itself", m.due(t + 90000, 40, quiet, false), false);
    t += 90000; pages({"Chat"}); is("on another page after it", m.due(t + 90000, 80, quiet, false), false);
    t += 40000; pages({"Home", "HomeContainer"}); is("at once on Home: the page is still coming", m.due(t + 100, 80, t, false), false);
    is("back on Home, scripts busy", m.due(t + 500, 80, t + 499, false), true); is("back on Home, scripts quiet", m.due(t + 500, 0, quiet, false), false);
    is("while talking", m.due(t + 500, 80, quiet, true), false); m.join(); is("while a game is being joined", m.due(t + 500, 80, quiet, false), false); pages({"Home"});
    is("busy only later, the player is choosing a game", m.due(t + 12000, 3, t + 11500, false), false); is("busy only later, a quiet moment", m.due(t + 12000, 3, t + 10000, false), true);
    pages({"ExperienceDetail"}); is("a game's page is open", m.due(t + 20000, 9, quiet, false), false);
    pages({"Startup", "Home"}); is("after the menu was started again: not a second time", m.due(t + 60000, 30, quiet, false), false);
    pages({"AvatarEditor", "Home"}); is("the editor opened after that", m.due(t + 60000, 30, quiet, false), true);
    std::printf("%d wrong\n", bad); return bad != 0;
}
