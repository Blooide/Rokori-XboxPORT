#!/usr/bin/env bash
# Builds and runs tests/pictures_test.cpp under Wine. Run android/test.sh once first. Arguments go to the test: [plain|ours] [rounds]
set -euo pipefail
cd "$(dirname "$0")/.."; DEPS=${DEPS:-$PWD/.deps}; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p build/pictures
KV=10.0.26100.0; I=$DEPS/microsoft.windows.sdk.cpp/c/Include/$KV; L=$DEPS/microsoft.windows.sdk.cpp.x64/c; VC=$DEPS/visualcpptools.community.vs2017layout/lib/native
clang-cl --target=x86_64-pc-windows-msvc -fms-compatibility-version=19.40 /nologo /c /O2 /MT /EHsc /std:c++20 -w /D_USE_STD_VECTOR_ALGORITHMS=0 /DNOMINMAX /FIvc_compat.h /FIalgorithm /Ishell "/I$DEPS/angle/include" \
  /imsvc "$DEPS/stl/stl/inc" /imsvc "$VC/include" /imsvc "$I/ucrt" /imsvc "$I/shared" /imsvc "$I/um" /imsvc "$I/winrt" -Xclang -ivfsoverlay -Xclang build/vfs.yaml /Fobuild/pictures/pictures_test.obj tests/pictures_test.cpp
O=(); for f in build/wine/*.obj; do [ "$(basename "$f")" = host_test.obj ] || O+=("$f"); done
eval "$(grep -E '^lld-link .*host_test.exe' android/test.sh | sed 's#/out:build/wine/host_test.exe#/out:build/pictures/pictures_test.exe#; s#build/wine/\*.obj#build/pictures/pictures_test.obj "${O[@]}"#')"
cp tests/windows10.manifest build/pictures/pictures_test.exe.manifest # else ANGLE takes the machine for an old Windows and leaves out what it does on the console
cp build/wine/*.dll build/pictures/; cd build/pictures
one() { env -i RX_DIRECT12=$1 ${VK:-} LC_ALL=C.UTF-8 HOME="$HOME" PATH="$PATH" WINEPREFIX="${WINEPREFIX:-$DEPS/wine}" WINEDLLOVERRIDES=d3dcompiler_47=n WINEDEBUG="${WINEDEBUG:--all}" timeout "${LIMIT:-100}" xvfb-run -a /usr/lib/wine/wine64 pictures_test.exe pictures$1.bin "${2:-1}" 2>&1 | grep -v "^  [gs][rh]a\|X conn" || true; }
rm -f pictures0.bin pictures1.bin; one 0; one 1 "${1:-1}"; python3 ../../tests/pictures.py pictures0.bin pictures1.bin
