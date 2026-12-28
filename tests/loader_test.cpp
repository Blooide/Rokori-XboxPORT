// Linux test of the shared loader. Usage: loader_test selftest.so [libroblox.so]
#include "../loader/elf_loader.h"
#include <csetjmp>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
static jmp_buf g_back; static char g_name[256]; static int g_bad;
static void missing(const char* n) { strncpy(g_name, n, 255); longjmp(g_back, 1); }
SYSV static long host_mix(long a, long b, long c, long d, long e, long f, long g, long h, double x) { return a + b * 10 + c + d + e + f + g + h * 100 + long(x * 1000); }
SYSV static long cb(long a, double d) { return a * long(d); }
SYSV static void guard_fail() { puts("stack guard failure"); std::abort(); }
static void check(bool ok, const char* w) { printf("%s %s\n", ok ? "PASS" : "FAIL", w); g_bad += !ok; }
static std::vector<uint8_t> slurp(const char* p) { std::ifstream f(p, std::ios::binary); return {std::istreambuf_iterator<char>(f), {}}; }
int main(int c, char** v) {
    auto d = slurp(v[1]); elf::Image m;
    auto r = m.load(d.data(), d.size(), [](const char* n) -> void* {
        if (!strcmp(n, "host_mix")) return (void*)host_mix;
        if (!strcmp(n, "__stack_chk_fail")) return (void*)guard_fail; return nullptr; }, missing);
    check(r.ok, ("self-test loads " + r.error).c_str()); if (!r.ok) return 1;
    m.run_initializers();
    auto f = [&](const char* n) { void* p = m.find(n); check(p, n); return p; };
    check(((long(SYSV*)())f("st_constructor"))() == 77, "constructor ran");
    check(((long(SYSV*)(int))f("st_tables"))(1) == 1 * 0 + ((((1 + 1) * 3 + 1) * 3) * 3 + 1) + 'b', "relocated tables");
    auto guard = (long(SYSV*)(int))f("st_guard"); long got = 0;
    check(elf::ThreadBlock::fs_works(), "FS register available");
    { elf::ThreadBlock t(0x1122334455667788); got = guard(3); }
    check(got == 63 * 32 + 3 * 64, "stack guard through FS");
    { // the same library with FS reads redirected, as on the console
        elf::Image w; auto q = w.load(d.data(), d.size(), [](const char* n) -> void* { return !strcmp(n, "__stack_chk_fail") ? (void*)guard_fail : nullptr; }, missing, elf::ThreadRegister::Gs);
        check(q.ok && q.guardReads >= 2 && q.selfReads == 1, "self-test loads with GS"); if (!q.ok) return 1;
        auto g2 = (long(SYSV*)(int))w.find("st_guard"); auto id = (long(SYSV*)())w.find("st_thread"); long who, want;
        { elf::ThreadBlock t(0x55667788, elf::ThreadRegister::Gs); got = g2(3); who = id(); want = long(elf::ThreadBlock::identity(elf::ThreadRegister::Gs)); }
        check(got == 63 * 32 + 3 * 64, "stack guard through GS"); check(who && who == want, "thread identity through GS");
    }
    check(((long(SYSV*)(long))f("st_host"))(1) == host_mix(1, 2, 3, 4, 5, 6, 7, 8, .5) + 1, "library calls host");
    check(((long(SYSV*)(void*, double))f("st_callback"))((void*)cb, 5.0) == 202, "host callback");
    auto miss = (void(SYSV*)())f("st_missing");
    if (!setjmp(g_back)) { miss(); check(false, "missing import returned"); } else check(!strcmp(g_name, "not_there_yet"), "missing import is named");
    // damaged files must be refused or loaded, never crash the loader
    for (unsigned i = 0; i < 4000; ++i) { auto x = d; srand(i); for (int k = 0; k < 4; ++k) x[(i & 1 ? rand() % 1024 : rand() % x.size())] = uint8_t(rand());
        elf::Image z; z.load(x.data(), i % 5 ? x.size() : rand() % x.size(), [](const char*) -> void* { return nullptr; }, missing); }
    check(true, "4000 damaged files handled");
    if (c > 2) {
        auto e = slurp(v[2]); elf::Image g; auto q = g.load(e.data(), e.size(), [](const char*) -> void* { return nullptr; }, missing);
        check(q.ok, ("engine loads " + q.error).c_str());
        printf("engine: span %zu MiB, relative %zu, symbolic %zu, imports %zu, missing %zu, initializers %zu\n", g.span() >> 20, q.relative, q.symbolic, q.functions, q.missing.size(), q.initializers);
        check(q.relative == 572132 && q.symbolic == 545 + 60 + 22, "relocation counts match llvm-readelf");
        elf::Image w; auto t0 = clock(); auto s = w.load(e.data(), e.size(), [](const char*) -> void* { return nullptr; }, missing, elf::ThreadRegister::Gs);
        printf("redirected: %zu guard, %zu identity, %.0f ms with checks on\n", s.guardReads, s.selfReads, 1000.0 * (clock() - t0) / CLOCKS_PER_SEC);
        check(s.ok && s.guardReads == 2867 && s.selfReads == 7, "every FS read redirected, counts match the disassembly");
        size_t diff = 0; for (size_t i = 0x1e00000; i < 0x6da0000; ++i) diff += w.base()[i] != g.base()[i]; // code only; relocated data differs by base
        check(diff == 2867 + 7 * 2, "no other code byte changed");
        check(g.find("JNI_OnLoad") != nullptr, "JNI_OnLoad found");
    }
    printf("%d failures\n", g_bad); return g_bad != 0;
}
