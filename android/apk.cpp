#include "apk.h"
#include <windows.h>
#include <bcrypt.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
namespace apk {
namespace {
struct File { HANDLE h; explicit File(std::wstring const& p) : h(CreateFile2(p.c_str(), GENERIC_READ, FILE_SHARE_READ, OPEN_EXISTING, nullptr)) {} ~File() { if (ok()) CloseHandle(h); } bool ok() const { return h != INVALID_HANDLE_VALUE; }
    uint64_t size() const { FILE_STANDARD_INFO i{}; GetFileInformationByHandleEx(h, FileStandardInfo, &i, sizeof i); return uint64_t(i.EndOfFile.QuadPart); }
    bool at(uint64_t off, void* p, size_t n) const { auto* d = static_cast<char*>(p); while (n) { OVERLAPPED o{}; o.Offset = DWORD(off); o.OffsetHigh = DWORD(off >> 32); DWORD g = 0; if (!ReadFile(h, d, DWORD((std::min)(n, size_t(16) << 20)), &g, &o) || !g) return false; d += g; off += g; n -= g; } return true; } };
struct Item { std::string name; uint32_t crc, packed, size; uint64_t header; uint16_t method; };
uint32_t u32(const uint8_t* p) { uint32_t v; memcpy(&v, p, 4); return v; } uint16_t u16(const uint8_t* p) { uint16_t v; memcpy(&v, p, 2); return v; }

// The end record of the archive: where it is, and its bytes up to the end of the file.
bool tail(File const& f, uint64_t& at, std::vector<uint8_t>& end) {
    const uint64_t n = f.size(); if (n < 22) return false; const size_t t = size_t((std::min)(n, uint64_t(66000))); std::vector<uint8_t> e(t); if (!f.at(n - t, e.data(), t)) return false;
    size_t i = t - 22; while (u32(&e[i]) != 0x06054b50) if (!i--) return false; at = n - t + i; end.assign(e.begin() + ptrdiff_t(i), e.end()); return true;
}
bool list(File const& f, std::vector<Item>& out) {
    uint64_t n = 0; std::vector<uint8_t> e; if (!tail(f, n, e)) return false; const uint32_t count = u16(&e[10]), len = u32(&e[12]), off = u32(&e[16]); if (uint64_t(off) + len > n) return false;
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
// The marker says what is there: first the whole, then each file. So an update writes only what changed and takes away what is gone. While files change, their
// lines are not in it, so a start that was cut short is made good by the next.
bool unpack_assets(std::wstring const& path, std::wstring const& dir, void (*log)(std::string const&), std::string& err) {
    File f(path); std::vector<Item> v; if (!f.ok()) { err = "no app file, error " + std::to_string(GetLastError()); return false; } if (!list(f, v)) { err = "not a complete app file"; return false; }
    uint32_t id = 0; for (auto& i : v) id = id * 31 + i.crc; const std::string mark = std::to_string(f.size()) + " " + std::to_string(id); const auto marker = dir + L"\\.complete"; std::map<std::string, uint32_t> have, want;
    { File m(marker); if (m.ok() && m.size() < 4 << 20) { std::string t(size_t(m.size()), 0); if (m.at(0, t.data(), t.size())) { size_t p = t.find('\n'); if (t.substr(0, p) == mark) return true; while (p != t.npos && p + 1 < t.size()) { const size_t e = t.find('\n', p + 1); if (e == t.npos) break; const size_t s = t.find(' ', p + 1); if (s < e) have[t.substr(s + 1, e - s - 1)] = uint32_t(strtoul(t.c_str() + p + 1, nullptr, 10)); p = e; } } } }
    auto place = [&](std::string const& name) { auto o = dir + L"\\" + wide(name); std::replace(o.begin(), o.end(), L'/', L'\\'); return o; };
    auto note = [&](std::string const& first) { std::string t = first + "\n"; for (auto& x : have) t += std::to_string(x.second) + " " + x.first + "\n"; const auto part = marker + L".part"; return write(part, t.data(), t.size()) && MoveFileExW(part.c_str(), marker.c_str(), MOVEFILE_REPLACE_EXISTING); };
    std::vector<const Item*> todo; for (auto& i : v) if (!i.name.rfind("assets/", 0) && i.name.back() != '/' && i.name.find("..") == i.name.npos && i.name.find_first_of("\\:\n") == i.name.npos) { const auto n = i.name.substr(7); want[n] = i.crc; auto h = have.find(n); if (h == have.end() || h->second != i.crc) todo.push_back(&i); }
    if (want.empty()) { err = "the app file has no assets"; return false; } make_dirs(marker, 3); std::vector<std::string> gone; for (auto& x : have) if (!want.count(x.first)) gone.push_back(x.first); for (auto* i : todo) have.erase(i->name.substr(7)); for (auto& g : gone) have.erase(g);
    if (!note("changing")) { err = "could not write the list of files, error " + std::to_string(GetLastError()); return false; } for (auto& g : gone) DeleteFileW(place(g).c_str()); uint64_t total = 0; std::vector<uint8_t> d; auto t = GetTickCount64();
    for (auto* i : todo) { if (!load(f, *i, d, err)) return false; const auto out = place(i->name.substr(7)); make_dirs(out, dir.size()); if (!write(out, d.data(), d.size())) { err = "could not write " + i->name + ", error " + std::to_string(GetLastError()); return false; } total += d.size(); }
    have = want; if (!note(mark)) { err = "could not write the list of files, error " + std::to_string(GetLastError()); return false; }
    if (log) log("unpacked " + std::to_string(todo.size()) + " of " + std::to_string(want.size()) + " files, " + std::to_string(total >> 20) + " MiB, " + std::to_string(gone.size()) + " taken away, in " + std::to_string(GetTickCount64() - t) + " ms"); return true;
}

// ---- who made the file ----
namespace {
struct Alg { BCRYPT_ALG_HANDLE h = nullptr; explicit Alg(const wchar_t* id) { if (BCryptOpenAlgorithmProvider(&h, id, nullptr, 0)) h = nullptr; } ~Alg() { if (h) BCryptCloseAlgorithmProvider(h, 0); } Alg(Alg const&) = delete; };
struct Hash { BCRYPT_HASH_HANDLE h = nullptr; bool good; explicit Hash(Alg const& a) { good = a.h && !BCryptCreateHash(a.h, &h, nullptr, 0, nullptr, 0, 0); } ~Hash() { if (h) BCryptDestroyHash(h); } Hash(Hash const&) = delete;
    Hash& add(const void* p, size_t n) { good = good && !BCryptHashData(h, static_cast<UCHAR*>(const_cast<void*>(p)), ULONG(n), 0); return *this; } bool end(uint8_t* out, size_t n) { good = good && !BCryptFinishHash(h, out, ULONG(n), 0); return good; } };
std::string hex(const uint8_t* p, size_t n) { std::string s; for (size_t i = 0; i < n; ++i) { char x[3]; snprintf(x, 3, "%02x", p[i]); s += x; } return s; }
struct Span { const uint8_t* p = nullptr; size_t n = 0; bool skip(size_t k) { if (k > n) return false; p += k; n -= k; return true; } bool num(uint32_t& v) { if (n < 4) return false; v = u32(p); return skip(4); }
    bool part(Span& o) { uint32_t k; if (!num(k) || k > n) return false; o = {p, k}; return skip(k); } // a piece with its length in front
    bool der(int tag, Span& o) { if (n < 2 || (tag >= 0 && p[0] != tag)) return false; size_t k = p[1], h = 2; if (k & 0x80) { const size_t b = k & 0x7F; if (!b || b > 4 || n < 2 + b) return false; k = 0; for (size_t i = 0; i < b; ++i) k = k << 8 | p[2 + i]; h += b; } if (k > n - h) return false; o = {p + h, k}; return skip(h + k); } };
bool public_key(Span cert, std::vector<uint8_t>& blob) { // an RSA key out of an X.509 certificate, as Windows wants it
    Span c, t, x; if (!cert.der(0x30, c) || !c.der(0x30, t)) return false; if (t.n && t.p[0] == 0xA0 && !t.der(0xA0, x)) return false; if (!t.der(0x02, x)) return false; for (int i = 0; i < 4; ++i) if (!t.der(0x30, x)) return false; // number, algorithm, issuer, dates, subject
    Span key, bits, rsa, n, e; if (!t.der(0x30, key) || !key.der(0x30, x) || !key.der(0x03, bits) || !bits.skip(1) || !bits.der(0x30, rsa) || !rsa.der(0x02, n) || !rsa.der(0x02, e)) return false; while (n.n && !*n.p) n.skip(1); while (e.n && !*e.p) e.skip(1); if (n.n < 256 || n.n > 1024 || !e.n || e.n > 8) return false;
    BCRYPT_RSAKEY_BLOB h{}; h.Magic = BCRYPT_RSAPUBLIC_MAGIC; h.BitLength = ULONG(n.n * 8); h.cbPublicExp = ULONG(e.n); h.cbModulus = ULONG(n.n); blob.assign(reinterpret_cast<uint8_t*>(&h), reinterpret_cast<uint8_t*>(&h + 1)); blob.insert(blob.end(), e.p, e.p + e.n); blob.insert(blob.end(), n.p, n.p + n.n); return true;
}
// The digest of everything but the signature itself: of each mebibyte, then of those digests. The pieces are shared out among a few threads.
struct Pieces { std::wstring path; Alg* alg; size_t len; std::vector<std::pair<uint64_t, uint32_t>> at; std::vector<uint8_t> out; std::vector<uint8_t> const* end; std::atomic<size_t> next{0}; std::atomic<bool> bad{false}; };
DWORD WINAPI digest_pieces(void* v) {
    auto& w = *static_cast<Pieces*>(v); File f(w.path); std::vector<uint8_t> b(1 << 20);
    for (size_t i; !w.bad && (i = w.next++) < w.at.size();) { const uint32_t n = w.at[i].second; const bool own = w.at[i].first == ~0ull; if (!own && (!f.ok() || !f.at(w.at[i].first, b.data(), n))) { w.bad = true; break; } uint8_t h[5] = {0xA5}; memcpy(h + 1, &n, 4); Hash x(*w.alg); if (!x.add(h, 5).add(own ? w.end->data() : b.data(), n).end(&w.out[i * w.len], w.len)) w.bad = true; } return 0;
}
bool digest(std::wstring const& path, bool big, uint64_t start, uint64_t dir, uint64_t end, std::vector<uint8_t> const& last, std::vector<uint8_t>& out) {
    Alg a(big ? BCRYPT_SHA512_ALGORITHM : BCRYPT_SHA256_ALGORITHM); Pieces w; w.path = path; w.alg = &a; w.len = big ? 64 : 32; w.end = &last;
    for (auto r : {std::pair<uint64_t, uint64_t>{0, start}, {dir, end}}) for (uint64_t o = r.first; o < r.second; o += 1 << 20) w.at.push_back({o, uint32_t((std::min)(r.second - o, uint64_t(1 << 20)))}); w.at.push_back({~0ull, uint32_t(last.size())}); w.out.resize(w.at.size() * w.len); // the end record is always shorter than a piece
    HANDLE t[3]; int k = 0; for (int i = 0; i < 3; ++i) if (HANDLE h = CreateThread(nullptr, 0, digest_pieces, &w, 0, nullptr)) t[k++] = h; digest_pieces(&w); for (int i = 0; i < k; ++i) { WaitForSingleObject(t[i], INFINITE); CloseHandle(t[i]); } if (w.bad) return false;
    uint8_t h[5] = {0x5A}; const uint32_t n = uint32_t(w.at.size()); memcpy(h + 1, &n, 4); out.resize(w.len); return Hash(a).add(h, 5).add(w.out.data(), w.out.size()).end(out.data(), w.len);
}
bool signed_well(BCRYPT_KEY_HANDLE key, uint32_t id, Span data, Span sig) {
    const bool big = !(id & 1), pss = id <= 0x0102; const wchar_t* name = big ? BCRYPT_SHA512_ALGORITHM : BCRYPT_SHA256_ALGORITHM; Alg a(name); uint8_t d[64]; const ULONG n = big ? 64 : 32; if (!Hash(a).add(data.p, data.n).end(d, n)) return false;
    BCRYPT_PSS_PADDING_INFO s{name, n}; BCRYPT_PKCS1_PADDING_INFO p{name}; return !BCryptVerifySignature(key, pss ? static_cast<void*>(&s) : &p, d, n, const_cast<UCHAR*>(sig.p), ULONG(sig.n), pss ? BCRYPT_PAD_PSS : BCRYPT_PAD_PKCS1);
}
}
bool verify(std::wstring const& path, const char* pin, std::string& err) {
    File f(path); if (!f.ok()) { err = "no app file, error " + std::to_string(GetLastError()); return false; } uint64_t end = 0; std::vector<uint8_t> last; if (!tail(f, end, last)) { err = "not a complete app file"; return false; }
    const uint64_t dir = u32(&last[16]); uint8_t foot[24]; err = "the app file is not signed"; if (dir < 32 || dir > end || !f.at(dir - 24, foot, 24) || memcmp(foot + 8, "APK Sig Block 42", 16)) return false; uint64_t size; memcpy(&size, foot, 8); if (size < 24 || size > 16 << 20 || size + 8 > dir) return false;
    const uint64_t start = dir - size - 8; std::vector<uint8_t> block(size_t(size - 24)); if (!f.at(start + 8, block.data(), block.size())) return false; const uint32_t s32 = uint32_t(start); memcpy(&last[16], &s32, 4); // what was signed did not hold the signature yet
    err = "the app file's signature is damaged"; std::vector<uint8_t> sum[2]; int schemes = 0;
    for (Span b{block.data(), block.size()}; b.n;) {
        uint64_t n; if (b.n < 12) return false; memcpy(&n, b.p, 8); b.skip(8); if (n < 4 || n > b.n) return false; Span v{b.p, size_t(n)}; b.skip(size_t(n)); uint32_t id; v.num(id); if (id != 0x7109871A && id != 0xF05368C0 && id != 0x1B93AD61) continue; Span all; if (!v.part(all) || !all.n) return false;
        while (all.n) {
            Span signer, data, sigs, digests, certs, cert; if (!all.part(signer) || !signer.part(data)) return false; if (id != 0x7109871A && !signer.skip(8)) return false; if (!signer.part(sigs)) return false; Span in = data; if (!in.part(digests) || !in.part(certs) || !certs.part(cert)) return false;
            uint8_t d[32]; if (!Hash(Alg(BCRYPT_SHA256_ALGORITHM)).add(cert.p, cert.n).end(d, 32)) { err = "Windows' hashing does not work"; return false; } if (hex(d, 32) != pin) { err = "the app file is signed by an unknown key " + hex(d, 32); return false; }
            std::vector<uint8_t> blob; if (!public_key(cert, blob)) return false; Alg rsa(BCRYPT_RSA_ALGORITHM); BCRYPT_KEY_HANDLE key = nullptr; if (!rsa.h || BCryptImportKeyPair(rsa.h, nullptr, BCRYPT_RSAPUBLIC_BLOB, &key, blob.data(), ULONG(blob.size()), 0)) { err = "Windows does not take the key"; return false; }
            struct Free { BCRYPT_KEY_HANDLE k; ~Free() { BCryptDestroyKey(k); } } freed{key}; int good = 0;
            while (sigs.n) {
                Span one, sig; uint32_t alg; if (!sigs.part(one) || !one.num(alg) || !one.part(sig)) return false; if (alg < 0x0101 || alg > 0x0104) continue; if (!signed_well(key, alg, data, sig)) { err = "the app file's signature is wrong"; return false; }
                const bool big = !(alg & 1); auto& s = sum[big]; if (s.empty() && !digest(path, big, start, dir, end, last, s)) { s.clear(); err = "the app file could not be read, error " + std::to_string(GetLastError()); return false; }
                bool same = false; for (Span ds = digests; ds.n;) { Span x, value; uint32_t of; if (!ds.part(x) || !x.num(of) || !x.part(value)) return false; if (of == alg) same = value.n == s.size() && !memcmp(value.p, s.data(), s.size()); } if (!same) { err = "the app file is not what was signed"; return false; } ++good;
            }
            if (!good) { err = "the app file has no signature this app can check"; return false; }
        }
        ++schemes;
    }
    if (!schemes) { err = "the app file is not signed"; return false; } err.clear(); return true;
}
bool about(std::wstring const& path, About& o, std::string& err) {
    std::vector<uint8_t> d; { File f(path); std::vector<Item> v; if (!f.ok() || !list(f, v)) { err = "not a complete app file"; return false; } const Item* m = nullptr; for (auto& i : v) { if (i.name == "lib/x86_64/libroblox.so") o.engine = true; if (i.name == "AndroidManifest.xml") m = &i; } if (!m || m->size > 16 << 20) { err = "the app file has no description"; return false; } if (!load(f, *m, d, err)) return false; }
    err = "the app file's description cannot be read"; if (d.size() < 8 || u16(&d[0]) != 3) return false; std::vector<std::string> text; std::vector<uint32_t> ids;
    for (size_t at = 8; at + 8 <= d.size();) { // pieces: the texts, the attributes' numbers, then the elements; only the first element counts
        const uint32_t type = u16(&d[at]), head = u16(&d[at + 2]), size = u32(&d[at + 4]); if (size < 8 || head > size || size > d.size() - at) return false; const uint8_t* c = &d[at]; at += size;
        if (type == 1) { if (head < 28) return false; const uint32_t n = u32(c + 8), from = u32(c + 20); const bool utf8 = u32(c + 16) & 256; if (from > size || n > (size - head) / 4) return false;
            for (uint32_t i = 0; i < n; ++i) { const uint8_t *p = c + from, *e = c + size; const uint32_t off = u32(c + head + i * 4); std::string s; if (off < size_t(e - p)) { p += off; if (utf8) { if (p < e) p += *p & 0x80 ? 2 : 1; if (p < e) { size_t k = *p++; if (k & 0x80 && p < e) k = (k & 0x7F) << 8 | *p++; if (p <= e && k <= size_t(e - p)) s.assign(reinterpret_cast<const char*>(p), k); } } else if (e - p >= 2) { size_t k = u16(p); p += 2; if (k < 0x8000 && k * 2 <= size_t(e - p)) for (size_t j = 0; j < k; ++j) { const uint16_t ch = u16(p + j * 2); s += ch < 128 ? char(ch) : '?'; } } } text.push_back(s); } }
        else if (type == 0x180) for (uint32_t i = head; i + 4 <= size; i += 4) ids.push_back(u32(c + i));
        else if (type == 0x102) { if (size < 36) return false; const uint32_t from = 16 + u16(c + 24), each = u16(c + 26), n = u16(c + 28); if (each < 20 || uint64_t(from) + uint64_t(each) * n > size) return false; auto str = [&](uint32_t i) { return i < text.size() ? text[i] : std::string(); };
            for (uint32_t i = 0; i < n; ++i) { const uint8_t* a = c + from + each * i; const uint32_t name = u32(a + 4), value = u32(a + 16), id = name < ids.size() ? ids[name] : 0; if (id == 0x0101021B) o.code = value; else if (id == 0x0101021C) o.name = str(value); else if (str(name) == "package") o.package = str(value); } if (o.package.empty() || !o.code) return false; err.clear(); return true; }
    }
    return false;
}
std::string md5(std::wstring const& path) {
    File f(path); if (!f.ok()) return {}; Alg a(BCRYPT_MD5_ALGORITHM); Hash h(a); std::vector<uint8_t> b(4 << 20); const uint64_t n = f.size(); for (uint64_t o = 0; o < n; o += b.size()) { const size_t k = size_t((std::min)(n - o, uint64_t(b.size()))); if (!f.at(o, b.data(), k)) return {}; h.add(b.data(), k); } uint8_t d[16]; return h.end(d, 16) ? hex(d, 16) : std::string();
}
}
