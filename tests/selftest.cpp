// A tiny Android library that proves loaded code really runs: constructor, relocated tables,
// stack guard, floating point, callbacks both ways, and a missing import.
#define X extern "C" __attribute__((visibility("default")))
extern "C" { long host_mix(long, long, long, long, long, long, long, long, double); void not_there_yet(); extern long __stack_chk_guard; [[noreturn]] void __stack_chk_fail(); }
static long built; static long fa(long x) { return x + 1; } static long fb(long x) { return x * 3; }
typedef long (*Fn)(long); Fn table[] = {fa, fb, fa, fb, fb, fa}; const char* words[] = {"alpha", "beta", "gamma"};
__attribute__((constructor)) static void init() { built = 77; }
X long st_constructor() { return built; }
X long st_tables(int i) { long v = i; for (auto f : table) v = f(v); return v + words[i % 3][0]; }
X long st_guard(int n) { volatile char b[64]; for (int i = 0; i < 64; ++i) b[i] = char(i + n); long s = 0; for (int i = 0; i < 64; ++i) s += b[i]; return s; }
X long st_host(long a) { return host_mix(a, 2, 3, 4, 5, 6, 7, 8, 0.5) + 1; }
X long st_callback(long (*cb)(long, double), double d) { return cb(40, d) + 2; }
X long st_thread() { long v; __asm__ volatile("movq %%fs:0, %0" : "=r"(v)); return v; }
X void st_missing() { not_there_yet(); }
