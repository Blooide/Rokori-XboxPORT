#include "elf_loader.h"
#include <cstdlib>
#include <deque>
#include <cstring>
#include <unordered_map>
#ifdef _WIN32
#include <windows.h>
#include <memoryapi.h>
#else
#include <sys/auxv.h>
#include <sys/mman.h>
#endif

namespace elf {
namespace {
constexpr uint64_t kPage = 4096;
constexpr uint64_t down(uint64_t v) { return v & ~(kPage - 1); }
constexpr uint64_t up(uint64_t v) { return (v + kPage - 1) & ~(kPage - 1); }

struct Phdr { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct Sym { uint32_t name; uint8_t info, other; uint16_t shndx; uint64_t value, size; };
struct Rela { uint64_t offset, info; int64_t addend; };
enum { PF_X_ = 1, PF_W_ = 2 };

#ifdef _WIN32
uint8_t* os_alloc(size_t n) { return static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, n, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE)); }
uint8_t* os_hole() { return static_cast<uint8_t*>(VirtualAllocFromApp(nullptr, kPage, MEM_RESERVE, PAGE_NOACCESS)); }
void os_free(uint8_t* p, size_t) { if (p) VirtualFree(p, 0, MEM_RELEASE); }
bool os_protect(uint8_t* p, size_t n, uint32_t f) {
    ULONG old;
    if (!VirtualProtectFromApp(p, n, f & PF_X_ ? PAGE_EXECUTE_READ : f & PF_W_ ? PAGE_READWRITE : PAGE_READONLY, &old)) return false;
    if (f & PF_X_) FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}
#else
uint8_t* os_alloc(size_t n) { void* p = mmap(nullptr, n, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p); }
uint8_t* os_hole() { void* p = mmap(nullptr, kPage, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0); return p == MAP_FAILED ? nullptr : static_cast<uint8_t*>(p); }
void os_free(uint8_t* p, size_t n) { if (p) munmap(p, n); }
bool os_protect(uint8_t* p, size_t n, uint32_t f) { return !mprotect(p, n, PROT_READ | (f & PF_X_ ? PROT_EXEC : 0) | (f & PF_W_ ? PROT_WRITE : 0)); }
#endif

std::deque<std::string> g_names; // read by stubs; grows with each image, entries never move
MissingHandler g_onMissing = nullptr;
SYSV void missing_entry(uint32_t i) { g_onMissing(i < g_names.size() ? g_names[i].c_str() : "?"); std::abort(); }

// Android's packed relocation format: "APS2" then signed LEB128 values in groups.
bool unpack_aps2(const uint8_t* p, size_t n, std::vector<Rela>& out) {
    const uint8_t* end = p + n;
    if (n < 4 || memcmp(p, "APS2", 4)) return false;
    p += 4; bool good = true;
    auto next = [&]() -> int64_t {
        uint64_t v = 0; unsigned shift = 0; uint8_t b;
        do {
            if (p == end || shift > 63) { good = false; return 0; }
            b = *p++; v |= uint64_t(b & 0x7F) << shift; shift += 7;
        } while (b & 0x80);
        if (shift < 64 && (b & 0x40)) v |= ~uint64_t(0) << shift;
        return int64_t(v);
    };
    uint64_t total = uint64_t(next()), off = uint64_t(next()); int64_t addend = 0;
    if (!good || total > 50'000'000) return false;
    out.reserve(out.size() + size_t(total));
    while (total && good) {
        uint64_t count = uint64_t(next()), flags = uint64_t(next());
        if (!count || count > total) return false;
        const bool byInfo = flags & 1, byOff = flags & 2, byAdd = flags & 4, hasAdd = flags & 8;
        uint64_t delta = byOff ? uint64_t(next()) : 0, info = byInfo ? uint64_t(next()) : 0;
        if (hasAdd && byAdd) addend += next();
        if (!hasAdd) addend = 0;
        for (uint64_t i = 0; i < count && good; ++i) {
            off += byOff ? delta : uint64_t(next());
            uint64_t in = byInfo ? info : uint64_t(next());
            if (hasAdd && !byAdd) addend += next();
            out.push_back({off, in, addend});
        }
        total -= count;
    }
    return good;
}
// Points FS reads at GS: "op reg, fs:[0x28]" and "op reg, fs:[0]", op being mov, cmp, xor, sub or add.
// Same length and same meaning. Any other fixed FS address is refused rather than guessed at.
bool redirect_fs(uint8_t* p, size_t n, Result& r) {
    for (uint8_t *at = p, *end = p + n; end - at >= 9;) {
        at = static_cast<uint8_t*>(memchr(at, 0x64, size_t(end - at) - 8)); if (!at) break;
        const uint8_t op = at[2]; uint32_t disp; memcpy(&disp, at + 5, 4);
        if ((at[1] & 0xFB) != 0x48 || (at[3] & 0xC7) != 4 || at[4] != 0x25 || !(op == 0x8B || op == 0x3B || op == 0x33 || op == 0x2B || op == 0x03)) { ++at; continue; }
        if (disp == 0x28) ++r.guardReads;
        else if (disp == 0) { at[5] = 0x30; ++r.selfReads; }
        else { r.error = "unexpected FS address " + std::to_string(disp); return false; }
        at[0] = 0x65; at += 9;
    }
    return true;
}
} // namespace

