#!/usr/bin/env bash
# Tests the Android layer on Linux through Wine. Optional argument: path to libroblox.so. Run build.sh once first.
set -euo pipefail
cd "$(dirname "$0")/.."; DEPS=${DEPS:-$PWD/.deps}; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p build/wine
KV=10.0.26100.0; I=$DEPS/microsoft.windows.sdk.cpp/c/Include/$KV; L=$DEPS/microsoft.windows.sdk.cpp.x64/c; VC=$DEPS/visualcpptools.community.vs2017layout/lib/native; M=$DEPS/musl
[ -n "${SKIP_LIBC:-}" ] || android/build_libc.sh build/rxlibc.so
clang --target=x86_64-linux-android29 -fuse-ld=lld -shared -fPIC -O1 -w -nostdlib -nostdinc -fstack-protector-all -D__errno_location=__errno -I"$M/arch/x86_64" -I"$M/arch/generic" -Ibuild/libc/inc -I"$M/include" -Wl,-soname,libc_test.so -o build/libc_test.so tests/libc_test.c
python3 tools/gen_d3d11.py "$I" build/d3d11_empty.inc
python3 tools/gen_gl.py "$DEPS/angle/include" "$DEPS/angle/bin/libGLESv2.dll" "$(command -v llvm-readobj)" build/gl_table.inc
X=(); [ -z "${EARLY:-}" ] || X+=(/FItests/early_wait.h); [ -z "${STATS:-}" ] || X+=(/DRX_STATS)
for s in ${ONLY:-android/kernel.cpp android/gl.cpp android/direct12.cpp android/apk.cpp android/audio.cpp android/page.cpp android/pad.cpp android/keys.cpp android/cores.cpp android/blob.cpp third_party/qrcodegen/qrcodegen.cpp loader/elf_loader.cpp tests/host_test.cpp}; do
clang-cl --target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 /nologo /c /O2 /MT /EHsc /std:c++20 /W3 /D_USE_STD_VECTOR_ALGORITHMS=0 /DUNICODE /D_UNICODE /DNOMINMAX /FIvc_compat.h /Ishell /Ibuild "/I$DEPS/angle/include" /DWINAPI_FAMILY=WINAPI_FAMILY_APP /D_WIN32_WINNT=0x0A00 "${X[@]}" \
  /imsvc "$DEPS/stl/stl/inc" /imsvc "$VC/include" /imsvc "$I/ucrt" /imsvc "$I/shared" /imsvc "$I/um" /imsvc "$I/winrt" -Xclang -ivfsoverlay -Xclang build/vfs.yaml "/Fobuild/wine/$(basename "$s" .cpp).obj" "$s" &
done; for j in $(jobs -p); do wait "$j"; done
clang-cl --target=x86_64-pc-windows-msvc /nologo /c /O2 /Fobuild/wine/wine_compat.obj tests/wine_compat.c
lld-link /nologo /out:build/wine/host_test.exe /machine:x64 /subsystem:console /nodefaultlib:oldnames.lib /nodefaultlib:uuid.lib /nodefaultlib:kernel32.lib "/libpath:$VC/lib/x64" "/libpath:$L/ucrt/x64" "/libpath:$L/um/x64" build/wine/*.obj OneCore.Lib bcrypt.lib WS2_32.Lib d3d12.lib dxgi.lib
cp tests/windows10.manifest build/wine/host_test.exe.manifest # else ANGLE takes the machine for an old Windows and leaves out what it does on the console
cp build/rxlibc.so build/libc_test.so build/wine/; E=(); [ $# = 0 ] || E=("Z:$(realpath "$1" | tr / '\\')")
[ $# = 0 ] || { [ -n "${SKIP_JAVA:-}" ] || { android/build_cxx.sh && android/build_java.sh build/rxjava.so; }; cp build/rxjava.so build/wine/; E+=(rxjava.so); }
cd build/wine; mkdir -p "${WINEPREFIX:=$DEPS/wine}"
# A clean environment: Wine 9 crashes at start with some long variables set.
env -i ${RX_VOICETEST:+RX_VOICETEST=1} LC_ALL=C.UTF-8 HOME="$HOME" PATH="$PATH" WINEPREFIX="$WINEPREFIX" WINEDEBUG="${WINEDEBUG:--all}" timeout "${LIMIT:-100}" /usr/lib/wine/wine64 host_test.exe rxlibc.so libc_test.so "${E[@]}"
