// Two things Rokori's own Java does for the engine, and the engine cannot do without: answering its permission questions, and keeping the player
// signed in. The engine holds its cookies in memory only; Java saves them and hands them back at the next start.
// A sign-in is a secret: nothing here logs, prints or shows a cookie or a name, only sizes. The app encrypts what is saved (RX_SECRET).
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <string>
#include "../guest/json.h"
#include "../guest/rx.h"
extern "C" { long syscall(long, ...); int __android_log_print(int, const char*, const char*, ...); size_t cordial_base_url(char*, size_t);
int cordial_messagebus_set_request_handler_async(void*, void*, void*, int, const char*, const char*, int (*)(const char*, char*, size_t), char*, size_t);
int cordial_cookies_get_for_domain(void*, const char*, const char*, char*, size_t, size_t*, char*, size_t); int cordial_cookies_register_handler(void*, char*, size_t); void cordial_cookies_set_host_sink(void (*)(const char*));
int cordial_call_static_strings(void*, const char*, const char* const*, size_t, char*, size_t); void cordial_identity_set_sinks(void (*)(const char*), void (*)()); void cordial_identity_publish(long long, const char*, const char*, long long, int, int); }
#define LOGI(...) __android_log_print(4, "platform", __VA_ARGS__)
#define SETTINGS "com/roblox/engine/jni/NativeSettingsInterface"
static void* g_engine; static void* sym(const char* n) { return dlsym(g_engine, (std::string("Java_com_roblox_") + n).c_str()); }

// ---- permissions ----
static int answer(const char* request, char* out, size_t n, bool ask) {
    const std::string r = request ? request : ""; std::string missing; const char* mic = "";
    if (r.find("\"MICROPHONE_ACCESS\"") != r.npos) { const long may = syscall(RX_AUDIO, ask ? RXA_ASK_MIC : RXA_MAY_LISTEN); mic = may > 0 ? ", microphone allowed" : may < 0 ? ", microphone refused" : ", microphone not decided yet"; if (may <= 0) missing += "\"MICROPHONE_ACCESS\","; }
    for (const char* p : {"CAMERA_ACCESS", "CONTACTS_ACCESS", "WRITE_MEDIA_STORAGE", "POST_NOTIFICATIONS", "MEDIA_PICKER"}) if (r.find(std::string("\"") + p + "\"") != r.npos) missing += std::string("\"") + p + "\","; // there is no such thing here
    if (!missing.empty()) missing.pop_back(); snprintf(out, n, "{\"status\":\"%s\",\"missingPermissions\":[%s]}", missing.empty() ? "AUTHORIZED" : "DENIED", missing.c_str());
    LOGI("permission %s: %s%s", ask ? "request" : "question", missing.empty() ? "yes" : "no", mic); return 1;
}
static int has(const char* r, char* o, size_t n) { return answer(r, o, n, false); } static int request(const char* r, char* o, size_t n) { return answer(r, o, n, true); }
static int supports(const char*, char* o, size_t n) { snprintf(o, n, "{\"permissions\":[\"MICROPHONE_ACCESS\",\"LOCAL_NETWORK\"]}"); return 1; }

static int upsell(const char* r, char* o, size_t n) { std::string s = r ? r : ""; const size_t a = s.find('['), b = s.find(']'); snprintf(o, n, "{\"upsellStatus\":\"HIDE\",\"hiddenUpsellPermissions\":%s}", a != s.npos && b != s.npos && b > a ? s.substr(a, b - a + 1).c_str() : "[]"); return 1; } // no page to send the player to
extern "C" int cordial_messagebus_make_request(void*, const char*, const char*, const char*, void (*)(const char*));
extern "C" void rxj_ask_permissions(void) { // tests only: the questions the engine asks for voice chat, over the engine's own bus
    for (const char* m : {"SupportsPermissions", "HasPermissions", "PermissionsRequest", "ShouldShowPermissionUpsell"}) { LOGI("test: asking %s", m); cordial_messagebus_make_request(sym("universalapp_messagebus_MessageBus_makeRequestRaw"), "PermissionsProtocol", m, "{\"permissions\":[\"MICROPHONE_ACCESS\"]}", [](const char* a) { LOGI("test: answer %s", a); }); }
}

