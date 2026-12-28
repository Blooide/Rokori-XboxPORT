#!/usr/bin/env bash
# Runs the graphics test off screen under Wine with a software renderer: checks the code, not the console's speed. Needs wine64, xvfb, Mesa.
set -euo pipefail
cd "$(dirname "$0")/.."; DEPS=${DEPS:-$PWD/.deps}; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p build/gles
KV=10.0.26100.0; I=$DEPS/microsoft.windows.sdk.cpp/c/Include/$KV; L=$DEPS/microsoft.windows.sdk.cpp.x64/c; VC=$DEPS/visualcpptools.community.vs2017layout/lib/native
for s in shell/gles_test.cpp tests/gles_main.cpp; do clang-cl --target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 /nologo /c /O2 /MT /EHsc /std:c++20 /D_USE_STD_VECTOR_ALGORITHMS=0 /DGLES_DESKTOP /DUNICODE /DNOMINMAX /FIvc_compat.h /Ishell "/I$DEPS/angle/include" \
  /imsvc "$DEPS/stl/stl/inc" /imsvc "$VC/include" /imsvc "$I/ucrt" /imsvc "$I/shared" /imsvc "$I/um" /imsvc "$I/winrt" -Xclang -ivfsoverlay -Xclang build/vfs.yaml "/Fobuild/gles/$(basename "$s" .cpp).obj" "$s"; done
lld-link /nologo /out:build/gles/gles.exe /machine:x64 /subsystem:console /nodefaultlib:kernel32.lib /nodefaultlib:oldnames.lib /nodefaultlib:uuid.lib "/libpath:$VC/lib/x64" "/libpath:$L/ucrt/x64" "/libpath:$L/um/x64" build/gles/*.obj OneCore.Lib
# Wine has no CoreMessaging.dll; the test never calls into it.
echo '__declspec(dllexport) long CreateDispatcherQueueController(void) { return -1; } int __stdcall _DllMainCRTStartup(void* a, unsigned b, void* c) { return 1; }' > build/gles/cm.c
clang-cl --target=x86_64-pc-windows-msvc /nologo /c /Fobuild/gles/cm.o build/gles/cm.c; lld-link /nologo /dll /nodefaultlib /out:build/gles/CoreMessaging.dll build/gles/cm.o
cp "$DEPS/angle/bin/libGLESv2.dll" build/gles/; cd build/gles; mkdir -p "${WINEPREFIX:=$DEPS/wine}" && cp "$DEPS/microsoft.windows.sdk.cpp/c/Redist/D3D/x64/d3dcompiler_47.dll" .
env -i LC_ALL=C.UTF-8 HOME="$HOME" PATH="$PATH" WINEPREFIX="$WINEPREFIX" WINEDLLOVERRIDES=d3dcompiler_47=n WINEDEBUG="${WINEDEBUG:--all}" timeout "${LIMIT:-50}" xvfb-run -a /usr/lib/wine/wine64 gles.exe
