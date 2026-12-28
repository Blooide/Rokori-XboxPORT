#!/usr/bin/env bash
# Builds LLVM's C++ library (Apache-2.0 with LLVM exception) for Android-side code, on top of our musl. Output: build/cxx/libcxx.a
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); DEPS=${DEPS:-$ROOT/.deps}; R=$DEPS/llvm-rt; W=$ROOT/build/cxx; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH
if [ ! -d "$R" ]; then
  mkdir -p "$R.tmp"; curl -fL --retry 3 https://codeload.github.com/llvm/llvm-project/tar.gz/refs/tags/llvmorg-18.1.8 | tar xz -C "$R.tmp" --strip-components=1 --wildcards '*/libcxx/*' '*/libcxxabi/*' '*/libunwind/*' '*/compiler-rt/lib/builtins/*' '*/LICENSE.TXT'
  mv "$R.tmp/compiler-rt/lib/builtins" "$R.tmp/builtins"; mv "$R.tmp" "$R"
fi
mkdir -p "$W/obj" "$W/include"
if [ ! -f "$W/include/vector" ]; then
  cp -r "$R/libcxx/include/." "$W/include/"; cp "$R/libcxxabi/include/"*.h "$W/include/"
  python3 - "$W/include" "$R" <<'P'
import sys,re
d=sys.argv[1]
on={'_LIBCPP_ABI_VERSION':'1','_LIBCPP_ABI_NAMESPACE':'__1','_LIBCPP_HAS_MUSL_LIBC':'','_LIBCPP_HAS_NO_VENDOR_AVAILABILITY_ANNOTATIONS':'','_LIBCPP_HAS_THREAD_API_PTHREAD':'','_LIBCPP_PSTL_CPU_BACKEND_SERIAL':'','_LIBCPP_HARDENING_MODE_DEFAULT':'2','_LIBCPP_HAS_NO_TIME_ZONE_DATABASE':'','_LIBCPP_HAS_NO_INCOMPLETE_PSTL':''}
s='#pragma once\n'+''.join(f'#define {k} {v}\n' for k,v in on.items())
open(d+'/__config_site','w').write(s); open(d+'/__assertion_handler','w').write(open(sys.argv[2]+'/libcxx/vendor/llvm/default_assertion_handler.in').read())
P
fi
F=(--target=x86_64-linux-musl -O2 -fPIC -fno-stack-protector -mno-red-zone -femulated-tls -ffunction-sections -fdata-sections -nostdinc -w -D_GNU_SOURCE -D_LIBCPP_BUILDING_LIBRARY -DLIBCXX_BUILDING_LIBCXXABI -D_LIBCXXABI_BUILDING_LIBRARY -D_LIBUNWIND_IS_NATIVE_ONLY -DNDEBUG -D__STDC_FORMAT_MACROS)
CC=(-I"$(clang -print-resource-dir)/include" -I"$DEPS/musl/arch/x86_64" -I"$DEPS/musl/arch/generic" -I"$ROOT/build/libc/inc" -I"$DEPS/musl/include" -I"$ROOT/android/guest")
{ find "$R/libcxx/src" -name '*.cpp' | grep -vE '/(experimental|support/(win32|ibm)|pstl)/|/(print|tz|tzdb_list|tzdb|leap_seconds|time_zone|chrono_tzdb)\.cpp'; find "$R/libcxxabi/src" -name '*.cpp' | grep -vE 'noexception|cxa_thread_atexit'; ls "$R"/libunwind/src/{libunwind.cpp,Unwind-EHABI.cpp,UnwindLevel1.c,UnwindLevel1-gcc-ext.c,UnwindRegistersRestore.S,UnwindRegistersSave.S}; ls "$R"/builtins/{emutls,muldc3,mulsc3,divti3,modti3,udivmodti4,udivti3,umodti3,mulxc3}.c; } > "$W/list"
one() { o="$W/obj/$(echo "$1" | sed 's|.*/llvm-rt/||; s|/|_|g').o"; f=$1; shift; [ "$o" -nt "$f" ] && exit 0
  case $f in *.cpp) clang++ -std=c++23 -nostdinc++ -I"$W/include" -I"$R/libcxx/src" -I"$R/libcxxabi/src" -I"$R/libunwind/include" "$@" -c "$f" -o "$o";; *) clang -std=gnu17 -I"$R/libunwind/include" "$@" -c "$f" -o "$o";; esac; }
export -f one; export W R
xargs -P "$(nproc)" -I{} bash -c 'one "$@"' _ {} "${F[@]}" "${CC[@]}" < "$W/list"
llvm-ar rcs "$W/libcxx.a" "$W"/obj/*.o
