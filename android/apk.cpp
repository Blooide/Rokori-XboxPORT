#include "apk.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <cstring>
namespace apk {
namespace {
struct File { HANDLE h; explicit File(std::wstring const& p) : h(CreateFile2(p.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr)) {} ~File() { if (ok()) CloseHandle(h); } bool ok() const { return h != INVALID_HANDLE_VALUE; }
    uint64_t size() const { FILE_STANDARD_INFO i{}; GetFileInformationByHandleEx(h, FileStandardInfo, &i, sizeof i); return uint64_t(i.EndOfFile.QuadPart); }
    bool at(uint64_t off, void* p, size_t n) const { auto* d = static_cast<char*>(p); while (n) { OVERLAPPED o{}; o.Offset = DWORD(off); o.OffsetHigh = DWORD(off >> 32); DWORD g = 0; if (!ReadFile(h, d, DWORD((std::min)(n, size_t(16) << 20)), &g, &o) || !g) return false; d += g; off += g; n -= g; } return true; } };
struct Item { std::string name; uint32_t crc, packed, size; uint64_t header; uint16_t method; };
uint32_t u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; } uint16_t u16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }

bool list(File const& f, std::vector<Item>& out) {
    uint64_t n = f.size(); if (n < 22) return false; size_t t = size_t((std::min)(n, uint64_t(66000))); std::vector<uint8_t> e(t); if (!f.at(n - t, e.data(), t)) return false;
    size_t i = t - 22; while (u32(&e[i]) != 0x06054b50) if (!i--) return false;
    const uint32_t count = u16(&e[i + 10]), len = u32(&e[i + 12]), off = u32(&e[i + 16]); if (uint64_t(off) + len > n) return false;
    std::vector<uint8_t> d(len); if (!f.at(off, d.data(), len)) return false; size_t p = 0;
    for (uint32_t k = 0; k < count; ++k) {
        if (p + 46 > len || u32(&d[p]) != 0x02014b50) return false; const size_t nl = u16(&d[p + 28]), xl = u16(&d[p + 30]), cl = u16(&d[p + 32]); if (p + 46 + nl + xl + cl > len) return false;
        out.push_back({std::string(reinterpret_cast<char*>(&d[p + 46]), nl), u32(&d[p + 16]), u32(&d[p + 20]), u32(&d[p + 24]), u32(&d[p + 42]), u16(&d[p + 10])}); p += 46 + nl + xl + cl;
    }
    return true;
}
uint32_t crc(const uint8_t* p, size_t n) {
    static uint32_t t[8][256]; static bool made = [] { for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ c >> 1 : c >> 1; t[0][i] = c; } for (int j = 1; j < 8; ++j) for (int i = 0; i < 256; ++i) t[j][i] = t[j - 1][i] >> 8 ^ t[0][t[j - 1][i] & 255]; return true; }(); (void)made;
    uint32_t c = ~0u; for (; n >= 8; p += 8, n -= 8) { uint32_t a = u32(p) ^ c, b = u32(p + 4); c = t[7][a & 255] ^ t[6][a >> 8 & 255] ^ t[5][a >> 16 & 255] ^ t[4][a >> 24] ^ t[3][b & 255] ^ t[2][b >> 8 & 255] ^ t[1][b >> 16 & 255] ^ t[0][b >> 24]; } for (; n; --n) c = c >> 8 ^ t[0][(c ^ *p++) & 255]; return ~c;
}
// Raw DEFLATE (RFC 1951) into a buffer of known size. Every read and write is bounds-checked.
struct Inflate {
    const uint8_t *in, *end; uint8_t* out; size_t cap, at = 0; uint32_t bits = 0; int have = 0; bool bad = false;
    uint32_t need(int n) { while (have < n) { if (in == end) { bad = true; return 0; } bits |= uint32_t(*in++) << have; have += 8; } uint32_t v = bits & ((1u << n) - 1); bits >>= n; have -= n; return v; }
    struct Table { uint16_t count[16]{}, sym[288]{}; void make(const uint8_t* len, int n) { memset(count, 0, sizeof count); for (int i = 0; i < n; ++i) ++count[len[i]]; count[0] = 0; uint16_t o[16]{}; for (int i = 1; i < 15; ++i) o[i + 1] = uint16_t(o[i] + count[i]); for (int i = 0; i < n; ++i) if (len[i]) sym[o[len[i]]++] = uint16_t(i); } };
    int decode(Table const& t) { int code = 0, first = 0, idx = 0; for (int l = 1; l < 16; ++l) { code |= int(need(1)); if (bad) return -1; int c = t.count[l]; if (code - c < first) return t.sym[idx + code - first]; idx += c; first = (first + c) << 1; code <<= 1; } bad = true; return -1; }
    bool run() {
        static const uint16_t lb[] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258}, db[] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
        static const uint8_t lx[] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0}, dx[] = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13}, ord[] = {16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15};
        for (bool last = false; !last;) {
            last = need(1); int type = int(need(2)); if (bad || type == 3) return false; Table L, D; uint8_t len[320]{};
            if (!type) { bits = 0; have = 0; if (end - in < 4) return false; size_t n = u16(in); if (uint16_t(~u16(in + 2)) != n) return false; in += 4; if (size_t(end - in) < n || n > cap - at) return false; memcpy(out + at, in, n); in += n; at += n; continue; }
            if (type == 1) { for (int i = 0; i < 288; ++i) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8; L.make(len, 288); memset(len, 5, 30); D.make(len, 30); }
            else {
                int nl = int(need(5)) + 257, nd = int(need(5)) + 1, nc = int(need(4)) + 4; if (nl > 286 || nd > 30) return false; for (int i = 0; i < nc; ++i) len[ord[i]] = uint8_t(need(3)); Table C; C.make(len, 19); memset(len, 0, sizeof len);
                for (int i = 0; i < nl + nd;) { int s = decode(C); if (bad) return false; if (s < 16) { len[i++] = uint8_t(s); continue; } int prev = 0, rep; if (s == 16) { if (!i) return false; prev = len[i - 1]; rep = 3 + int(need(2)); } else rep = s == 17 ? 3 + int(need(3)) : 11 + int(need(7)); if (i + rep > nl + nd) return false; while (rep--) len[i++] = uint8_t(prev); }
                L.make(len, nl); D.make(len + nl, nd);
            }
            for (;;) {
                int s = decode(L); if (bad) return false; if (s == 256) break; if (s < 256) { if (at == cap) return false; out[at++] = uint8_t(s); continue; }
                s -= 257; if (s > 28) return false; size_t n = lb[s] + need(lx[s]); int ds = decode(D); if (bad || ds > 29) return false; size_t dist = db[ds] + need(dx[ds]); if (bad || dist > at || n > cap - at) return false; for (; n; --n, ++at) out[at] = out[at - dist];
            }
        }
        return at == cap;
    }
};
bool load(File const& f, Item const& it, std::vector<uint8_t>& out, std::string& err) {
    uint8_t h[30]; if (!f.at(it.header, h, 30) || u32(h) != 0x04034b50) { err = "damaged app file"; return false; } const uint64_t at = it.header + 30 + u16(h + 26) + u16(h + 28);
    out.resize(it.size); if (it.method == 0) { if (it.packed != it.size || !f.at(at, out.data(), it.size)) { err = "could not read " + it.name; return false; } }
    else if (it.method == 8) { std::vector<uint8_t> z(it.packed); if (!f.at(at, z.data(), z.size())) { err = "could not read " + it.name; return false; } Inflate i{z.data(), z.data() + z.size(), out.data(), out.size()}; if (!i.run()) { err = "could not unpack " + it.name; return false; } }
    else { err = "unknown packing for " + it.name; return false; }
    if (crc(out.data(), out.size()) != it.crc) { err = it.name + " is damaged"; return false; } return true;
}
std::wstring wide(std::string const& s) { std::wstring w; w.resize(size_t(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0))); MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), int(w.size())); return w; }
void make_dirs(std::wstring const& file, size_t from) { for (size_t i = from; (i = file.find(L'\\', i + 1)) != file.npos;) CreateDirectoryW(file.substr(0, i).c_str(), nullptr); }
bool write(std::wstring const& p, const void* d, size_t n) { HANDLE h = CreateFile2(p.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); if (h == INVALID_HANDLE_VALUE) return false; bool ok = true; auto* b = static_cast<const char*>(d); while (ok && n) { DWORD w = 0; ok = WriteFile(h, b, DWORD((std::min)(n, size_t(16) << 20)), &w, nullptr) && w; b += w; n -= w; } CloseHandle(h); return ok; }
}
bool read(std::wstring const& path, const char* name, std::vector<uint8_t>& out, std::string& err) {
    File f(path); std::vector<Item> v; if (!f.ok()) { err = "no app file, error " + std::to_string(GetLastError()); return false; } if (!list(f, v)) { err = "not a complete app file"; return false; }
    for (auto& i : v) if (i.name == name) return load(f, i, out, err); err = std::string(name) + " is not in the app file"; return false;
}
bool unpack_assets(std::wstring const& path, std::wstring const& dir, void (*log)(std::string const&), std::string& err) {
    File f(path); std::vector<Item> v; if (!f.ok()) { err = "no app file, error " + std::to_string(GetLastError()); return false; } if (!list(f, v)) { err = "not a complete app file"; return false; }
    uint32_t id = 0; for (auto& i : v) id = id * 31 + i.crc; const std::string mark = std::to_string(f.size()) + " " + std::to_string(id); const auto marker = dir + L"\\.complete";
    { File m(marker); char b[64]{}; if (m.ok() && m.size() == mark.size() && m.at(0, b, mark.size()) && mark == b) return true; }
    make_dirs(marker, 3); size_t n = 0; uint64_t total = 0; std::vector<uint8_t> d; auto t = GetTickCount64();
    for (auto& i : v) {
        if (i.name.rfind("assets/", 0) || i.name.back() == '/' || i.name.find("..") != i.name.npos || i.name.find_first_of("\\:") != i.name.npos) continue;
        if (!load(f, i, d, err)) return false; auto out = dir + L"\\" + wide(i.name.substr(7)); std::replace(out.begin(), out.end(), L'/', L'\\'); make_dirs(out, dir.size()); if (!write(out, d.data(), d.size())) { err = "could not write " + i.name + ", error " + std::to_string(GetLastError()); return false; } ++n; total += d.size();
    }
    if (!n) { err = "the app file has no assets"; return false; } write(marker, mark.data(), mark.size()); if (log) log("unpacked " + std::to_string(n) + " files, " + std::to_string(total >> 20) + " MiB, in " + std::to_string(GetTickCount64() - t) + " ms"); return true;
}
std::string sha256(std::wstring const& path) {
    File f(path); if (!f.ok()) return {}; BCRYPT_ALG_HANDLE a; if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) return {}; BCRYPT_HASH_HANDLE h; UCHAR d[32]{}; std::string s;
    if (!BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0)) { std::vector<uint8_t> b(4 << 20); uint64_t n = f.size(); bool ok = true; for (uint64_t o = 0; ok && o < n; o += b.size()) { size_t k = size_t((std::min)(n - o, uint64_t(b.size()))); ok = f.at(o, b.data(), k) && !BCryptHashData(h, b.data(), ULONG(k), 0); } if (ok && !BCryptFinishHash(h, d, 32, 0)) for (UCHAR c : d) { char x[3]; snprintf(x, 3, "%02x", c); s += x; } BCryptDestroyHash(h); } BCryptCloseAlgorithmProvider(a, 0); return s;
}
}
