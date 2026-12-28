#include "../shell/gles_test.h"
#include <cstdio>
int main() { bool ok = RunGlesTest(nullptr, nullptr, [](std::wstring const& s) { printf("%ls\n", s.c_str()); fflush(stdout); }); puts(ok ? "all graphics checks passed" : "graphics checks FAILED"); return !ok; }
