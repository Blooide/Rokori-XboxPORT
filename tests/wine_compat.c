/* Test builds only: Wine 9 lacks these UWP names for ordinary functions. */
__declspec(dllimport) int __stdcall VirtualProtect(void*, unsigned long long, unsigned long, unsigned long*);
__declspec(dllimport) void* __stdcall VirtualAlloc(void*, unsigned long long, unsigned long, unsigned long);
static int protect(void* p, unsigned long long n, unsigned long f, unsigned long* o) { return VirtualProtect(p, n, f, o); }
static void* alloc(void* p, unsigned long long n, unsigned long t, unsigned long f) { return VirtualAlloc(p, n, t, f); }
void* __imp_VirtualProtectFromApp = (void*)protect;
void* __imp_VirtualAllocFromApp = (void*)alloc;
