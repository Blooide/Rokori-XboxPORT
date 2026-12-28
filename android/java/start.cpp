// Starts the engine in the order Android's own activity does. The order follows Cordial's launcher (GPL-3.0), which worked it out.
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <pthread.h>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <vector>
#include "../../third_party/cordial/native/flag_names.inc"
#include "../guest/rx.h"
extern "C" {
int __android_log_print(int, const char*, const char*, ...);
int ALooper_pollOnce(int, int*, int*, void**); void* ALooper_prepare(int); void app_set_screen(int, int);
int cordial_init_client_settings(void*, const char*, const char*, const char*, int*, char*, size_t); int cordial_init_flags(void*, const char*, char*, size_t); int cordial_post_client_settings_loaded(void*, char*, size_t);
void cordial_set_bootstrap(void (*)()); long cordial_game_activity_init(void*, const char*, const char*, const char*, char*, size_t); int cordial_game_activity_start(long, int, int, int, char*, size_t);
int cordial_call_static_strings(void*, const char*, const char* const*, size_t, char*, size_t); int cordial_call_static_bool_string(void*, const char*, int, const char*, char*, size_t);
int cordial_set_device_info(void*, int, int, char*, size_t); int cordial_init_storage_manager(void*, const char*, const char*, char*, size_t); int cordial_asset_manager_init(void*, char*, size_t); int cordial_storage_init(void*, const char*, const char*, char*, size_t);
int cordial_local_storage_set_platform_impl(void*, char*, size_t); int cordial_set_init_params(void*, const char*, int, int, char*, size_t); int cordial_update_screen_orientation(void*, int, int, char*, size_t); int cordial_read_local_flags(void*, char*, size_t); int cordial_call_bare(void*, char*, size_t);
int cordial_activity_lifecycle(void*, const char*, char*, size_t); int cordial_appbridge_call_bare(void*, char*, size_t); int cordial_appbridge_init(void*, const char*, int, int, char*, size_t); int cordial_appbridge_start_app(void*, const char*, int, int, char*, size_t);
int cordial_appbridge_update_surface_app(void*, const char*, int, int, char*, size_t); int cordial_appbridge_update_surface_game(void*, const char*, int, int, char*, size_t);
void cordial_set_display_size(int, int); void cordial_set_display_physical_mm(int, int); void cordial_set_ui_mode_night(int); void cordial_set_files_dir(const char*); void cordial_set_touchscreen_present(int); size_t cordial_build_user_agent(char*, size_t); int cordial_game_activity_set_input_connection(long, char*, size_t);
int cordial_game_activity_window_focus(long, int, char*, size_t);
}
extern "C" { long syscall(long, ...); int cordial_pass_current_refresh_rate(void*, float, char*, size_t); int cordial_pass_supported_refresh_rates(void*, const float*, size_t, char*, size_t);
int cordial_input_gamepad_connect(void*, int, int, char*, size_t); int cordial_input_gamepad_disconnect(void*, int, char*, size_t); int cordial_input_gamepad_button(void*, int, int, int, char*, size_t); int cordial_input_gamepad_axis(void*, int, int, float, float, float, char*, size_t);
int cordial_input_gamepad_supported_key(void*, int, int, int, int, char*, size_t); int cordial_input_gamepad_supported_motion(void*, int, int, int, int, int, char*, size_t);
long long cordial_textbox_handle(); unsigned cordial_textbox_generation(); int cordial_textbox_text(char*, int); int cordial_input_sync_textbox(void*, const char*, int, char*, size_t); int cordial_input_pass_text(void*, long long, const char*, int, int, char*, size_t); int cordial_input_return_pressed(void*, long long, char*, size_t); int cordial_input_update_keyboard_size(void*, int, int, int, int, int, char*, size_t); }
struct TextBox { float x, y, width, height, font_size; int multiline, x_alignment, y_alignment, text_color, font, text_input_type, return_key_type, manual_focus_release, text_wrapped, z14; }; /* as CordialTextBoxInfo */ extern "C" int cordial_textbox_info(TextBox*);
#define LOGI(...) __android_log_print(4, "start", __VA_ARGS__)
#define GL "com_roblox_engine_jni_NativeGLInterface_"
#define ST "com_roblox_engine_jni_NativeSettingsInterface_"
void web_start(void* engine); void web_tick(); void platform_start(void* engine); void platform_tick(long now_ms);
static void* g_engine; static char e[512]; static std::string g_settings; static int g_w, g_h; static const char* kAssets = "/data/assets/content"; static std::atomic<bool> g_run{true};
static void* sym(const char* n) { std::string s = std::string("Java_") + n; void* p = dlsym(g_engine, s.c_str()); if (!p) LOGI("%s is not in this engine", n); return p; }
template <class F, class... A> static bool step(const char* n, F f, A... a) { void* p = sym(n); if (!p) return false; char e[512] = ""; /* its own: steps run on several threads */ const char* s = strrchr(n, '_') + 1; LOGI("%s ...", s); int r = f(p, a..., e, sizeof e); LOGI("%s %s %s", s, r < 0 || e[0] ? "FAILED" : "ok", e); return r >= 0 && !e[0]; }
static bool strings(const char* n, const char* cls, std::vector<const char*> a) { return step(n, cordial_call_static_strings, cls, a.data(), a.size()); }
// Both the engine's own thread (through bootstrapTheApp) and rxj_run ask for this. Whoever comes second must wait until the flags are
// loaded: returning early let the engine go on without them, which it treats as fatal.
static void load_flags();
static void bootstrap() {
    static pthread_mutex_t m = PTHREAD_MUTEX_INITIALIZER; static pthread_cond_t c = PTHREAD_COND_INITIALIZER; static int state; static pthread_t owner;
    pthread_mutex_lock(&m);
    if (state == 1 && pthread_equal(owner, pthread_self())) { pthread_mutex_unlock(&m); return; } // called again from inside the loading itself
    while (state == 1) pthread_cond_wait(&c, &m);
    if (state == 2) { pthread_mutex_unlock(&m); return; }
    state = 1; owner = pthread_self(); pthread_mutex_unlock(&m); load_flags(); pthread_mutex_lock(&m); state = 2; pthread_cond_broadcast(&c); pthread_mutex_unlock(&m);
}
static void load_flags() {
    int code = 0; LOGI("client settings: %zu bytes", g_settings.size());
    step(GL "nativeInitClientSettings", cordial_init_client_settings, g_settings.c_str(), "", "", &code); LOGI("client settings code %d", code); step("com_roblox_client_flags_FlagJniInterface_nativeInitializeNativeFlags", cordial_init_flags, kFlagNames);
}
// Starts the engine's own controller, which then starts the interface once and keeps its services alive, the web page channel among them.
// nativeAppBridgeV2StartAppWithParams, an older way, must not be called as well: that starts the interface twice, and the engine often stopped for good.
static void start_controller() { step(GL "nativePostClientSettingsLoadedInitialization3", cordial_post_client_settings_loaded); step("com_roblox_client_startup_MainGameActivity_nativeRetryInit", cordial_appbridge_call_bare); }
// ---- controller and typing, on Android's main thread ----
static const struct { unsigned bit; int code; } kKeys[] = {{RXB_A, 96}, {RXB_B, 97}, {RXB_X, 99}, {RXB_Y, 100}, {RXB_LB, 102}, {RXB_RB, 103}, {RXB_LS, 106}, {RXB_RS, 107}, {RXB_MENU, 108}, {RXB_VIEW, 109}, {RXB_UP, 19}, {RXB_DOWN, 20}, {RXB_LEFT, 21}, {RXB_RIGHT, 22}}; // Android key codes
// Turns a change of the controller into the events Rokori's own app would send. As there: 1 is down, unlike KeyEvent; a stick is one position, given
// whole (right and up positive) for each of its two axes; a trigger goes in the third number.
template <class B, class A> static void pad_events(const rx_input& in, const rx_input& was, B button, A axis) {
    for (auto& k : kKeys) if ((in.buttons ^ was.buttons) & k.bit) button(k.code, in.buttons & k.bit ? 1 : 0);
    if (in.lx != was.lx || in.ly != was.ly) for (int a : {0, 1}) axis(a, in.lx, in.ly, 0.0f); if (in.rx != was.rx || in.ry != was.ry) for (int a : {11, 14}) axis(a, in.rx, in.ry, 0.0f);
    if (in.lt != was.lt) axis(17, 0.0f, 0.0f, in.lt); if (in.rt != was.rt) axis(18, 0.0f, 0.0f, in.rt);
}
// For the controller setup screen: the same path without Rokori, noting what it would have been told. Runs until stop is set.
extern "C" void rxj_pad_probe(rx_seen* s) {
    rx_input was{}; while (!s->stop) { rx_input in{}; syscall(RX_INPUT, &in); pad_events(in, was, [&](int code, int down) { s->last = code; s->down = down; for (auto& k : kKeys) if (k.code == code) s->keys = down ? s->keys | k.bit : s->keys & ~k.bit; },
        [&](int a, float x, float y, float z) { if (a == 0) { s->lx = x; s->ly = y; } else if (a == 11) { s->rx = x; s->ry = y; } else if (a == 17) s->lt = z; else if (a == 18) s->rt = z; }); was = in; s->ticks = s->ticks + 1; usleep(4000); }
}
static void input_tick() {
    #define IN "com_roblox_engine_jni_NativeInputInterface_"
    static void *con = sym(IN "nativeGamepadConnectEventWithGamepadType"), *dis = sym(IN "nativeGamepadDisconnectEvent"), *but = sym(IN "nativeGamepadButtonEvent"), *axis = sym(IN "nativeGamepadAxisEvent"), *key = sym(IN "nativeSetGamepadSupportedKeyWithGamepadType"), *mot = sym(IN "nativeSetGamepadSupportedMotionWithGamepadType");
    static void *sync = sym(GL "syncTextboxTextAndCursorPosition2"), *pass = sym(GL "nativePassText"), *ret = sym(GL "nativeReturnPressedFromOnScreenKeyboard"), *kbd = sym(GL "updateKeyboardSize");
    static rx_input was{}; rx_input in{}; syscall(RX_INPUT, &in); const int id = 1; e[0] = 0;
    if (in.pad != was.pad) {
        if (in.pad) { for (auto& k : kKeys) cordial_input_gamepad_supported_key(key, id, k.code, 1, 0, e, sizeof e); for (int a : {0, 1, 11, 14, 17, 18}) cordial_input_gamepad_supported_motion(mot, id, a, -1, 1, 0, e, sizeof e); cordial_input_gamepad_connect(con, id, 0, e, sizeof e); LOGI("controller connected %s", e); }
        else { cordial_input_gamepad_disconnect(dis, id, e, sizeof e); LOGI("controller disconnected"); in.buttons = 0; }
    }
    if (in.pad) {
        pad_events(in, was, [&](int code, int down) { cordial_input_gamepad_button(but, id, code, down, e, sizeof e); }, [&](int a, float x, float y, float z) { cordial_input_gamepad_axis(axis, id, a, x, y, z, e, sizeof e); });
    }
    // A focused text box gets what is typed. Nothing typed is ever logged.
    static unsigned gen; static std::string text; const long long box = cordial_textbox_handle(); if (unsigned g = cordial_textbox_generation(); g != gen) { gen = g; char b[4096] = ""; if (box) cordial_textbox_text(b, sizeof b); text = b; syscall(RX_KEYBOARD, box ? 1 : 0); cordial_input_update_keyboard_size(kbd, 0, 0, g_h, g_w, 0, e, sizeof e); /* the engine takes no text until it hears the keyboard is ready; it covers no part of the picture */ LOGI("text box %s", box ? "focused" : "left"); }
    if (in.typed && box) {
        bool enter = false; for (int i = 0; i < in.typed; ++i) { unsigned char c = in.text[i]; if (c == 8) { while (!text.empty() && (text.back() & 0xC0) == 0x80) text.pop_back(); if (!text.empty()) text.pop_back(); } else if (c == 13 || c == 10) enter = true; else if (c >= 32) text += char(c); }
        cordial_input_sync_textbox(sync, text.c_str(), int(text.size()), e, sizeof e); cordial_input_pass_text(pass, box, text.c_str(), enter, int(text.size()), e, sizeof e); if (enter) cordial_input_return_pressed(ret, box, e, sizeof e);
    }
    // While a box has focus the engine leaves its text to the platform to draw.
    static std::string drawn; static unsigned drawnGen; static bool up = false;
    if (!box) { if (up) { up = false; syscall(RX_TEXT, 0); } }
    else if (!up || drawnGen != gen || drawn != text) {
        TextBox i{}; rx_text t{}; if (cordial_textbox_info(&i)) { if (drawnGen != gen) LOGI("text box: %.0fx%.0f at %.0f,%.0f, letters %.0f, kind %d", i.width, i.height, i.x, i.y, i.font_size, i.text_input_type);
            t.x = i.x; t.y = i.y; t.w = i.width; t.h = i.height; t.size = i.font_size; t.colour = i.text_color; t.secret = i.text_input_type == 5; /* a password; 6 is one the player chose to see */ snprintf(t.text, sizeof t.text, "%s", text.c_str()); syscall(RX_TEXT, &t); }
        up = true; drawnGen = gen; drawn = text;
    }
    if (e[0]) { static int told; if (told++ < 5) LOGI("input: %s", e); } was = in; was.typed = 0;
}
static std::string slurp(const char* p) { std::string s; if (FILE* f = fopen(p, "rb")) { char b[65536]; size_t n; while ((n = fread(b, 1, sizeof b, f))) s.append(b, n); fclose(f); } return s; }
extern "C" void rxj_stop(void) { g_run = false; }
// Tests only: a game session made and ended without the player, to exercise what happens when a game is left. Fields as in Cordial's StartGameFields.
namespace cordial { struct StartGameFields { const char* text[13]; long long place, conversation, referrer; int kind; }; } extern "C" { int cordial_appbridge_start_game(void*, const char*, int, int, const cordial::StartGameFields*, int*, char*, size_t); int cordial_appbridge_leave_game(void*, char*, size_t); }
extern "C" void rxj_test_game(long long place) {
    char e[256] = ""; if (!place) { cordial_appbridge_leave_game(sym(GL "nativeAppBridgeV2LeaveGame"), e, sizeof e); LOGI("test: left the game %s", e); return; }
    cordial::StartGameFields f{}; for (auto& s : f.text) s = ""; f.place = place; int r = -1; cordial_appbridge_start_game(sym(GL "nativeAppBridgeV2StartGameWithParam"), kAssets, g_w, g_h, &f, &r, e, sizeof e); LOGI("test: started a game: %d %s", r, e);
}
// Runs the app until rxj_stop. The calling thread becomes Android's main thread.
extern "C" int rxj_run(int w, int h, const char* version) {
    g_engine = dlopen("libroblox.so", 0); g_w = w; g_h = h; if (!g_engine) return -1;
    setenv("CORDIAL_DEVICE_PROFILE", "roblox-app", 1); setenv("CORDIAL_PLATFORM_NAME", "Android", 1); setenv("CORDIAL_ENGINE_VERSION", version, 1); setenv("CORDIAL_FILES_DIR", "/data/files", 1);
    for (const char* d : {"/data", "/data/files", "/data/cache", "/data/external", "/data/shared_prefs", "/data/files/appData", "/data/files/appData/LocalStorage", "/data/files/appData/OTAPatchBackups", "/data/files/appData/rbx-storage", "/data/files/appData/ClientSettings", "/data/files/appData/logs", "/data/cache/ContentProvider_2", "/data/cache/rbx-storage", "/data/cache/sounds", "/sdcard", "/sdcard/Android", "/sdcard/Android/data", "/sdcard/Android/data/com.rokori.client"}) mkdir(d, 0700);
    // The engine's web client reads its trusted certificates here; on a phone the app puts them there. Without them every https request fails.
    mkdir("/data/files/exe", 0700); { std::string pem = slurp("/data/assets/ssl/cacert.pem"); FILE* f = pem.empty() ? nullptr : fopen("/data/files/exe/cacert.pem", "wb"); bool ok = f && fwrite(pem.data(), 1, pem.size(), f) == pem.size(); if (f && fclose(f)) ok = false; LOGI("certificates: %zu bytes %s", pem.size(), ok ? "in place" : "NOT in place"); }
    g_settings = slurp("/data/client_settings.json"); if (g_settings.empty()) LOGI("no client settings; the engine starts with its own defaults");
    ALooper_prepare(1); app_set_screen(w, h); const char *files = "/data/files", *cache = "/data/cache", *SC = "com/roblox/engine/jni/NativeSettingsInterface";
    strings(ST "nativeSetFilesDirectory", SC, {files}); strings(ST "nativeSetCacheDirectory", SC, {cache}); strings(ST "nativeSetExternalDirectory", SC, {"/data/external"}); strings(ST "nativeSetBaseDataDirectories", SC, {files, cache});
    cordial_set_bootstrap(bootstrap); cordial_set_ui_mode_night(1); cordial_set_touchscreen_present(0); long handle = 0;
    if (void* p = sym("com_google_androidgamesdk_GameActivity_initializeNativeCode")) { e[0] = 0; LOGI("initializeNativeCode ..."); handle = cordial_game_activity_init(p, files, files, files, e, sizeof e); LOGI("initializeNativeCode %s %s", handle ? "ok" : "FAILED", e); if (!handle) return -2; }
    bootstrap(); { const float hz = syscall(RX_DISPLAY) / 1000.0f; step(GL "nativePassCurrentDisplayRefreshRate", cordial_pass_current_refresh_rate, hz); step(GL "nativePassSupportedRefreshRates", cordial_pass_supported_refresh_rates, &hz, size_t(1)); LOGI("screen: %.2f Hz", hz); } // its frame timing is built on these
    cordial_set_display_size(w, h); cordial_set_display_physical_mm(1200, 675); cordial_set_files_dir(files);
    step(ST "nativeSetDeviceInfo", cordial_set_device_info, w, h); step("com_roblox_client_LocalStorageManager_initStorageManagerNativeV3", cordial_init_storage_manager, files, cache);
    strings(ST "nativeSetDefaultAppPolicyFile", SC, {"content/guac/defaultConfigs/GuacDefaultPolicy-GlobalDist.json"}); strings(ST "nativeSetPreferencesFile", SC, {"/data/files/appData/GlobalBasicSettings_13.xml"});
    strings("com_roblox_client_startup_MainGameActivity_nativeSetAssetPath", "com/roblox/client/startup/MainGameActivity", {kAssets}); strings(ST "nativeSetRobloxVersion", SC, {version}); strings(ST "nativeOverrideChannelPlatformName", SC, {"GoogleAndroidApp"}); strings(ST "nativeSetRobloxChannel", SC, {"production"});
    char ua[512]; cordial_build_user_agent(ua, sizeof ua); LOGI("user agent: %s", ua); strings(GL "setWebviewUserAgent", "com/roblox/engine/jni/NativeGLInterface", {ua});
    step("com_roblox_client_JNIAAssetManagerSetup_initNative", cordial_asset_manager_init); step("com_roblox_protocols_localstorageplatforminterface_generated_ILocalStorageHandlerCore_setPlatformImpl", cordial_local_storage_set_platform_impl);
    step("com_roblox_client_startup_MainGameActivity_nativeAppBridgeSetInitParams", cordial_set_init_params, kAssets, w, h); step("com_roblox_engine_jni_NativeInputInterface_nativeUpdateScreenOrientation", cordial_update_screen_orientation, w, h);
    step(GL "readLocalFlags", cordial_read_local_flags); step("com_roblox_client_startup_MainGameActivity_nativeRetryInit", cordial_call_bare);
    for (const char* s : {"nativeOnPreCreated", "nativeOnCreated", "nativeOnPostCreated", "nativeOnPreStarted", "nativeOnStarted", "nativeOnPostStarted", "nativeOnPreResumed", "nativeOnResumed", "nativeOnPostResumed"}) step((std::string("com_roblox_universalapp_activitylifecyclecallbacks_JNIActivityLifecycleCallbacks_") + s).c_str(), cordial_activity_lifecycle, "com.roblox.client.ActivityNativeMain");
    step(GL "nativeGameGlobalInit", cordial_appbridge_call_bare); step(GL "nativeUpdateAdapterInit", cordial_appbridge_call_bare);
    web_start(g_engine); platform_start(g_engine);
    step(GL "nativeAppBridgeV2InitWithParams", cordial_appbridge_init, kAssets, w, h); step(GL "nativeAppBridgeStartLuaAppDM", cordial_appbridge_call_bare);
    step(GL "setTaskSchedulerBackgroundMode", cordial_call_static_bool_string, "com/roblox/engine/jni/NativeGLInterface", 0, "ASMA.start");
    step(GL "nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams", cordial_appbridge_update_surface_app, kAssets, w, h); step(GL "nativeAppBridgeV2UpdateSurfaceGameWithPlatformParams", cordial_appbridge_update_surface_game, kAssets, w, h);
    e[0] = 0; int r = cordial_game_activity_start(handle, w, h, 1, e, sizeof e); LOGI("surface handed over: %d %s", r, e);
    cordial_game_activity_set_input_connection(handle, e, sizeof e); cordial_game_activity_window_focus(handle, 1, e, sizeof e); start_controller(); LOGI("the engine is running"); while (g_run) { ALooper_pollOnce(4, nullptr, nullptr, nullptr); input_tick(); web_tick(); timespec t; clock_gettime(CLOCK_MONOTONIC, &t); platform_tick(t.tv_sec * 1000 + t.tv_nsec / 1000000); } return 0;
}
