// The updater without the app's window: tests/update.py is the server and says what must come out. Usage: update_test DIR CERTIFICATE STEPS
// Steps: o open  n is there news  u update  s use  p proved  w change over  x set the note for the next start  t take it  ? print
#include <winsock2.h>
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <string>
#include "../android/apk.h"
#include "../shell/versions.h"
static u_short g_port;
static bool http(const char* verb, std::string& head, HANDLE to, uint64_t& got) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, 0); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(g_port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof a)) { closesocket(s); return false; }
    const std::string q = std::string(verb) + " /Rokori.apk HTTP/1.0\r\n\r\n"; send(s, q.data(), int(q.size()), 0); static char b[1 << 20]; std::string d; size_t e = d.npos; int k; got = 0;
    while (e == d.npos && (k = recv(s, b, sizeof b, 0)) > 0) { d.append(b, size_t(k)); e = d.find("\r\n\r\n"); } if (e == d.npos) { closesocket(s); return false; } head = d.substr(0, e + 2); d.erase(0, e + 4); DWORD w;
    if (to) { WriteFile(to, d.data(), DWORD(d.size()), &w, nullptr); got = d.size(); while ((k = recv(s, b, sizeof b, 0)) > 0) { WriteFile(to, b, DWORD(k), &w, nullptr); got += k; } } closesocket(s); return head.find(" 200 ") != head.npos;
}
static std::string field(std::string const& h, const char* n) { size_t i = h.find(n); if (i == h.npos) return {}; i += strlen(n); return h.substr(i, h.find("\r\n", i) - i); }
int main(int, char** v) { g_port = u_short(atoi(v[4]));
    WSADATA d; WSAStartup(0x202, &d); const std::string dir = v[1]; versions::Setup s; s.dir = std::wstring(dir.begin(), dir.end()); s.certificate = v[2]; s.package = "com.rokori.client"; s.log = [](std::wstring const& t) { printf("%ls\n", t.c_str()); };
    s.look = [](std::string& m, uint64_t& n) { std::string h; uint64_t g; if (!http("HEAD", h, nullptr, g)) return false; m = field(h, "ETag: "); n = strtoull(field(h, "Content-Length: ").c_str(), nullptr, 10); return true; };
    s.fetch = [](std::wstring const& to, std::string& m) { const auto part = to + L".part"; HANDLE f = CreateFile2(part.c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr); std::string h; uint64_t g = 0; const bool ok = http("GET", h, f, g) && g == strtoull(field(h, "Content-Length: ").c_str(), nullptr, 10); CloseHandle(f); m = field(h, "ETag: "); if (!ok) printf("download failed\n"); return ok && MoveFileExW(part.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING); };
    for (const char* c = v[3]; *c; ++c) switch (*c) {
        case 'o': versions::open(s); break; case 'n': { std::string m; uint64_t n = 0; const bool b = versions::news(m, n); printf("news %d\n", b); break; }
        case 'u': { const auto t = GetTickCount64(); const bool b = versions::update(); printf("update %d\n", b); fprintf(stderr, "update took %llu ms\n", GetTickCount64() - t); break; } case 's': { versions::Copy q; const auto t = GetTickCount64(); const bool b = versions::use(q); printf("use %d %s trial %d\n", b, q.version.c_str(), q.trial); fprintf(stderr, "use took %llu ms\n", GetTickCount64() - t); break; }
        case 'p': versions::proved(); break; case 'w': printf("swap %d\n", versions::swap()); break; case 'x': versions::set_next(true); break; case 't': printf("next %d\n", versions::take_next()); break;
        case '?': printf("have %d now [%s] other [%s]\n", versions::have(), versions::name().c_str(), versions::other().c_str()); break;
        case 'a': { std::string e; const bool b = apk::unpack_assets(s.dir + L"\\a.apk", s.dir + L"\\assets", [](std::string const& t) { printf("%s\n", t.substr(0, t.find(", in ")).c_str()); }, e); printf("assets %d %s\n", b, e.c_str()); break; } }
    fflush(stdout); return 0;
}