Image::~Image() { os_free(base_, span_); os_free(stubs_, stubsSize_); os_free(hole_, kPage); }

bool Image::build_stubs(std::vector<std::string> const& names, std::string& err) {
    if (names.empty()) return true;
    stubsSize_ = up(names.size() * 32); stubs_ = os_alloc(stubsSize_);
    if (!stubs_) { err = "no memory for stubs"; return false; }
    memset(stubs_, 0xCC, stubsSize_);
    const auto target = reinterpret_cast<uint64_t>(&missing_entry);
    const auto first = uint32_t(g_names.size());
    g_names.insert(g_names.end(), names.begin(), names.end());
    for (uint32_t i = 0; i < names.size(); ++i) { // mov edi,id ; mov rax,target ; jmp rax
        uint8_t* s = stubs_ + 32 * i; const uint32_t id = first + i;
        s[0] = 0xBF; memcpy(s + 1, &id, 4); s[5] = 0x48; s[6] = 0xB8; memcpy(s + 7, &target, 8); s[15] = 0xFF; s[16] = 0xE0;
    }
    if (!os_protect(stubs_, stubsSize_, PF_X_)) { err = "could not make stubs executable"; return false; }
    return true;
}

Result Image::load(const uint8_t* f, size_t size, Resolver const& resolve, MissingHandler onMissing, ThreadRegister reg) {
    Result r;
    auto fail = [&](std::string e) { r.error = std::move(e); return r; };
    auto rd = [&](uint64_t o, auto& v) { if (o > size || sizeof v > size - o) return false; memcpy(&v, f + o, sizeof v); return true; };
    if (base_) return fail("image already loaded");
    uint16_t type = 0, machine = 0, phn = 0, phsz = 0; uint64_t phoff = 0;
    if (size < 64 || memcmp(f, "\x7f" "ELF\2\1", 6)) return fail("not a 64-bit ELF file");
    rd(16, type); rd(18, machine); rd(32, phoff); rd(54, phsz); rd(56, phn);
    if (type != 3 || machine != 62) return fail("not an x86-64 shared library");
    if (phsz != sizeof(Phdr)) return fail("unexpected header size");
    std::vector<Phdr> ph(phn);
    for (unsigned i = 0; i < phn; ++i) if (!rd(phoff + i * sizeof(Phdr), ph[i])) return fail("truncated headers");

    uint64_t hi = 0;
    for (auto& p : ph) if (p.type == 1) {
        if (p.filesz > p.memsz || p.offset > size || p.filesz > size - p.offset || p.memsz > (1ull << 32) || p.vaddr > (1ull << 32)) return fail("bad segment");
        if ((p.flags & PF_X_) && (p.flags & PF_W_)) return fail("segment is writable and executable, which Xbox forbids");
        if (p.vaddr + p.memsz > hi) hi = p.vaddr + p.memsz;
    }
    if (!hi) return fail("nothing to load");
    span_ = up(hi); base_ = os_alloc(span_);
    if (!base_) return fail("could not reserve memory");
    for (auto& p : ph) if (p.type == 1) memcpy(base_ + p.vaddr, f + p.offset, p.filesz);
    if (reg == ThreadRegister::Gs) for (auto& p : ph) if (p.type == 1 && (p.flags & PF_X_) && !redirect_fs(base_ + p.vaddr, size_t(p.filesz), r)) return r;
    auto inside = [&](uint64_t v, uint64_t n) { return v <= span_ && n <= span_ - v; };

    uint64_t rela = 0, relasz = 0, jmp = 0, jmpsz = 0, packed = 0, packedsz = 0, gnuhash = 0, hash = 0, relrsz = 0;
    for (auto& p : ph) if (p.type == 2) for (uint64_t o = 0; o + 16 <= p.memsz && inside(p.vaddr + o, 16); o += 16) {
        int64_t tag; uint64_t v; memcpy(&tag, base_ + p.vaddr + o, 8); memcpy(&v, base_ + p.vaddr + o + 8, 8);
        if (!tag) break;
        switch (tag) {
            case 4: hash = v; break;          case 5: strtab_ = v; break;     case 6: symtab_ = v; break;
            case 7: rela = v; break;          case 8: relasz = v; break;      case 10: strsz_ = v; break;
            case 23: jmp = v; break;          case 2: jmpsz = v; break;       case 25: init_ = v; break;
            case 27: initN_ = v / 8; break;   case 0x6ffffef5: gnuhash = v; break;
            case 0x60000011: packed = v; break; case 0x60000012: packedsz = v; break;
            case 35: case 0x6fffe001: relrsz = v; break;
            case 22: return fail("text relocations are not supported");
        }
    }
    if (!strsz_ || !inside(strtab_, strsz_) || base_[strtab_ + strsz_ - 1]) return fail("bad string table");
    if (relrsz) return fail("RELR relocations are not supported yet");
    for (auto& p : ph) if (p.type == 7) return fail("ELF TLS segment is not supported yet");
    auto u32 = [&](uint64_t v) { uint32_t x = 0; if (inside(v, 4)) memcpy(&x, base_ + v, 4); return x; };
    if (hash) nsyms_ = u32(hash + 4);
    else if (gnuhash) { // the symbol count is implied by the last chain
        uint32_t nb = u32(gnuhash), first = u32(gnuhash + 4), bloom = u32(gnuhash + 8), last = 0;
        uint64_t buckets = gnuhash + 16 + 8ull * bloom, chain = buckets + 4ull * nb;
        if (!inside(buckets, 4ull * nb)) return fail("bad hash table");
        for (uint32_t i = 0; i < nb; ++i) if (uint32_t b = u32(buckets + 4ull * i); b > last) last = b;
        nsyms_ = first;
        if (last >= first && last) { while (inside(chain + 4ull * (last - first), 4) && !(u32(chain + 4ull * (last - first)) & 1)) ++last; nsyms_ = uint64_t(last) + 1; }
    }

    std::vector<Rela> rel;
    auto plain = [&](uint64_t v, uint64_t n) {
        if (n % sizeof(Rela) || !inside(v, n)) return false;
        size_t at = rel.size(); rel.resize(at + size_t(n / sizeof(Rela))); if (n) memcpy(rel.data() + at, base_ + v, size_t(n)); return true;
    };
    if (packedsz && (!inside(packed, packedsz) || !unpack_aps2(base_ + packed, size_t(packedsz), rel))) return fail("bad packed relocations");
    if (!plain(rela, relasz) || !plain(jmp, jmpsz)) return fail("bad relocation table");
    for (auto& x : rel) if (uint64_t s = x.info >> 32; s >= nsyms_) nsyms_ = s + 1;
    if (!inside(symtab_, nsyms_ * sizeof(Sym))) return fail("bad symbol table");
    auto sym = [&](uint64_t i) { Sym s; memcpy(&s, base_ + symtab_ + i * sizeof(Sym), sizeof s); return s; };

    hole_ = os_hole(); if (!hole_) return fail("no guard page");
    std::unordered_map<uint64_t, uint64_t> addr; std::vector<std::pair<uint64_t, uint32_t>> stubFor; std::vector<std::string> stubNames;
    for (auto& x : rel) {
        uint64_t i = x.info >> 32; if (!i || addr.count(i)) continue;
        Sym s = sym(i); if (s.name >= strsz_) return fail("bad symbol name");
        const char* name = reinterpret_cast<const char*>(base_ + strtab_ + s.name);
        if (s.shndx) { if (!inside(s.value, 1)) return fail("bad symbol value"); addr[i] = reinterpret_cast<uint64_t>(base_ + s.value); continue; }
        ++r.functions;
        if (void* p = resolve(name)) { ++r.resolved; addr[i] = reinterpret_cast<uint64_t>(p); }
        else if ((s.info >> 4) == 2) addr[i] = 0; // weak: absent is allowed, and the library checks
        else {
            r.missing.push_back(name);
            if ((s.info & 15) == 1) addr[i] = reinterpret_cast<uint64_t>(hole_);
            else { addr[i] = 1; stubFor.push_back({i, uint32_t(stubNames.size())}); stubNames.push_back(name); }
        }
    }
    g_onMissing = onMissing;
    if (!build_stubs(stubNames, r.error)) return r;
    for (auto& [i, n] : stubFor) addr[i] = reinterpret_cast<uint64_t>(stubs_ + 32ull * n);

    const auto b = reinterpret_cast<uint64_t>(base_);
    for (auto& x : rel) {
        if (!inside(x.offset, 8)) return fail("relocation outside the image");
        uint64_t v; const uint32_t t = uint32_t(x.info);
        if (t == 8) { v = b + uint64_t(x.addend); ++r.relative; }
        else if (t == 1 || t == 6 || t == 7) { v = addr[x.info >> 32] + (t == 1 ? uint64_t(x.addend) : 0); ++r.symbolic; }
        else if (t == 0) continue;
        else return fail("unsupported relocation type " + std::to_string(t));
        memcpy(base_ + x.offset, &v, 8);
    }
    if (init_ && !inside(init_, initN_ * 8)) return fail("bad initializer table");
    r.initializers = size_t(initN_);
    for (auto& p : ph) if (p.type == 1 && !os_protect(base_ + down(p.vaddr), size_t(up(p.vaddr + p.memsz) - down(p.vaddr)), p.flags)) return fail("could not protect a segment");
    for (auto& p : ph) if (p.type == 0x6474e552) { // read-only after relocation
        uint64_t s = down(p.vaddr), e = down(p.vaddr + p.memsz);
        if (e > s && (!inside(s, e - s) || !os_protect(base_ + s, size_t(e - s), 0))) return fail("could not seal relocated data");
    }
    r.ok = true; return r;
}

