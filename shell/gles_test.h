#pragma once
#include <string>
// Proves Android-style graphics (OpenGL ES 3) through ANGLE on Direct3D 11. window: the CoreWindow, or null to draw off screen only.
// pump is called once per visible frame. Returns true when every check passed. Call on the window's thread.
bool RunGlesTest(void* window, void (*pump)(), void (*log)(std::wstring const&));
