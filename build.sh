#!/usr/bin/env bash
# Builds an unsigned Xbox package on Ubuntu 24.04; sign.sh signs it. See docs/BUILD.md.
# The Microsoft SDK and VC tools come from nuget.org under Microsoft's own licences.
set -euo pipefail
cd "$(dirname "$0")"
DEPS=${DEPS:-$PWD/.deps}; OUT=$PWD/build
SV=10.0.26100.9457; KV=10.0.26100.0
export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH
mkdir -p "$DEPS" "$OUT/layout"
fetch() {
  [ -d "$DEPS/$1" ] && return
  curl -fL --retry 3 -o "$DEPS/$1.zip" "https://api.nuget.org/v3-flatcontainer/$1/$2/$1.$2.nupkg"
  unzip -qo "$DEPS/$1.zip" -d "$DEPS/$1.tmp"
  mv "$DEPS/$1.tmp" "$DEPS/$1"
}
fetch microsoft.windows.sdk.cpp $SV
fetch microsoft.windows.sdk.cpp.x64 $SV
fetch visualcpptools.community.vs2017layout 14.11.25547
# NuGet only has the 2017 STL; C++/WinRT needs a newer one. Microsoft's STL is open source.
STLV=vs-2022-17.10
# ANGLE (OpenGL ES on Direct3D 11, BSD licence): Microsoft's SkiaSharp package has a recent build that draws to a UWP window; headers from ANGLE's own.
if [ ! -f "$DEPS/angle/bin/libGLESv2.dll" ] || [ ! -d "$DEPS/angle/licenses/x" ]; then
  mkdir -p "$DEPS/angle/bin" "$DEPS/angle/licenses/x"
  curl -fL --retry 3 -o "$DEPS/angle/skia.zip" https://api.nuget.org/v3-flatcontainer/skiasharp.nativeassets.winui/4.159.0/skiasharp.nativeassets.winui.4.159.0.nupkg
  curl -fL --retry 3 -o "$DEPS/angle/angle.zip" https://api.nuget.org/v3-flatcontainer/angle.windowsstore/2.1.14/angle.windowsstore.2.1.14.nupkg
  printf '%s\n' "098a6b8be8d0163286d90d411cb5d1cd9fcd3f44a1969b78a1a821da4e0c93dc  $DEPS/angle/skia.zip" "566f78d4fab2086e694dc8f1edcdb498ee549dade8a198ca95246cfdd0632e98  $DEPS/angle/angle.zip" | sha256sum -c
  unzip -qoj "$DEPS/angle/skia.zip" runtimes/win-x64/native/libGLESv2.dll -d "$DEPS/angle/bin"; unzip -qoj "$DEPS/angle/skia.zip" THIRD-PARTY-NOTICES.txt -d "$DEPS/angle/licenses/x"
  unzip -qo "$DEPS/angle/angle.zip" 'Include/*' -d "$DEPS/angle"; mkdir -p "$DEPS/angle/include"; cp -r "$DEPS/angle/Include/." "$DEPS/angle/include/"
fi
if [ ! -d "$DEPS/stl" ]; then
  curl -fL --retry 3 -o "$DEPS/stl.tgz" "https://codeload.github.com/microsoft/STL/tar.gz/refs/tags/$STLV"
  mkdir -p "$DEPS/stl.tmp"; tar xzf "$DEPS/stl.tgz" -C "$DEPS/stl.tmp" --strip-components=1; mv "$DEPS/stl.tmp" "$DEPS/stl"
fi
if [ ! -x "$DEPS/venv/bin/openappx" ]; then
  python3 -m venv "$DEPS/venv"
  "$DEPS/venv/bin/pip" -q install 'openappx[sign]==0.7.0'
fi
I=$DEPS/microsoft.windows.sdk.cpp/c/Include/$KV
L=$DEPS/microsoft.windows.sdk.cpp.x64/c
VC=$DEPS/visualcpptools.community.vs2017layout/lib/native
python3 tools/make_vfs.py "$OUT/vfs.yaml" "$I/shared" "$I/um" "$I/winrt" "$I/ucrt" "$I/cppwinrt"

python3 tools/gen_d3d11.py "$I" "$OUT/d3d11_empty.inc"
python3 tools/gen_gl.py "$DEPS/angle/include" "$DEPS/angle/bin/libGLESv2.dll" "$(command -v llvm-readobj)" "$OUT/gl_table.inc"
for src in shell/gles_test.cpp shell/main.cpp shell/engine_test.cpp shell/versions.cpp loader/elf_loader.cpp android/kernel.cpp android/gl.cpp android/direct12.cpp android/apk.cpp android/audio.cpp android/page.cpp android/pad.cpp android/keys.cpp android/cores.cpp android/blob.cpp third_party/qrcodegen/qrcodegen.cpp; do
clang-cl --target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 /nologo /c /O2 /MT /EHsc /std:c++20 /W3 -ferror-limit=200 /D_USE_STD_VECTOR_ALGORITHMS=0 \
  /DUNICODE /D_UNICODE /DNOMINMAX /FIvc_compat.h /Ishell /Ibuild "/I$DEPS/angle/include" /DWINAPI_FAMILY=WINAPI_FAMILY_APP /D_WIN32_WINNT=0x0A00 \
  /imsvc "$DEPS/stl/stl/inc" /imsvc "$VC/include" /imsvc "$I/ucrt" /imsvc "$I/shared" /imsvc "$I/um" /imsvc "$I/winrt" /imsvc "$I/cppwinrt" \
  -Xclang -ivfsoverlay -Xclang "$OUT/vfs.yaml" "/Fo$OUT/$(basename "$src" .cpp).obj" "$src" &
