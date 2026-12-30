// A small library for tests/etc2bc.py: the converter, and its reading half alone.
#include "../android/etc2bc.h"
extern "C" void convert(int k, const uint8_t* a, uint8_t* b, size_t n) { etc2bc::convert(etc2bc::Kind(k), a, b, n); }
extern "C" void read_all(int k, const uint8_t* a, uint8_t* o, size_t n) { for (size_t i = 0; i < n; ++i, o += 64) { etc2bc::Pixels p; if (k == 2) { etc2bc::read_colour(a + 8, false, p); etc2bc::read_alpha(a, p); a += 16; } else { etc2bc::read_colour(a, k == 1, p); a += 8; } memcpy(o, p, 64); } }
