// Web pages the engine asks for: Rokori's robot test at sign-in, two-step checks, help pages. The engine talks over its message bus
// (WebViewProtocol); the app shows the page in a real web view and the player deals with it. Nothing here answers for the player.
// Addresses can carry a user name or a ticket: only scheme, host and path are ever logged.
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <jnivm.h>
#include <memory>
#include <string>
#include "../guest/json.h"
#include "../guest/rx.h"
namespace cordial { jnivm::ENV* process_env(); }
extern "C" { long syscall(long, ...); int __android_log_print(int, const char*, const char*, ...);
int cordial_messagebus_subscribe(void*, const char*, void (*)(const char*), char*, size_t); int cordial_messagebus_set_request_handler(void*, const char*, const char*, int (*)(const char*, char*, size_t), char*, size_t);
int cordial_deeplink_protocol_string(void*, const char*, char*, size_t, char*, size_t); int cordial_appbridge_call_bare(void*, char*, size_t); int cordial_call_static_strings(void*, const char*, const char* const*, size_t, char*, size_t); }
#define LOGI(...) __android_log_print(4, "web", __VA_ARGS__)
static void* g_engine; static void* sym(const char* n) { return dlsym(g_engine, (std::string("Java_com_roblox_") + n).c_str()); }
static long web(long op, long a = 0, long b = 0) { return syscall(RX_WEB, op, a, b); }
// The engine keeps the protocol's names itself and they change between versions, so they are asked for, as Rokori's own app does.
static std::string name(const char* getter) { char b[128] = "", e[256] = ""; if (cordial_deeplink_protocol_string(sym((std::string("protocols_webview_WebViewProtocol_") + getter).c_str()), "com/roblox/protocols/webview/WebViewProtocol", b, sizeof b, e, sizeof e)) LOGI("%s: %s", getter, e); return b; }
static std::string message_id(const std::string& protocol, const std::string& method) {
    using jnivm::String; using Call = jstring (*)(JNIEnv*, jobject, jstring, jstring); auto* env = cordial::process_env(); void* f = sym("universalapp_messagebus_MessageBus_getMessageId"); if (!f || !env) return {};
    auto ref = [&](auto p) { return jnivm::JNITypes<decltype(p)>::ToJNIType(env, p); }; auto cls = env->GetClass("com/roblox/universalapp/messagebus/MessageBus"); auto a = std::make_shared<String>(protocol), b = std::make_shared<String>(method);
    auto* r = reinterpret_cast<String*>(reinterpret_cast<Call>(f)(env->GetJNIEnv(), (jobject)ref(cls), (jstring)ref(a), (jstring)ref(b))); return r ? static_cast<const std::string&>(*r) : std::string();
}
static std::string k_url, k_title, k_type, k_available;
static std::string shown(const std::string& url) { return url.substr(0, url.find_first_of("?#")); }
static int available(const char*, char* out, size_t n) { const bool yes = web(RXW_HAS) > 0; LOGI("is there a web view? %s", yes ? "yes" : "no"); snprintf(out, n, "{\"%s\":%s}", k_available.c_str(), yes ? "true" : "false"); return 1; }
static void open_window(const char* json) {
    std::string url, title, type; if (!json_string(json ? json : "", k_url, url)) { LOGI("asked for a page without an address"); return; } json_string(json, k_title, title); json_string(json, k_type, type);
    LOGI("page wanted: %s (type %s)", shown(url).c_str(), type.empty() ? "-" : type.c_str()); if (web(RXW_OPEN, (long)url.c_str(), (long)title.c_str()) <= 0) LOGI("the app has no web view to show it in");
}
static void close_window(const char*) { LOGI("page no longer wanted"); web(RXW_CLOSE); }
static void change_window(const char* json) { std::string url; if (json_string(json ? json : "", k_url, url)) { LOGI("page changed to %s", shown(url).c_str()); web(RXW_OPEN, (long)url.c_str(), (long)""); } }
static void shared(const char* key, const char* value) { static void* fire = sym("engine_jni_memstorage_MemStorage_fire"); char e[256] = ""; const char* a[] = {key, value}; if (!fire || cordial_call_static_strings(fire, "com/roblox/engine/jni/memstorage/MemStorage", a, 2, e, sizeof e)) LOGI("%s was not delivered %s", key, e); }
// On Android's main thread: hands the engine what the page or the player did.
void web_tick() {
    static char b[16384]; static void *say = sym("protocols_webview_WebViewProtocol_signalJavascriptCallback"), *publish = sym("universalapp_messagebus_MessageBus_publishRaw"); static const std::string closed = message_id(name("getProtocolName"), name("getHandleWindowCloseId"));
    char e[256] = ""; const long k = web(RXW_NEXT, (long)b, sizeof b);
    if (k == RXWE_MESSAGE) { // Two receivers exist and a page belongs to one of them: WebViewService listens on the message bus, BrowserService (the robot test) in MemStorage.
        const char* a[] = {b}; cordial_call_static_strings(say, "com/roblox/protocols/webview/WebViewProtocol", a, 1, e, sizeof e); shared("BrowserService.JavaScriptCallback", b); memset(b, 0, sizeof b); LOGI("the page's message was passed on %s", e); }
    else if (k == RXWE_CLOSED) { const char* a[] = {closed.c_str(), "{}"}; cordial_call_static_strings(publish, "com/roblox/universalapp/messagebus/MessageBus", a, 2, e, sizeof e); shared("BrowserService.BrowserWindowClosed", ""); LOGI("the player closed the page %s", e); }
}
void web_start(void* engine) {
    g_engine = engine; char e[256] = ""; void *sub = sym("universalapp_messagebus_MessageBus_doSubscribeRaw"), *ask = sym("universalapp_messagebus_MessageBus_setRequestHandlerRaw"); int bad = 0;
    const std::string p = name("getProtocolName"); k_url = name("getUrlKey"); k_title = name("getTitleKey"); k_type = name("getWindowTypeKey"); k_available = name("getAvailableKey");
    bad |= cordial_messagebus_set_request_handler(ask, p.c_str(), name("getIsAvailableId").c_str(), available, e, sizeof e);
    auto listen = [&](const char* getter, void (*f)(const char*)) { const std::string id = message_id(p, name(getter)); LOGI("listening for %s", id.c_str()); bad |= id.empty() || cordial_messagebus_subscribe(sub, id.c_str(), f, e, sizeof e); };
    listen("getOpenWindowId", open_window); listen("getCloseWindowId", close_window); listen("getMutateWindowId", change_window);
    if (void* f = sym("protocols_webview_WebViewProtocol_initializeAndroidWebViewProtocol")) bad |= cordial_appbridge_call_bare(f, e, sizeof e); LOGI("web pages: %s %s", bad ? "NOT connected" : "connected", e);
}