void* Image::find(const char* want) const {
    for (uint64_t i = 1; i < nsyms_; ++i) {
        Sym s; memcpy(&s, base_ + symtab_ + i * sizeof(Sym), sizeof s);
        if (s.shndx && s.name < strsz_ && !strcmp(reinterpret_cast<const char*>(base_ + strtab_ + s.name), want)) return base_ + s.value;
    }
    return nullptr;
}

void Image::run_initializers() {
    for (size_t i = 0; i < initN_; ++i) run_initializer(i);
}
void Image::run_initializer(size_t i) {
    static char* none[] = {nullptr};
    uint64_t fn; memcpy(&fn, base_ + init_ + 8 * i, 8);
    if (fn && fn != ~0ull) reinterpret_cast<void(SYSV*)(int, char**, char**)>(fn)(0, none, none);
}

// Host code compiled for Linux uses FS itself, so on Linux it must not run while a ThreadBlock on FS is alive.
#define RAW __attribute__((noinline, no_stack_protector))
RAW static uint64_t rd_fs() { uint64_t v; __asm__ volatile("rdfsbase %0" : "=r"(v)); return v; }
RAW static void wr_fs(uint64_t v) { __asm__ volatile("wrfsbase %0" : : "r"(v) : "memory"); }
RAW bool ThreadBlock::fs_base_is(uint64_t v) { return rd_fs() == v; }
RAW uint64_t ThreadBlock::guard(ThreadRegister r) {
    uint64_t v; if (r == ThreadRegister::Fs) __asm__ volatile("movq %%fs:0x28, %0" : "=r"(v)); else __asm__ volatile("movq %%gs:0x28, %0" : "=r"(v)); return v;
}
RAW uint64_t ThreadBlock::identity(ThreadRegister r) {
    uint64_t v; if (r == ThreadRegister::Fs) __asm__ volatile("movq %%fs:0, %0" : "=r"(v)); else __asm__ volatile("movq %%gs:0x30, %0" : "=r"(v)); return v;
}
#ifdef _WIN32
RAW static void set_gs_guard(uint64_t v) { __asm__ volatile("movq %0, %%gs:0x28" : : "r"(v) : "memory"); }
bool ThreadBlock::fs_works() {
    static uint64_t (*volatile read)() = rd_fs; static void (*volatile write)(uint64_t) = wr_fs; // volatile: keep both calls inside __try
    __try { uint64_t v = read(); write(v); return read() == v; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
#else
RAW static uint64_t rd_gs() { uint64_t v; __asm__ volatile("rdgsbase %0" : "=r"(v)); return v; }
RAW static void wr_gs(uint64_t v) { __asm__ volatile("wrgsbase %0" : : "r"(v) : "memory"); }
bool ThreadBlock::fs_works() { return getauxval(AT_HWCAP2) & 2; }
#endif
RAW ThreadBlock::ThreadBlock(uint64_t g, ThreadRegister reg) : reg_(reg) {
    slots_[0] = slots_[6] = reinterpret_cast<uint64_t>(slots_); slots_[5] = g;
    if (reg == ThreadRegister::Fs) { previous_ = rd_fs(); wr_fs(slots_[0]); return; }
#ifdef _WIN32
    previous_ = guard(reg); set_gs_guard(g); // only the spare slot: the rest of the block belongs to Windows
#else
    previous_ = rd_gs(); wr_gs(slots_[0]); // Linux leaves GS free, so tests imitate the Windows layout with it
#endif
}
RAW ThreadBlock::~ThreadBlock() {
    if (reg_ == ThreadRegister::Fs) { wr_fs(previous_); return; }
#ifdef _WIN32
    set_gs_guard(previous_);
#else
    wr_gs(previous_);
#endif
}

} // namespace elf
