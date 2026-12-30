// Starts the engine in the order Android's own activity does. The order follows Cordial's launcher (GPL-3.0), which worked it out.
#include "menu.h"
#include <dirent.h>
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
extern "C" size_t cordial_base_url(char*, size_t); void web_start(void* engine); void web_tick(); void platform_start(void* engine); void platform_tick(long now_ms); bool platform_restore(const char* when); void platform_who(void* engine);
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
// ---- keyboard and mouse ----
// Android's key codes, by Linux' number for the key; 0: none. The table every Android device has for keyboards it does not know better (Generic.kl).
static const unsigned char kAndroidKey[128] = {0, 111, 8, 9, 10, 11, 12, 13, 14, 15, 16, 7, 69, 70, 67, 61, 45, 51, 33, 46, 48, 53, 49, 37, 43, 44, 71, 72, 66, 113, 29, 47, 32, 34, 35, 36, 38, 39, 40, 74, 75, 68, 59, 73, 54, 52, 31, 50, 30, 42, 41, 55, 56, 76, 60, 155, 57, 62, 115, 131, 132, 133, 134, 135, 136, 137, 138, 139, 140, 143, 116, 151, 152, 153, 156, 148, 149, 150, 157, 145, 146, 147, 144, 158,
    0, 0, 73, 141, 142, 0, 0, 0, 0, 0, 0, 0, 160, 114, 154, 0, 58, 0, 122, 19, 92, 21, 22, 123, 20, 93, 124, 112, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 117, 118, 82};
