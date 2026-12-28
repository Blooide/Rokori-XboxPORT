/* The few JSON steps both sides need: reading a string member of a flat object, and quoting a string. */
#pragma once
#include <cstdio>
#include <string>
static inline bool json_string(const std::string& j, const std::string& key, std::string& out) {
    out.clear(); const std::string k = "\"" + key + "\""; size_t i = 0;
    for (;; i += k.size()) { i = j.find(k, i); if (i == std::string::npos) return false; size_t c = j.find_first_not_of(" \t\r\n", i + k.size()); if (c != std::string::npos && j[c] == ':') { i = j.find_first_not_of(" \t\r\n", c + 1); break; } }
    if (i == std::string::npos || j[i] != '"') return false;
    for (++i; i < j.size() && j[i] != '"'; ++i) {
        if (j[i] != '\\') { out += j[i]; continue; } if (++i >= j.size()) return false;
        switch (j[i]) { case 'n': out += '\n'; break; case 't': out += '\t'; break; case 'r': out += '\r'; break; case 'b': case 'f': break;
            case 'u': { unsigned v = 0; if (i + 4 >= j.size() || sscanf(j.c_str() + i + 1, "%4x", &v) != 1) return false; i += 4; if (v < 0x80) out += char(v); else if (v < 0x800) { out += char(0xC0 | v >> 6); out += char(0x80 | (v & 63)); } else { out += char(0xE0 | v >> 12); out += char(0x80 | (v >> 6 & 63)); out += char(0x80 | (v & 63)); } break; }
            default: out += j[i]; }
    }
    return i < j.size();
}
static inline std::string json_quote(const std::string& s) { std::string o = "\""; for (unsigned char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += char(c); } else if (c < 32) { char b[8]; snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += char(c); } return o + "\""; }
