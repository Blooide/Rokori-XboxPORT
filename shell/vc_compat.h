// Fills gaps between the 2017 vcruntime headers (NuGet) and the newer open-source STL headers.
// Not needed with a current MSVC toolset.
#pragma once
#include <vcruntime.h>
#ifndef _NODISCARD
#define _NODISCARD [[nodiscard]]
#endif
#ifndef _HAS_NODISCARD
#define _HAS_NODISCARD 1
#endif
#ifndef _VCRT_NOALIAS
#define _VCRT_NOALIAS __declspec(noalias)
#endif
#ifndef _VCRT_RESTRICT
#define _VCRT_RESTRICT __declspec(restrict)
#endif
#ifndef _MSVC_CONSTEXPR
#define _MSVC_CONSTEXPR
#endif
#ifndef _CRT_SATELLITE_1
#define _CRT_SATELLITE_1
#endif
#ifndef _CRT_SATELLITE_2
#define _CRT_SATELLITE_2
#endif
#define _CRT_SATELLITE_CODECVT_IDS
#define _CRT_SATELLITE_CODECVT_IDS_NOIMPORT
#ifndef _HAS_CXX17
#define _HAS_CXX17 1
#endif
#ifndef _HAS_CXX20
#define _HAS_CXX20 1
#endif
#ifndef _HAS_CXX23
#define _HAS_CXX23 0
#endif
#include <stddef.h>
namespace std { enum class align_val_t : size_t {}; }
void* __cdecl operator new(size_t, std::align_val_t);
void* __cdecl operator new[](size_t, std::align_val_t);
void __cdecl operator delete(void*, std::align_val_t) noexcept;
void __cdecl operator delete(void*, size_t, std::align_val_t) noexcept;
void __cdecl operator delete[](void*, std::align_val_t) noexcept;
#include <compare>