done; for j in $(jobs -p); do wait "$j"; done
OBJS=("$OUT/gles_test.obj" "$OUT/main.obj" "$OUT/engine_test.obj" "$OUT/versions.obj" "$OUT/elf_loader.obj" "$OUT/kernel.obj" "$OUT/gl.obj" "$OUT/direct12.obj" "$OUT/apk.obj" "$OUT/audio.obj" "$OUT/page.obj" "$OUT/pad.obj" "$OUT/keys.obj" "$OUT/cores.obj" "$OUT/blob.obj" "$OUT/qrcodegen.obj")

# kernel32.lib is excluded on purpose: only the UWP umbrella library is linked,
# so a desktop-only API fails here instead of on the console.
lld-link /nologo "/out:$OUT/layout/RokoriXbox.exe" /machine:x64 /subsystem:windows /appcontainer \
  /dynamicbase /nxcompat /highentropyva /nodefaultlib:kernel32.lib /nodefaultlib:oldnames.lib /nodefaultlib:uuid.lib "/map:$OUT/RokoriXbox.map" \
  "/libpath:$VC/lib/x64" "/libpath:$L/ucrt/x64" "/libpath:$L/um/x64" "${OBJS[@]}" WindowsApp.lib d3d12.lib dxgi.lib

# The 2017 C++ library is only safe for functions whose interface never changed.
# Fail if our own code starts calling anything else in it (std::mutex, for example).
extra=$(comm -12 <(llvm-nm -u "${OBJS[@]}" | awk '$1=="U"{print $2}' | sort -u) \
                 <(llvm-nm --defined-only "$VC/lib/x64/libcpmt.lib" 2>/dev/null | awk '$2=="T"{print $NF}' | sort -u) \
        | grep -vE '^(_Thrd_yield|\?(_Xlength_error|_Xout_of_range|_Xbad_function_call)@std@@.*|\?__ExceptionPtr[A-Za-z]+@@.*)$' || true)
[ -z "$extra" ] || { echo "unsafe 2017 C++ library calls: $extra" >&2; exit 1; }

clang++ --target=x86_64-linux-android29 -fuse-ld=lld -shared -fPIC -O1 -nostdlib -fno-exceptions -fstack-protector-all \
  -Wl,--pack-dyn-relocs=android -Wl,-z,max-page-size=16384 -Wl,-soname,selftest.so -o "$OUT/layout/selftest.so" tests/selftest.cpp
android/build_libc.sh "$OUT/layout/rxlibc.so"; android/build_cxx.sh; android/build_java.sh "$OUT/layout/rxjava.so"; cp "$OUT/layout/rxlibc.so" "$OUT/layout/rxjava.so" "$OUT/"; cp third_party/cordial/LICENSE "$OUT/layout/GPL-3.0.txt"; cp third_party/cordial/NOTICE "$OUT/layout/Cordial-NOTICE.txt"; cp third_party/libjnivm/LICENSE "$OUT/layout/libjnivm-LICENSE.txt"; cp "$DEPS/llvm-rt/LICENSE.TXT" "$OUT/layout/LLVM-LICENSE.txt"
M=$DEPS/musl; cp "$M/COPYRIGHT" "$OUT/layout/musl-LICENSE.txt"
clang --target=x86_64-linux-android29 -fuse-ld=lld -shared -fPIC -O1 -w -nostdlib -nostdinc -fstack-protector-all -D__errno_location=__errno -I"$M/arch/x86_64" -I"$M/arch/generic" -Ibuild/libc/inc -I"$M/include" -Wl,-soname,libc_test.so -o "$OUT/layout/libc_test.so" tests/libc_test.c
cp "$DEPS/angle/bin/libGLESv2.dll" "$OUT/layout/"; cp "$DEPS/angle/licenses/x/THIRD-PARTY-NOTICES.txt" "$OUT/layout/ANGLE-NOTICES.txt"
cp shell/AppxManifest.xml "$OUT/layout/"; mkdir -p "$OUT/layout/fonts"; cp shell/fonts/* "$OUT/layout/fonts/"
python3 tools/make_assets.py "$OUT/layout/Assets"
# --allow-missing: the packer wants a .winmd for EntryPoint, but this EXE calls CoreApplication::Run itself.
"$DEPS/venv/bin/openappx" pack --allow-missing --root "$OUT/layout" --out "$OUT/RokoriXbox.msix"
