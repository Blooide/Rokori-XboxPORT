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
// SHA-256 of the whole file, as lower-case hex.
std::string sha256(std::wstring const& path);
}
