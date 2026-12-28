// Test builds with EARLY=1 only: makes timed waits end early, as Windows' do. Windows counts a timeout in clock ticks from the last tick, not from the
// call, so a wait of 6 ms may end after less; how much less depends on the moment. Wine is exact and would never show it.
#pragma once
#include <winsock2.h>
#include <windows.h>
inline BOOL RxEarlyWait(volatile VOID* a, PVOID c, SIZE_T n, DWORD ms) { static thread_local unsigned r = GetCurrentThreadId(); r = r * 1103515245 + 12345; const DWORD less = (r >> 16) % 6; return WaitOnAddress(a, c, n, ms == INFINITE ? ms : ms > less ? ms - less : 0); }
#define WaitOnAddress RxEarlyWait