extern "C" { int cordial_input_key_event(void*, int, int, int, int, char*, size_t); int cordial_input_mouse_move(void*, float, float, float, float, char*, size_t); int cordial_input_mouse_button(void*, float, float, int, int, char*, size_t); int cordial_input_mouse_wheel(void*, float, float, float, char*, size_t); int cordial_call_static_bare_bool(void*, const char*, int*, char*, size_t); }
// As Rokori's app does it: a key goes as (down, scan code, key code, repeated); the mouse as its place and how far it moved. While the engine holds the
// mouse in the middle (first person, shift lock) only the movement counts. The engine draws the pointer itself. Typing in a text box is the box's alone, except Esc.
static std::atomic<long> g_touched{0};
static long clock_ms() { timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1000 + t.tv_nsec / 1000000; }
static void keys_and_mouse(bool typing) {
    static void *key = sym(GL "nativePassKeyEvent"), *mv = sym("com_roblox_engine_jni_NativeInputInterface_nativePassMouseMove"), *bt = sym("com_roblox_engine_jni_NativeInputInterface_nativePassMouseButton"), *wh = sym("com_roblox_engine_jni_NativeInputInterface_nativePassMouseWheel"), *lk = sym("com_roblox_engine_jni_NativeInputInterface_nativeGetMainWindowIsMouseLockedCenter");
    static bool held[128], seen, told[2]; static float x, y; char err[256] = "";
    rx_event ev[64]; const long n = syscall(RX_EVENTS, ev, 64); if (n > 0) g_touched = clock_ms(); int locked = 0; if ((seen || n > 0) && lk) cordial_call_static_bare_bool(lk, "com/roblox/engine/jni/NativeInputInterface", &locked, err, sizeof err);
    for (long i = 0; i < n; ++i) { const rx_event& v = ev[i];
        if (v.kind == RXE_KEY) { if (v.a <= 0 || v.a > 127 || !kAndroidKey[v.a] || (v.b ? typing && v.a != 1 : !held[v.a])) continue; held[v.a] = v.b; if (!told[0]) { told[0] = true; LOGI("keyboard in use"); } cordial_input_key_event(key, v.b, v.a, kAndroidKey[v.a], 0, err, sizeof err); continue; }
        if (!seen) { if (!told[1]) { told[1] = true; x = g_w / 2.0f; y = g_h / 2.0f; LOGI("mouse in use"); } seen = true; }
        auto inside = [](float a, float most) { return a < 0 ? 0 : a > most ? most : a; };
        if (v.kind == RXE_MOVE) { if (!locked) { x = inside(x + v.x, g_w - 1.0f); y = inside(y + v.y, g_h - 1.0f); } cordial_input_mouse_move(mv, x, y, v.x, v.y, err, sizeof err); }
        else if (v.kind == RXE_AT) { const float dx = v.x - x, dy = v.y - y; if (!locked) { x = inside(v.x, g_w - 1.0f); y = inside(v.y, g_h - 1.0f); } cordial_input_mouse_move(mv, x, y, dx, dy, err, sizeof err); }
        else if (v.kind == RXE_BUTTON) cordial_input_mouse_button(bt, x, y, v.b, v.a, err, sizeof err);
        else if (v.kind == RXE_WHEEL) cordial_input_mouse_wheel(wh, x, y, v.x, err, sizeof err);
    }
    if (typing) for (int k = 2; k < 128; ++k) if (held[k]) { held[k] = false; cordial_input_key_event(key, 0, k, kAndroidKey[k], 0, err, sizeof err); } // a key that opened the box must not stay down
    if (err[0]) { static int count; if (count++ < 5) LOGI("keyboard or mouse: %s", err); }
}
static void input_tick() {
    #define IN "com_roblox_engine_jni_NativeInputInterface_"
    static void *con = sym(IN "nativeGamepadConnectEventWithGamepadType"), *dis = sym(IN "nativeGamepadDisconnectEvent"), *but = sym(IN "nativeGamepadButtonEvent"), *axis = sym(IN "nativeGamepadAxisEvent"), *key = sym(IN "nativeSetGamepadSupportedKeyWithGamepadType"), *mot = sym(IN "nativeSetGamepadSupportedMotionWithGamepadType");
    static void *sync = sym(GL "syncTextboxTextAndCursorPosition2"), *pass = sym(GL "nativePassText"), *ret = sym(GL "nativeReturnPressedFromOnScreenKeyboard"), *kbd = sym(GL "updateKeyboardSize");
    static rx_input was{}; rx_input in{}; syscall(RX_INPUT, &in); if (in.buttons != was.buttons || in.typed || std::abs(in.lx) + std::abs(in.ly) + std::abs(in.rx) + std::abs(in.ry) > 0.5f) g_touched = clock_ms(); const int id = 1; e[0] = 0;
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
    keys_and_mouse(box != 0);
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
extern "C" void cordial_note_game_loaded(long long);
extern "C" void rxj_test_game(long long place) {
    char e[256] = ""; if (!place) { cordial_appbridge_leave_game(sym(GL "nativeAppBridgeV2LeaveGame"), e, sizeof e); LOGI("test: left the game %s", e); return; }
    cordial::StartGameFields f{}; for (auto& s : f.text) s = ""; f.place = place; int r = -1; cordial_appbridge_start_game(sym(GL "nativeAppBridgeV2StartGameWithParam"), kAssets, g_w, g_h, &f, &r, e, sizeof e); LOGI("test: started a game: %d %s", r, e); cordial_note_game_loaded(place); /* it never really loads */
}
// While a game runs the engine no longer draws the menu, but keeps it loaded, and its scripts go on. After a visit to the shop or the avatar's page they were
// seen to need a whole core for good, in the menu and in every later game, and every frame waited for them: 45 frames a second instead of 60. A phone that
// runs short of memory has the engine unload the menu, by this very call, and it comes back by itself when the game is left. That holds the picture for a
// moment and makes leaving longer, so it is asked for only when it can help: when a worker was that busy in the menu already, and is so again soon after
// joining. (Up to 1.0.4 any busy game was enough, and one that was busy with its own scripts lost its menu after 20 minutes for nothing.)
extern "C" unsigned cordial_games_loaded(void); extern "C" long long cordial_last_place(void);
namespace cordial { bool identity_known(); namespace audio { uint32_t active_capture_streams(); } }
static MenuRule g_menu;
extern "C" void rxj_page(const char* name) { if (name) g_menu.page(name, clock_ms()); else g_menu.join(); } // null: a game is being joined
// The engine's own way to do it: destroyLuaApp, initializeLuaAppWithLoggedInUser, startLuaApp (seen in its log). Whoever is signed in stays so.
static void menu_again(long busy) {
    if (!cordial::identity_known()) return; const long from = clock_ms(); char e[4][256] = {}; g_menu.shop = false; g_menu.home = false;
    cordial_appbridge_call_bare(sym(GL "nativeAppBridgeV2DestroyApp"), e[0], sizeof e[0]); cordial_appbridge_call_bare(sym(GL "nativeAppBridgeStartLuaAppDM"), e[1], sizeof e[1]);
    cordial_appbridge_start_app(sym(GL "nativeAppBridgeV2StartAppWithParams"), kAssets, g_w, g_h, e[2], sizeof e[2]); cordial_appbridge_update_surface_app(sym(GL "nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams"), kAssets, g_w, g_h, e[3], sizeof e[3]);
    LOGI("the menu's scripts still need %ld%% of a core after the avatar pages: the menu was started again in %ld ms %s%s%s%s", busy, clock_ms() - from, e[0], e[1], e[2], e[3]);
}
static void game_tick(long now) {
    static unsigned seen; static long since, next, menu_busy, last; static int in_a_row; static bool done, suspect;
    if (const unsigned n = cordial_games_loaded(); n != seen) { seen = n; if (!cordial_last_place()) { since = 0; done = false; in_a_row = 0; } else if (!since) { since = now; suspect = menu_busy && now - menu_busy < 60000; } }
    if (!since && g_menu.due(now, in_a_row, g_touched, cordial::audio::active_capture_streams() != 0)) { in_a_row = 0; menu_busy = 0; menu_again(last); next = now + 8000; return; } // the six seconds before do not count for the new one
    if (now < next) return; next = now + 2000; const long busy = syscall(RX_BUSY); last = busy; // of the last six seconds
    if (!since) { in_a_row = busy >= 60 ? in_a_row + 1 : 0; if (in_a_row >= 3) menu_busy = now; return; }
    if (done || !suspect || busy < 80 || now - since < 12000 || now - since > 90000) return;
    done = true; char e[256] = ""; cordial_appbridge_call_bare(sym(GL "nativeAppBridgeV2OnLowMemory"), e, sizeof e); LOGI("the menu's scripts need %ld%% of a core: the menu behind the game is unloaded %s", busy, e);
}
// The program is about to close. Rokori writes its settings (graphics quality, volume and so on) when a game begins and when it is left, at no other time;
// being paused or hidden, as on a phone, does not do it (tried, 30 December 2026). So a running game is left first, by the call Rokori's own app makes.
static bool settings_file(timespec& t) {
    DIR* d = opendir("/data/files/appData"); if (!d) return false; bool any = false; while (dirent* e = readdir(d)) { const std::string n = e->d_name; if (n.rfind("GlobalBasicSettings_", 0)) continue; struct stat s; if (stat(("/data/files/appData/" + n).c_str(), &s) || !s.st_size) continue; if (!any || s.st_mtim.tv_sec > t.tv_sec || (s.st_mtim.tv_sec == t.tv_sec && s.st_mtim.tv_nsec > t.tv_nsec)) t = s.st_mtim; any = true; } closedir(d); return any;
}
static void leave_tick(long now) {
    static long since, looked, wrote; static timespec was; if (!syscall(RX_LEAVE, 0)) { since = 0; return; } timespec t{};
    if (!since) { if (!cordial_last_place()) { syscall(RX_LEAVE, 1, 0); return; } since = now; wrote = 0; was = {}; settings_file(was); char e[256] = ""; cordial_appbridge_leave_game(sym(GL "nativeAppBridgeV2LeaveGame"), e, sizeof e); LOGI("leaving the game, so that Rokori saves its settings %s", e); return; }
    if (now - looked < 20) return; looked = now; if (!settings_file(t) || (t.tv_sec == was.tv_sec && t.tv_nsec == was.tv_nsec)) return; if (!wrote) wrote = now; if (now - wrote < 120) return; // time for the last byte
    LOGI("the settings were saved after %ld ms", wrote - since); since = 0; syscall(RX_LEAVE, 1, 1);
}
extern "C" void rxj_test_app(int what) { if (what == 7) return menu_again(0); const char* n[] = {"nativeAppBridgeV2PauseApp", "nativeAppBridgeV2OnLowMemory", "nativeAppBridgeV2OnLowMemoryForRenderView", "nativeAppBridgeV2PauseGame", "nativeOnFragmentStop", "setInactive", "setHidden"}; char e[256] = ""; cordial_appbridge_call_bare(sym(((what > 4 ? "com_roblox_universalapp_applifecyclenativeadapter_JNIAppLifecycleNativeAdapter_" : GL) + std::string(n[what])).c_str()), e, sizeof e); LOGI("test: %s %s", n[what], e); }
// Runs the app until rxj_stop. The calling thread becomes Android's main thread.
extern "C" int rxj_run(int w, int h, const char* version) {
    g_engine = dlopen("libroblox.so", 0); g_w = w; g_h = h; if (!g_engine) return -1;
    setenv("CORDIAL_DEVICE_PROFILE", "roblox-app", 1); setenv("CORDIAL_PLATFORM_NAME", "Android", 1); setenv("CORDIAL_ENGINE_VERSION", version, 1); setenv("CORDIAL_FILES_DIR", "/data/files", 1);
    for (const char* d : {"/data", "/data/files", "/data/cache", "/data/external", "/data/shared_prefs", "/data/files/appData", "/data/files/appData/LocalStorage", "/data/files/appData/OTAPatchBackups", "/data/files/appData/rbx-storage", "/data/files/appData/ClientSettings", "/data/files/appData/logs", "/data/cache/ContentProvider_2", "/data/cache/rbx-storage", "/data/cache/sounds", "/sdcard", "/sdcard/Android", "/sdcard/Android/data", "/sdcard/Android/data/com.rokori.client"}) mkdir(d, 0700);
    // The engine's web client reads its trusted certificates here; on a phone the app puts them there. Without them every https request fails.
    platform_who(g_engine);
    mkdir("/data/files/exe", 0700); { std::string pem = slurp("/data/assets/ssl/cacert.pem"); FILE* f = pem.empty() ? nullptr : fopen("/data/files/exe/cacert.pem", "wb"); bool ok = f && fwrite(pem.data(), 1, pem.size(), f) == pem.size(); if (f && fclose(f)) ok = false; LOGI("certificates: %zu bytes %s", pem.size(), ok ? "in place" : "NOT in place"); }
    g_settings = slurp("/data/client_settings.json"); if (g_settings.empty()) LOGI("no client settings; the engine starts with its own defaults");
    ALooper_prepare(1); app_set_screen(w, h); const char *files = "/data/files", *cache = "/data/cache", *SC = "com/roblox/engine/jni/NativeSettingsInterface";
    // The engine names its own settings file after Rokori's address: without the address it reads "_appStorage.json", not the "appStorage.json" that says who is
    // signed in, and starts as a new installation. It must come before all else, as in Rokori's app: some of the engine's own threads read that file early.
    // The two addresses are https://www.<host> and https://api.<host>.
    { char u[256] = ""; cordial_base_url(u, sizeof u); std::string base = u; while (!base.empty() && base.back() == '/') base.pop_back(); std::string api = base; if (size_t i = api.find("//www."); i != api.npos) api.replace(i + 2, 4, "api."); strings(ST "nativeSetBaseUrl", SC, {base.c_str(), api.c_str()}); }
    strings(ST "nativeSetFilesDirectory", SC, {files}); strings(ST "nativeSetCacheDirectory", SC, {cache}); strings(ST "nativeSetExternalDirectory", SC, {"/data/external"}); strings(ST "nativeSetBaseDataDirectories", SC, {files, cache});
    cordial_set_bootstrap(bootstrap); cordial_set_ui_mode_night(1); cordial_set_touchscreen_present(0); long handle = 0;
    if (void* p = sym("com_google_androidgamesdk_GameActivity_initializeNativeCode")) { e[0] = 0; LOGI("initializeNativeCode ..."); handle = cordial_game_activity_init(p, files, files, files, e, sizeof e); LOGI("initializeNativeCode %s %s", handle ? "ok" : "FAILED", e); if (!handle) return -2; }
    bootstrap(); { const float hz = syscall(RX_DISPLAY) / 1000.0f; step(GL "nativePassCurrentDisplayRefreshRate", cordial_pass_current_refresh_rate, hz); step(GL "nativePassSupportedRefreshRates", cordial_pass_supported_refresh_rates, &hz, size_t(1)); LOGI("screen: %.2f Hz", hz); } // its frame timing is built on these
    cordial_set_display_size(w, h); cordial_set_display_physical_mm(1200, 675); cordial_set_files_dir(files);
    step(ST "nativeSetDeviceInfo", cordial_set_device_info, w, h); step("com_roblox_client_LocalStorageManager_initStorageManagerNativeV3", cordial_init_storage_manager, files, cache);
    strings(ST "nativeSetDefaultAppPolicyFile", SC, {"content/guac/defaultConfigs/GuacDefaultPolicy-GlobalDist.json"}); strings(ST "nativeSetPreferencesFile", SC, {"/data/files/appData/GlobalBasicSettings_13.xml"});
    strings("com_roblox_client_startup_MainGameActivity_nativeSetAssetPath", "com/roblox/client/startup/MainGameActivity", {kAssets}); strings(ST "nativeSetRobloxVersion", SC, {version}); strings(ST "nativeOverrideChannelPlatformName", SC, {"GoogleAndroidApp"});
    strings(ST "nativeSetRobloxChannel", SC, {"production"}); platform_restore("with the address");
    char ua[512]; cordial_build_user_agent(ua, sizeof ua); LOGI("user agent: %s", ua);
    step("com_roblox_client_JNIAAssetManagerSetup_initNative", cordial_asset_manager_init); step("com_roblox_protocols_localstorageplatforminterface_generated_ILocalStorageHandlerCore_setPlatformImpl", cordial_local_storage_set_platform_impl);
    step("com_roblox_client_startup_MainGameActivity_nativeAppBridgeSetInitParams", cordial_set_init_params, kAssets, w, h); step("com_roblox_engine_jni_NativeInputInterface_nativeUpdateScreenOrientation", cordial_update_screen_orientation, w, h);
    step(GL "readLocalFlags", cordial_read_local_flags); step("com_roblox_client_startup_MainGameActivity_nativeRetryInit", cordial_call_bare);
    for (const char* s : {"nativeOnPreCreated", "nativeOnCreated", "nativeOnPostCreated", "nativeOnPreStarted", "nativeOnStarted", "nativeOnPostStarted", "nativeOnPreResumed", "nativeOnResumed", "nativeOnPostResumed"}) step((std::string("com_roblox_universalapp_activitylifecyclecallbacks_JNIActivityLifecycleCallbacks_") + s).c_str(), cordial_activity_lifecycle, "com.roblox.client.ActivityNativeMain");
    step(GL "nativeGameGlobalInit", cordial_appbridge_call_bare); step(GL "nativeUpdateAdapterInit", cordial_appbridge_call_bare);
    // Only now: this writes into the engine's own settings file (appStorage.json, which also says who is signed in). Before nativeGameGlobalInit has read that
    // file, the engine writes a new one with this single entry over it and forgets the user.
    strings(GL "setWebviewUserAgent", "com/roblox/engine/jni/NativeGLInterface", {ua});
    web_start(g_engine); platform_start(g_engine);
    step(GL "nativeAppBridgeV2InitWithParams", cordial_appbridge_init, kAssets, w, h); platform_restore("after the bridge"); step(GL "nativeAppBridgeStartLuaAppDM", cordial_appbridge_call_bare); platform_restore("after the app's data model");
    step(GL "setTaskSchedulerBackgroundMode", cordial_call_static_bool_string, "com/roblox/engine/jni/NativeGLInterface", 0, "ASMA.start");
    step(GL "nativeAppBridgeV2UpdateSurfaceAppWithPlatformParams", cordial_appbridge_update_surface_app, kAssets, w, h); step(GL "nativeAppBridgeV2UpdateSurfaceGameWithPlatformParams", cordial_appbridge_update_surface_game, kAssets, w, h);
    e[0] = 0; int r = cordial_game_activity_start(handle, w, h, 1, e, sizeof e); LOGI("surface handed over: %d %s", r, e);
    cordial_game_activity_set_input_connection(handle, e, sizeof e); cordial_game_activity_window_focus(handle, 1, e, sizeof e); platform_restore("before the controller"); start_controller(); LOGI("the engine is running"); while (g_run) { ALooper_pollOnce(4, nullptr, nullptr, nullptr); input_tick(); web_tick(); timespec t; clock_gettime(CLOCK_MONOTONIC, &t); const long now = t.tv_sec * 1000 + t.tv_nsec / 1000000; platform_tick(now); game_tick(now); leave_tick(now); } return 0;
}
