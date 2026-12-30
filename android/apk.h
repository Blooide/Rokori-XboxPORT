// Reads Rokori's Android app file: the engine and the assets it needs.
#pragma once
#include <cstdint>
#include <string>
#include <vector>
namespace apk {
// Reads one file from the APK into memory.
bool read(std::wstring const& path, const char* name, std::vector<uint8_t>& out, std::string& err);
// Unpacks everything under "assets/" into folder. Skips the work when a marker says this same APK is already there.
bool unpack_assets(std::wstring const& path, std::wstring const& folder, void (*log)(std::string const&), std::string& err);
// Checks who made the file, as Android does (signature schemes 2, 3 and 3.1): every signer must hold the certificate with this SHA-256, and every byte of
// the file must be what was signed. Takes about a second for Rokori's app.
bool verify(std::wstring const& path, const char* certificate, std::string& err);
struct About { std::string package, name; uint32_t code = 0; bool engine = false; }; // "com.rokori.client", "2.742.1059", Android's own version number, whether it holds an engine for this processor
bool about(std::wstring const& path, About& out, std::string& err);
// MD5 of the whole file, as lower-case hex. Only to compare a file with the server's fingerprint; it proves nothing about who made it.
std::string md5(std::wstring const& path);
}
