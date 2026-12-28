#pragma once
#include <functional>
#include <string>
#include "../loader/elf_loader.h"
// All of these block; call them from a worker thread, except PrepareAndroid, which belongs at the very start of the program.
void PrepareAndroid();
void RunSelfTest(std::wstring const& packageDir, elf::ThreadRegister reg, void (*log)(std::wstring const&));
bool StartAndroid(std::wstring const& packageDir, std::wstring const& localDir, uint64_t memory, elf::ThreadRegister reg, void (*log)(std::wstring const&));
struct RokoriHost {
    std::wstring packageDir, localDir; void* window; int width, height;
    std::function<void(std::function<void()>)> onWindowThread; // runs a job on the window's thread and waits
    void (*handOver)();                                        // our own drawing must let go of the window
    void (*firstFrame)();
};
// Runs Rokori until the app closes. Returns early, false, when something stops it; LocalState\Rokori.apk must be there.
void RunSoundTest(std::wstring const& packageDir, elf::ThreadRegister reg, void (*log)(std::wstring const&)); // a tone and the microphone's level, through the Android side
bool RunRokori(RokoriHost const& h, elf::ThreadRegister reg, void (*log)(std::wstring const&));
