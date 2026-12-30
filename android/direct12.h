// Direct3D 11 for ANGLE, straight on Direct3D 12.
//
// The Xbox has no Direct3D 11 driver. Windows puts a layer of its own there (d3d11on12): each drawing call goes ANGLE -> Direct3D 11 -> that layer -> a second
// thread -> Direct3D 12, and the drawing thread often stands still until the second one has caught up. On the console that was some 35 us for each object
// drawn, about ten times what ANGLE itself needs. This is a small Direct3D 11 with just what ANGLE uses. It writes Direct3D 12 commands at once, on the
// calling thread, never waits for the graphics chip while drawing, and never has the engine wait for memory the chip still reads: such memory is replaced.
#pragma once
#include <functional>
#include <string>
struct ID3D11Device; struct ID3D11Texture2D;
namespace rx12 {
struct Setup { void* window = nullptr; /* the CoreWindow; null: nothing is shown, for tests */ int width = 1920, height = 1080; std::function<void(std::function<void()>)> on_window_thread; void (*log)(std::string const&) = nullptr; };
bool start(Setup const& s, std::string& err);   // makes the device and the swap chain
void stop(); // gives everything back; only before anything was drawn
ID3D11Device* device();                         // for ANGLE
ID3D11Texture2D* surface();                     // what the engine's window surface is drawn into
bool present(int refreshes);                    // shows it; false once the device is lost
bool lost();
struct Figures { double chip_ms = 0; /* the graphics chip's work for a frame */ unsigned frames = 0, draws = 0, submits = 0, pipelines = 0, waits = 0, barriers = 0, made = 0 /* pieces of memory asked of Windows; must stay near 0 */, lists = 0 /* buffers that shaders read as lists, new or renewed */; double pipeline_ms = 0, wait_ms = 0, inside_ms = 0; /* measuring builds: all time spent in here */ unsigned long long memory = 0; };
Figures figures();                              // since the last call
}
