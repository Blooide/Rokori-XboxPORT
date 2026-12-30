// The Windows side of the Android C library: answers the Linux system calls that android/guest sends out.
// Calls that are not written return "not supported" and are logged once by number. None pretends to succeed.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include "../loader/elf_loader.h"
#include "guest/rx.h"

namespace rx {
// Windows code probes and checks the stack against the limits in the thread block. Engine scripts run on stacks the engine
// allocates itself, so the limits are widened, but only while a call into Windows comes from such a stack.
struct ForeignStack {
    uint64_t limit, base; bool on;
    __forceinline ForeignStack() {
        uint64_t sp; __asm__ volatile("movq %%gs:0x10, %0; movq %%gs:0x08, %1; movq %%rsp, %2" : "=r"(limit), "=r"(base), "=r"(sp));
        on = sp < limit || sp >= base; if (on) set(0, 0x7FFFFFFF0000ull);
    }
    __forceinline ~ForeignStack() { if (on) set(limit, base); }
    static __forceinline void set(uint64_t l, uint64_t b) { __asm__ volatile("movq %0, %%gs:0x10; movq %1, %%gs:0x08" : : "r"(l), "r"(b) : "memory"); }
};
struct Config {
    std::wstring root;                       // Android's "/" lives in this folder
    uint64_t memoryLimit = 0;                // bytes the app may use
    void (*log)(std::string const&) = nullptr;
    elf::ThreadRegister reg = elf::ThreadRegister::Gs;
    bool namesAreLocal = false;              // tests only: every host name leads to this machine (tests/relay.py)
};
// Loads the Android C library from memory and starts it on the calling thread, which must be an Android thread (see run).
bool start(Config const& c, const uint8_t* libc, size_t size, std::string& err);
void* resolve(const char* name);             // an Android C library function, or nullptr
void publish(elf::Image const* image, const char* name); // makes an image visible to dl_iterate_phdr and dlopen
void* counted(const char* name, void* p);     // measuring builds: p behind a counter; otherwise p itself
std::string where(uint64_t address);         // "libroblox.so+0x1234"
// Claims thread slots early, while low ones are free, and reports crashes in Android code through the log.
void prepare(void (*log)(std::string const&));
void set_input(const rx_input& in);             // replaces the controller state; typed text is added to what is waiting
std::wstring host_file(const char* path);     // where a file of Android code's is on this machine
extern float refresh_rate;                   // of the screen in use, in Hz; set by the program before Android starts
extern std::string secrets[RXS_COUNT];       // the saved sign-in and Rokori's own storage, put here by the program before Android starts
extern bool (*secret_save)(int which, const std::string&); // stores one encrypted; called on a Windows thread of its own
extern void (*on_keyboard)(bool wanted);     // the engine wants the on-screen keyboard shown or hidden
extern volatile long long progress;          // shown in crash reports, e.g. the constructor being run
extern void (*note)(int row, const char* text); // writes one fixed line of the report without locks or memory; may be null
long long busiest_worker();                      // watch.h; see RX_BUSY in guest/rx.h
extern std::atomic<int> leaving;                 // 1: asked for; 2: done, settings written; 3: done, nothing was written
int leave_game(int ms);                       // leaves the running game as the player would, so that Rokori writes its settings, and waits. 1: no answer in time; else see above
extern std::atomic<unsigned long> engine_thread, drawing_thread; extern std::atomic<unsigned> frame_blocks; extern std::atomic<unsigned long long> frames_begun; // set by gl.cpp: who draws for the engine, who for us, and one more after each part of the report
extern long long voice_patience;              // ns until an unanswered voice connection counts as failed (links.h); tests make it short
struct Waits { long long was; Waits(); ~Waits(); }; // while it lives, this Android thread counts as waiting for the drawing thread
void watch();                                 // starts looking where the engine's time goes, once
void dump_threads();                          // logs where every Android thread is
void on_missing(const char* name);           // logs, then ends the thread with code 42
// Runs fn on a new thread with a committed stack and Android's thread register. Returns its exit code.
unsigned long run(std::function<void()> fn, size_t stack = 4 << 20);
} // namespace rx
