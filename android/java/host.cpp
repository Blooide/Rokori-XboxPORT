// What Cordial's Java classes expect from its Linux launcher, answered for this app.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <map>
#include <mutex>
#include <string>
#include <unistd.h>
#include <unwind.h>
#include <vector>
#include "../guest/rx.h"
extern "C" long syscall(long, ...);

extern "C" int __android_log_print(int, const char*, const char*, ...);
#define LOGI(...) __android_log_print(4, "java", __VA_ARGS__)

// ---- crash traces ----
struct Walk { void** out; int n, max; };
static _Unwind_Reason_Code step(_Unwind_Context* c, void* p) { auto* w = static_cast<Walk*>(p); if (w->n == w->max) return _URC_END_OF_STACK; w->out[w->n++] = reinterpret_cast<void*>(_Unwind_GetIP(c)); return _URC_NO_REASON; }
extern "C" int backtrace(void** out, int max) { Walk w{out, 0, max}; _Unwind_Backtrace(step, &w); return w.n; }
extern "C" void backtrace_symbols_fd(void* const* f, int n, int) { for (int i = 0; i < n; ++i) { Dl_info d{}; if (dladdr(f[i], &d)) LOGI("  #%d %s+0x%lx", i, d.dli_fname, (unsigned long)((char*)f[i] - (char*)d.dli_fbase)); } }

// ---- things the engine asked Java for that nothing answers: named once each ----
extern "C" void cordial_unimplemented_record(const char* a, const char* b) {
    static std::mutex m; static std::map<std::string, int> seen; std::string k = std::string(a ? a : "") + " " + (b ? b : "");
    std::lock_guard<std::mutex> l(m); if (!seen[k]++) LOGI("not answered: %s", k.c_str());
}

// ---- local storage ----
static std::mutex g_store; static std::map<std::pair<long long, std::string>, std::string> g_values;
// Kept between starts, through RX_SECRET: Rokori may put anything here. Laid out as user, key size, value size, key, value. Call with g_store held.
static void storage_load() {
    static bool done; if (done) return; done = true; long n = syscall(RX_SECRET, RXS_LOAD, RXS_STORAGE, nullptr, 0); if (n <= 0) return; std::string s(size_t(n), 0); if (syscall(RX_SECRET, RXS_LOAD, RXS_STORAGE, s.data(), s.size()) != n) return;
    for (size_t i = 0; i + 16 <= s.size();) { long long u; unsigned k, v; memcpy(&u, &s[i], 8); memcpy(&k, &s[i + 8], 4); memcpy(&v, &s[i + 12], 4); i += 16; if (size_t(k) + v > s.size() - i) return; g_values[{u, s.substr(i, k)}] = s.substr(i + k, v); i += size_t(k) + v; }
}
static void storage_save() { std::string s; for (auto& e : g_values) { const long long u = e.first.first; const unsigned k = unsigned(e.first.second.size()), v = unsigned(e.second.size()); s.append((const char*)&u, 8).append((const char*)&k, 4).append((const char*)&v, 4).append(e.first.second).append(e.second); } syscall(RX_SECRET, RXS_SAVE, RXS_STORAGE, s.data(), s.size()); }
extern "C" int cordial_local_storage_get(long long user, const char* key, char* out, size_t cap, int* found, size_t* len) {
    std::lock_guard<std::mutex> l(g_store); storage_load(); auto it = g_values.find({user, key ? key : ""}); *found = it != g_values.end(); *len = 0; if (!*found) return 0;
    if (it->second.size() > cap) return -1; memcpy(out, it->second.data(), it->second.size()); *len = it->second.size(); return 0;
}
extern "C" int cordial_local_storage_set(long long user, const char* key, const char* v, size_t n) { std::lock_guard<std::mutex> l(g_store); storage_load(); g_values[{user, key ? key : ""}] = std::string(v, n); storage_save(); return 0; }
extern "C" int cordial_local_storage_delete(long long user, const char* key) { std::lock_guard<std::mutex> l(g_store); storage_load(); g_values.erase({user, key ? key : ""}); storage_save(); return 0; }
extern "C" int cordial_local_storage_delete_user(long long user) { std::lock_guard<std::mutex> l(g_store); storage_load(); for (auto it = g_values.begin(); it != g_values.end();) it = it->first.first == user ? g_values.erase(it) : std::next(it); storage_save(); return 0; }

// ---- start-up, called by the app ----
extern "C" { void* cordial_jni_create_vm(); int cordial_jni_call_onload(void*, char*, size_t); int cordial_jni_dump_classes(const char*); }
extern "C" int rxj_load(void) { // JNI version on success
    setvbuf(stdout, nullptr, _IOLBF, 1024); setvbuf(stderr, nullptr, _IOLBF, 1024);
    void* so = dlopen("libroblox.so", 0); void* fn = so ? dlsym(so, "JNI_OnLoad") : nullptr; if (!fn) return -10;
    if (!cordial_jni_create_vm()) return -11; char err[512] = ""; LOGI("calling JNI_OnLoad");
    int r = cordial_jni_call_onload(fn, err, sizeof err); if (r < 0) LOGI("JNI_OnLoad failed: %s", err); return r;
}
extern "C" void rxj_dump(void) { cordial_jni_dump_classes("/data/java-surface.txt"); }