// ---- staying signed in ----
static std::string g_base, g_saved, g_who, g_back; /* g_back: saved cookies the engine has not taken yet */ static std::atomic<bool> g_changed{true}; static std::atomic<int> g_news{0}; static bool g_kept, g_out; static pthread_mutex_t g_m = PTHREAD_MUTEX_INITIALIZER; static std::string g_pending;
static double number(const std::string& j, const char* k) { const std::string q = std::string("\"") + k + "\""; size_t i = j.find(q); if (i == j.npos) return 0; i = j.find_first_not_of(" :\t", i + q.size()); if (i == j.npos) return 0; return !j.compare(i, 4, "true") ? 1 : strtod(j.c_str() + i, nullptr); }
static long long whole(const std::string& j, const char* k) { const std::string q = std::string("\"") + k + "\""; size_t i = j.find(q); if (i == j.npos) return 0; i = j.find_first_not_of(" :\t\"", i + q.size()); return i == j.npos ? 0 : strtoll(j.c_str() + i, nullptr, 10); }
static void publish(const std::string& who) { std::string name, shown; json_string(who, "username", name); json_string(who, "displayName", shown); if (long long id = whole(who, "userId")) cordial_identity_publish(id, name.c_str(), shown.c_str(), (long long)number(who, "membershipType"), number(who, "isUnder13") != 0, number(who, "hasRobloxSubscription") != 0); }
static void signed_in(const char* who) { pthread_mutex_lock(&g_m); g_pending = who ? who : ""; pthread_mutex_unlock(&g_m); g_news = 1; g_changed = true; }
static void signed_out() { g_news = 2; g_changed = true; }
// The engine's jar as "name=value; name=value", the form it takes back. It comes out as tab-separated lines: domain, flag, path, secure, expiry, name, value.
static bool jar(std::string& out) {
    static void* f; if (!f) f = sym("engine_jni_NativeSettingsInterface_nativeGetCookiesInNetscapeFormat"); out.clear(); static char b[65536]; size_t need = 0; char e[256] = ""; if (!f || cordial_cookies_get_for_domain(f, SETTINGS, g_base.c_str(), b, sizeof b, &need, e, sizeof e)) return false;
    for (char* p = b; *p;) { char* end = strchr(p, ';'); const size_t n = end ? size_t(end - p) : strlen(p); std::string line(p, n); p += n + (end != nullptr); int tab = 0; size_t at = 0; for (size_t i = line.find('\t'); i != line.npos && tab < 5; i = line.find('\t', i + 1)) { ++tab; at = i + 1; }
        if (tab < 5) continue; const size_t v = line.find('\t', at); const std::string name = line.substr(at, v == line.npos ? v : v - at); if (name.empty()) continue; if (!out.empty()) out += "; "; out += name + "=" + (v == line.npos ? "" : line.substr(v + 1)); }
    memset(b, 0, sizeof b); return true;
}
static bool has_session(const std::string& c) { return c.find("SECURITY=") != c.npos; }
// Before anything else is started: the engine asks who is signed in while it takes its first settings, and an answer of "nobody" there leads to the
// landing page, whatever cookies it is given afterwards.
static std::string without_session(const std::string& c) { std::string out; for (size_t i = 0; i < c.size();) { size_t j = c.find("; ", i); if (j == c.npos) j = c.size(); const std::string one = c.substr(i, j - i); if (!has_session(one)) out += (out.empty() ? "" : "; ") + one; i = j + 2; } return out; }
extern "C" void rxj_test_sign_out() { signed_out(); } // tests only
void platform_who(void* engine) {
    g_engine = engine;    char u[256] = ""; cordial_base_url(u, sizeof u); g_base = u;
    static char b[65536]; const long n = syscall(RX_SECRET, RXS_LOAD, RXS_SIGN_IN, b, sizeof b); if (n <= 0 || n > long(sizeof b)) { LOGI("no saved sign-in"); return; } std::string all(b, size_t(n)); memset(b, 0, sizeof b);
    const size_t nl = all.find('\n'); if (nl == all.npos) return; g_back = all.substr(0, nl); g_who = all.substr(nl + 1); g_saved = all; if (has_session(g_back) && !g_who.empty()) publish(g_who);
}
void platform_start(void* engine) {
    g_engine = engine; char e[256] = ""; void *set = sym("universalapp_messagebus_MessageBus_setRequestHandlerAsyncRaw"), *pub = sym("universalapp_messagebus_MessageBus_publishProtocolMethodResponseRaw"), *res = sym("universalapp_messagebus_MessageBus_callResponseHandlerRaw"); int bad = 0;
    auto on = [&](const char* m, int (*f)(const char*, char*, size_t)) { bad |= cordial_messagebus_set_request_handler_async(set, pub, res, 1, "PermissionsProtocol", m, f, e, sizeof e); };
    on("HasPermissions", has); on("PermissionsRequest", request); on("SupportsPermissions", supports); on("ShouldShowPermissionUpsell", upsell); on("ShouldShowRequestPermissionRationale", upsell); LOGI("permissions: %s %s", bad ? "NOT connected" : "connected", e);
    cordial_identity_set_sinks(signed_in, signed_out); cordial_cookies_set_host_sink([](const char*) { g_changed = true; }); if (void* f = sym("universalapp_cookie_JNICookieProtocol_updateOnSetCookieHandler")) cordial_cookies_register_handler(f, e, sizeof e);
}
// Gives the saved cookies back. The engine ignores them, without a word, until its web client is set up, so they are read back: only what is found there
// counts. Called after each step of the start until it works, which must be before the engine asks Rokori who is signed in.
bool platform_restore(const char* when) {
    if (g_back.empty()) return true; void* f = sym("engine_jni_NativeSettingsInterface_nativeSetMultipleCookies"); if (!f) return false; char e[256] = ""; const char* a[] = {g_base.c_str(), g_back.c_str()}; cordial_call_static_strings(f, SETTINGS, a, 2, e, sizeof e);
    std::string now; if (!jar(now)) return false; bool all = true; for (size_t i = 0; i < g_back.size();) { size_t j = g_back.find("; ", i); if (j == g_back.npos) j = g_back.size(); const std::string one = g_back.substr(i, j - i); if (("; " + now + "; ").find("; " + one + "; ") == now.npos) all = false; i = j + 2; }
    if (!all) return false; LOGI("saved sign-in accepted %s: %zu bytes, %s", when, g_back.size(), has_session(g_back) ? "with a session" : "without a session"); g_back.assign(g_back.size(), 0); g_back.clear(); return true;
}
// Every two seconds at most, on Android's main thread. The app may be closed at any moment without a word, so nothing waits for an ending.
void platform_tick(long now_ms) {
    static long next; if (now_ms < next && !g_changed) return; static long last; if (g_changed && now_ms - last < 500) return; g_changed = false; last = now_ms; next = now_ms + 2000;
    if (int k = g_news.exchange(0)) { if (k == 1) { pthread_mutex_lock(&g_m); g_who.swap(g_pending); g_pending.clear(); pthread_mutex_unlock(&g_m); publish(g_who); g_out = false; } else { g_who.clear(); g_out = true; } }
    if (!g_back.empty()) { static int tries; if (platform_restore("late") || ++tries < 30) return; LOGI("saved sign-in was never accepted; kept for the next start"); g_back.clear(); g_kept = true; } // until then nothing may be saved over it
    std::string c; if (!jar(c) || (c.empty() && !g_out)) return; if (g_out) c = without_session(c); // signed out: never kept, even while the engine still holds it
    // A session that is gone without a sign-out may only be gone for a moment. It is given up when it stays away.
    static long gone; const bool had = has_session(g_saved), has_now = has_session(c); if (had && !has_now && !g_out) { if (g_kept) return; if (!gone) gone = now_ms; if (now_ms - gone < 20000) { g_changed = false; return; } } else gone = 0; if (has_now) g_kept = false; std::string all = c + "\n" + (has_session(c) ? g_who : ""); if (all == g_saved) return;
    static int told = -1; const int now = has_session(c); if (syscall(RX_SECRET, RXS_SAVE, RXS_SIGN_IN, all.data(), all.size()) == 0) { g_saved = all; if (told != now) { told = now; LOGI("sign-in saved, %s", now ? "with a session" : "without a session"); } }
}
