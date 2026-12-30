// The network connections of this machine, told the way Linux tells them: by "netlink" messages and a few ioctls. Voice chat (WebRTC) asks every two seconds
// which connections and addresses there are, to choose one and to notice when it changes; without an answer it has to work blind. The list is Windows' own,
// less what a phone would not have: tunnels (Windows keeps one for IPv6 that often leads nowhere, and voice chat would wait for it) and hardware addresses.
// Part of kernel.cpp.
#include <iphlpapi.h>
// Voice chat (WebRTC) must not get this list. On Android it ties each of its sockets to one of the listed connections with the help of Android's Java side,
// which is not here; when that fails it sends nothing at all ("Binding socket to network address ... failed" in its code). Without a list it uses any
// connection, and that works. Seen on the console: with the list never a packet (0.9.5, 0.9.6, and 0.9.7 from the second game on), without it voice chat
// worked for a whole game (0.9.7) or connected (0.9.4). So once the engine is loaded the question is always refused.
bool g_hideLinks; bool hide_links() { if (g_hideLinks) once("voice: the engine asked for the list of connections and gets none"); return g_hideLinks; }
// How far a voice connection came, for the report, by the shape of its packets (RFC 7983): questions for a way through (STUN), a relay (TURN), the locked
// connection (DTLS), sound (RTP), also when they travel inside a relay's packets. Only their number is kept, never an address or what is in them.
struct Voice { SRWLOCK lock = SRWLOCK_INIT; i64 first = 0, last = 0, told = 0; int asked = 0, answers = 0, refused = 0, code = 0, relay = 0, relayed = 0, keysOut = 0, keysIn = 0, soundOut = 0, soundIn = 0, sockets = 0; bool through = false; } g_voice; int g_voiceLines;
void voice_say(const char* what, i64 now) { auto& v = g_voice; if (g_voiceLines++ > 60) return; char b[420]; snprintf(b, sizeof b, "voice: %s after %.0f s: ways asked for %d, answered %d; relays granted %d, refused %d%s; through a relay %d; keys sent %d, received %d; sound sent %d, received %d; %d sockets", what, double(now - v.first) / 1e9, v.asked, v.answers, v.relay, v.refused, v.code ? (" (code " + std::to_string(v.code) + ")").c_str() : "", v.relayed, v.keysOut, v.keysIn, v.soundOut, v.soundIn, v.sockets); say(b); }
bool is_stun(const unsigned char* p, u64 n) { return n >= 20 && p[0] < 4 && p[4] == 0x21 && p[5] == 0x12 && p[6] == 0xA4 && p[7] == 0x42; }
void voice_count(const unsigned char* p, u64 n, bool out, int inside) {
    auto& v = g_voice; if (n < 4 || inside > 2) return;
    if (is_stun(p, n)) { const int type = p[0] << 8 | p[1]; if (out && (type == 1 || type == 3)) ++v.asked; else if (!out && type == 0x101) ++v.answers; else if (!out && type == 0x103) ++v.relay;
        if (type == 0x113 || type == 0x16 || type == 0x17) for (u64 i = 20; i + 4 <= n;) { const int a = p[i] << 8 | p[i + 1]; const u64 k = u64(p[i + 2] << 8 | p[i + 3]); if (i + 4 + k > n) break; // a refusal's reason, or a packet inside this one
            if (type == 0x113 && a == 9 && k >= 4) { const int code = (p[i + 6] & 7) * 100 + p[i + 7]; if (code != 401 && code != 438) { ++v.refused; v.code = code; } } else if (type != 0x113 && a == 0x13) { ++v.relayed; voice_count(p + i + 4, k, out, inside + 1); } i += 4 + ((k + 3) & ~3ull); } } // 401 and 438 only ask for the password again
    else if (p[0] >= 64 && p[0] < 80) { ++v.relayed; voice_count(p + 4, (std::min)(n - 4, u64(p[2] << 8 | p[3])), out, inside + 1); }
    else if (p[0] >= 20 && p[0] < 64) ++(out ? v.keysOut : v.keysIn); else if (p[0] >= 128 && p[0] < 192) ++(out ? v.soundOut : v.soundIn);
}
void voice_packet(bool& ours, const unsigned char* p, u64 n, bool out) {
    if (!ours && !is_stun(p, n)) return; auto& v = g_voice; Lock l(v.lock); const i64 now = qpc_ns();
    if (!v.first || now - v.last > rx::voice_patience) { v.first = v.told = now; v.asked = v.answers = v.refused = v.code = v.relay = v.relayed = v.keysOut = v.keysIn = v.soundOut = v.soundIn = v.sockets = 0; v.through = false; } v.last = now; if (!ours) { ours = true; ++v.sockets; } voice_count(p, n, out, 0);
    if (!v.through && v.keysIn && v.soundIn) { v.through = true; v.told = now; voice_say("connected", now); } else if (now - v.told > rx::voice_patience * (v.through ? 3 : 1)) { v.told = now; voice_say(v.through ? "running" : "still not connected", now); }
}
struct Link { int index = 0; unsigned flags = 0, mtu = 1500; unsigned short type = 1; std::string name; struct Address { int family, prefix; unsigned char flags, scope, bytes[16]; }; std::vector<Address> at; };
std::vector<Link> links() {
    static SRWLOCK m = SRWLOCK_INIT; static std::vector<Link> known; static i64 when; Lock l(m); const i64 now = qpc_ns(); if (when && now - when < 500000000) return known; when = now; known.clear(); // one question makes several calls
    static const auto ask = reinterpret_cast<decltype(&GetAdaptersAddresses)>([] { HMODULE d = LoadLibraryExW(L"iphlpapi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32); return d ? GetProcAddress(d, "GetAdaptersAddresses") : nullptr; }()); if (!ask) { once("network: Windows has no list of connections here"); return known; }
    std::vector<char> b(16384); ULONG n = ULONG(b.size()), r; const ULONG how = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER | GAA_FLAG_SKIP_FRIENDLY_NAME; for (int i = 0; (r = ask(AF_UNSPEC, how, nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(b.data()), &n)) == ERROR_BUFFER_OVERFLOW && i < 4; ++i) b.resize(n = n + 4096);
    if (r) { once("network: Windows did not list its connections, error " + std::to_string(r)); return known; } int wired = 0, air = 0, other = 0;
    for (auto* a = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(b.data()); a; a = a->Next) {
        if (a->OperStatus != IfOperStatusUp) continue; if (a->IfType == 131 /* tunnel */ || a->TunnelType != TUNNEL_TYPE_NONE || (a->IfType != IF_TYPE_SOFTWARE_LOOPBACK && a->IfType != IF_TYPE_ETHERNET_CSMACD && a->IfType != IF_TYPE_IEEE80211 && a->IfType != IF_TYPE_PPP)) { once("network: a tunnel or other special connection (type " + std::to_string(a->IfType) + ") is left out"); continue; } Link k; k.index = int(a->IfIndex ? a->IfIndex : a->Ipv6IfIndex); if (a->Mtu && a->Mtu < 65536) k.mtu = a->Mtu; else if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) k.mtu = 65535;
        if (a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) { k.name = "lo"; k.type = 772; k.flags = 0x49; } else { k.name = a->IfType == IF_TYPE_IEEE80211 ? "wlan" + std::to_string(air++) : a->IfType == IF_TYPE_ETHERNET_CSMACD ? "eth" + std::to_string(wired++) : "net" + std::to_string(other++); k.flags = 0x1043; } // up, running; broadcast and multicast
        for (auto* u = a->FirstUnicastAddress; u; u = u->Next) { if (!u->Address.lpSockaddr || (u->DadState != IpDadStatePreferred && u->DadState != IpDadStateDeprecated)) continue; Link::Address x{}; x.prefix = u->OnLinkPrefixLength; const auto* s = u->Address.lpSockaddr;
            if (s->sa_family == AF_INET) { x.family = 2; memcpy(x.bytes, &reinterpret_cast<const sockaddr_in*>(s)->sin_addr, 4); x.scope = x.bytes[0] == 127 ? 254 : x.bytes[0] == 169 && x.bytes[1] == 254 ? 253 : 0; } else if (s->sa_family == AF_INET6) { x.family = 10; memcpy(x.bytes, &reinterpret_cast<const sockaddr_in6*>(s)->sin6_addr, 16); x.scope = a->IfType == IF_TYPE_SOFTWARE_LOOPBACK ? 254 : x.bytes[0] == 0xFE && (x.bytes[1] & 0xC0) == 0x80 ? 253 : 0; } else continue;
            x.flags = u->DadState == IpDadStateDeprecated ? 0x20 : u->SuffixOrigin == IpSuffixOriginRandom && x.family == 10 ? 0x01 : 0x80; k.at.push_back(x); }
        known.push_back(std::move(k));
    }
    std::string text = "network: ";  for (auto& k : known) { int four = 0, six = 0; for (auto& x : k.at) ++(x.family == 2 ? four : six); text += (&k == &known[0] ? "" : ", ") + k.name + " (IPv4 " + std::to_string(four) + ", IPv6 " + std::to_string(six) + ")"; } once(known.empty() ? "network: no connection is up" : text); return known;
}
// Answers for a netlink socket: whole messages, each kept apart, as a reader with a small buffer gets as many as fit.
void say_links(Obj& o, const void* p, u64 n) {
    struct Head { uint32_t len; uint16_t type, flags; uint32_t seq, pid; } h; if (n < sizeof h) return; memcpy(&h, p, sizeof h); const int family = n > sizeof h ? static_cast<const unsigned char*>(p)[sizeof h] : 0; std::vector<std::string> out;
    auto begin = [&](uint16_t type) { std::string s(sizeof(Head), 0); Head x{0, type, 2, h.seq, 0}; memcpy(s.data(), &x, sizeof x); return s; }; auto attribute = [](std::string& s, uint16_t type, const void* d, size_t k) { const uint16_t a[2] = {uint16_t(k + 4), type}; s.append(reinterpret_cast<const char*>(a), 4); s.append(static_cast<const char*>(d), k); s.resize((s.size() + 3) & ~size_t(3)); }; auto end = [&](std::string& s) { const uint32_t k = uint32_t(s.size()); memcpy(s.data(), &k, 4); out.push_back(std::move(s)); };
    if (h.type == 18) for (auto& k : links()) { auto s = begin(16); struct { unsigned char family, pad; unsigned short type; int index; unsigned flags, change; } i{0, 0, k.type, k.index, k.flags, ~0u}; s.append(reinterpret_cast<const char*>(&i), sizeof i); attribute(s, 3, k.name.c_str(), k.name.size() + 1); attribute(s, 4, &k.mtu, 4); end(s); }
    else if (h.type == 22) for (auto& k : links()) for (auto& x : k.at) { if (family && family != x.family) continue; auto s = begin(20); struct { unsigned char family, prefix, flags, scope; int index; } i{(unsigned char)x.family, (unsigned char)x.prefix, x.flags, x.scope, k.index}; s.append(reinterpret_cast<const char*>(&i), sizeof i); attribute(s, 1, x.bytes, x.family == 2 ? 4 : 16); if (x.family == 2) attribute(s, 3, k.name.c_str(), k.name.size() + 1); end(s); }
    else { auto s = begin(2); const int no = -95; s.append(reinterpret_cast<const char*>(&no), 4); s.append(reinterpret_cast<const char*>(&h), sizeof h); end(s); Lock l(g_ev); o.told.insert(o.told.end(), out.begin(), out.end()); ++o.gen; notify(o.own); return; }
    { auto s = begin(3); s.append(4, 0); end(s); } Lock l(g_ev); o.told.insert(o.told.end(), out.begin(), out.end()); ++o.gen; notify(o.own);
}
i64 hear_links(Obj& o, char* p, u64 n) { Lock l(g_ev); u64 at = 0; while (!o.told.empty() && at + o.told.front().size() <= n) { memcpy(p + at, o.told.front().data(), o.told.front().size()); at += o.told.front().size(); o.told.erase(o.told.begin()); } return at ? i64(at) : o.told.empty() ? -EAGAIN_ : -EINVAL_; }
// The questions about one connection, by name or number. struct ifreq: 16 characters of name, then the answer.
i64 link_ioctl(i64 what, char* r) {
    if (what != 0x8910 && what != 0x8913 && what != 0x8915 && what != 0x891B && what != 0x8921 && what != 0x8933) return -ENOTTY_; int index = 0; if (what == 0x8910) memcpy(&index, r + 16, 4); const std::string name(r, strnlen(r, 16));
    for (auto& k : links()) { if (what == 0x8910 ? k.index != index : k.name != name) continue;
        if (what == 0x8910) { memset(r, 0, 16); memcpy(r, k.name.data(), (std::min)(k.name.size(), size_t(15))); return 0; } if (what == 0x8933) { memcpy(r + 16, &k.index, 4); return 0; } if (what == 0x8913) { const short f = short(k.flags); memcpy(r + 16, &f, 2); return 0; } if (what == 0x8921) { memcpy(r + 16, &k.mtu, 4); return 0; }
        for (auto& x : k.at) if (x.family == 2) { sockaddr_in a{}; a.sin_family = 2; if (what == 0x8915) memcpy(&a.sin_addr, x.bytes, 4); else a.sin_addr.s_addr = htonl(x.prefix ? ~0u << (32 - x.prefix) : 0); memcpy(r + 16, &a, 16); return 0; } return -99; }
    return -19;
}
