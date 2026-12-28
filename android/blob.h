// Compiled shaders, kept on disk. Turning one of Rokori's shaders into something the graphics processor can run takes many milliseconds and happens the
// first time it is drawn with, in the middle of play. ANGLE hands each result to us and asks for it before doing the work again.
#pragma once
#include <string>
namespace rx {
void blob_open(const std::wstring& file, void (*log)(std::string const&)); // once; a damaged file is cut off where the damage begins
void blob_set(const void* key, long long keySize, const void* value, long long valueSize);
long long blob_get(const void* key, long long keySize, void* value, long long valueSize);
void blob_counts(int& found, int& missed, int& added);
}
