// Loads an x86-64 Android shared library into this process, on Xbox/Windows or Linux.
// It maps, relocates and protects the file exactly as built. It changes the library's code in one case only:
// where the console does not let us set FS, reads of FS are pointed at GS (see ThreadRegister). In memory only, never on disk.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#define SYSV __attribute__((sysv_abi)) // calling convention of the loaded code

namespace elf {

// Android code finds per-thread data through FS. Windows keeps its own thread block behind GS, with a spare slot at
// gs:0x28 (ArbitraryUserPointer) for the stack guard and the block's own address at gs:0x30, which serves as thread identity.
enum class ThreadRegister { Fs, Gs };

struct Result {
    bool ok = false;
    std::string error;
    size_t relative = 0, symbolic = 0, functions = 0, resolved = 0, initializers = 0;
    size_t guardReads = 0, selfReads = 0; // FS reads redirected to GS
    std::vector<std::string> missing; // imports with no implementation yet
};

// Returns the host address for an imported name, or nullptr if there is none.
using Resolver = std::function<void*(const char* name)>;
// Called with the name when the library calls a missing import. Must not return.
using MissingHandler = void (*)(const char* name);

class Image {
public:
    ~Image();
    Image() = default;
    Image(Image const&) = delete;
    Image& operator=(Image const&) = delete;
    Result load(const uint8_t* file, size_t size, Resolver const& resolve, MissingHandler onMissing, ThreadRegister reg = ThreadRegister::Fs);
    void* find(const char* name) const;
    // Runs constructors. The calling thread must already have a ThreadBlock.
    void run_initializers();
    size_t initializer_count() const { return size_t(initN_); }
    void run_initializer(size_t i);
    uint8_t* base() const { return base_; }
    size_t span() const { return span_; }

private:
    bool build_stubs(std::vector<std::string> const& names, std::string& err);
    uint8_t* base_ = nullptr; size_t span_ = 0;
    uint8_t* stubs_ = nullptr; size_t stubsSize_ = 0;
    uint8_t* hole_ = nullptr; // no-access page: touching a missing data import faults at once
    uint64_t symtab_ = 0, strtab_ = 0, strsz_ = 0, nsyms_ = 0, init_ = 0, initN_ = 0;
};

// Android keeps per-thread data behind FS: slot 0 points to itself, slot 5 (fs:0x28) is the stack guard.
class ThreadBlock {
public:
    explicit ThreadBlock(uint64_t guard, ThreadRegister reg = ThreadRegister::Fs);
    ~ThreadBlock();
    ThreadBlock(ThreadBlock const&) = delete;
    // Runs the FS instructions and reports whether they work. An operating system flag alone is not proof.
    static bool fs_works();
    static bool fs_base_is(uint64_t v); // compares the base without reading through it
    static uint64_t guard(ThreadRegister reg);    // what the running thread's code sees as fs:0x28
    static uint64_t identity(ThreadRegister reg); // ... and as fs:0
private:
    alignas(16) uint64_t slots_[64]{};
    uint64_t previous_ = 0;
    ThreadRegister reg_;
};

} // namespace elf
