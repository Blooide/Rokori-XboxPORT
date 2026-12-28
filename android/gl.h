// OpenGL ES and EGL for Android code, through ANGLE on Direct3D 11.
#pragma once
#include <functional>
#include <string>
namespace rxgl {
struct Config {
    void* angle = nullptr;                    // HMODULE of ANGLE's libGLESv2.dll
    void* window = nullptr;                   // the CoreWindow, or null to draw to an off-screen surface
    int width = 1920, height = 1080;
    std::function<void(std::function<void()>)> on_window_thread; // runs a job on the window's thread and waits; may be empty
    void (*log)(std::string const&) = nullptr;
    void (*frame)(unsigned long long count) = nullptr;           // after each presented frame, on the drawing thread
};
bool start(Config const& c, std::string& err);
void* resolve(const char* name);              // gl* and egl*, callable from Android code
// Draws a picture over every frame, from the top left corner. Colours are multiplied by opacity. Slot 0 lies under slot 1; null hides one.
void show(int slot, const unsigned char* rgba, int w, int h, int x, int y);
int width(); int height();
bool screenshot(int& w, int& h, std::string& rgba); // the frame just drawn; only from Config::frame
}
