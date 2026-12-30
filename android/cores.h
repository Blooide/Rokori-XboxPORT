// Which processor cores this app really gets, by trying: Windows' own lists differ in what they say about a console's.
#pragma once
#include <cstdint>
#include <string>
namespace rx {
extern uint64_t usable_cores;     // a bit for each; what Android code is told. 0: not measured, then all there are
std::string use_all_cores();      // asks Windows for every core, keeps that if it gets more done, and says what came of it. Takes about 0.2 s
int core_count();
}
