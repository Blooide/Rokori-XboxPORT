// OpenGL ES and EGL for Android code, through ANGLE on Direct3D 11.
#pragma once
#include <functional>
#include <string>
namespace rxgl {
struct Config {
    void* angle = nullptr;                    // HMODULE of ANGLE's libGLESv2.dll
    void* window = nullptr;                   // the CoreWindow, or null to draw to an off-screen surface
    int width = 1920, height = 1080;
    bool plain_buffers = false;               // tests only: every buffer the way ANGLE does it, to compare
    int head_start = -1;                      // tests only: 0 never, 1 always; -1: when a game misses its frames
    bool own_thread = true;                   // drawing on a thread of its own: see gl_stream.h. Off only in tests, to compare
    int blocks = -1;                          // tests only: whether small uploads are gathered in blocks; -1: if the graphics driver can
    int ahead = -1;                           // tests only: 0 the engine never works a frame ahead of the drawing thread, 1 always; -1: when frames come late
    int direct12 = -1;                        // straight on Direct3D 12 (direct12.h): 0 never, 1 always, -1 unless it failed before
    bool trial = false;                       // this start tries a new Rokori, so if it fails that says nothing about Direct3D 12
    int refreshes = 1;                        // of the screen, for each frame Rokori shows: 2 on a 120 Hz screen
    std::function<void(std::function<void()>)> on_window_thread; // runs a job on the window's thread and waits; may be empty
    void (*log)(std::string const&) = nullptr;
    void (*frame)(unsigned long long count) = nullptr;           // after each presented frame, on the drawing thread
};
bool start(Config const& c, std::string& err);
bool stuck();                                 // the graphics failed, and no picture has come for 20 seconds: only a new start helps
bool direct12_settled();                      // whether Direct3D 12 has worked here, or has been given up
void* resolve(const char* name);              // gl* and egl*, callable from Android code
// Draws a picture over every frame, from the top left corner. Colours are multiplied by opacity. Slot 0 lies under slot 1; null hides one.
void show(int slot, const unsigned char* rgba, int w, int h, int x, int y); // 0 typed text, 1 a card, 2 the frame counter; later ones on top
void counter(bool on); bool counter(); // frames a second, in the corner
int width(); int height();
bool screenshot(int& w, int& h, std::string& rgba); // the frame just drawn; only from Config::frame
}
