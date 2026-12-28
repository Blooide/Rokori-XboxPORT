#!/usr/bin/env bash
# Builds the Java stand-in as an Android-side library: libjnivm (MIT) and Cordial's Android classes (GPL-3.0), over our musl and libc++.
# Usage: android/build_java.sh output.so
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); DEPS=${DEPS:-$ROOT/.deps}; OUT=$(realpath -m "$1"); W=$ROOT/build/java; T=$ROOT/third_party; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p "$W"
F=(--target=x86_64-linux-musl -std=c++17 -O2 -fPIC -fno-stack-protector -mno-red-zone -femulated-tls -ffunction-sections -fdata-sections -nostdinc -nostdinc++ -w -D_GNU_SOURCE -DHAVE_LOGGER -DEnableJNIVMGC -DJNI_DEBUG -DJNIVM_FAKE_JNI_SYNTAX=0
  -I"$ROOT/build/cxx/include" -I"$DEPS/llvm-rt/libunwind/include" -I"$ROOT/android/guest/cxx" -I"$(clang -print-resource-dir)/include" -I"$DEPS/musl/arch/x86_64" -I"$DEPS/musl/arch/generic" -I"$ROOT/build/libc/inc" -I"$DEPS/musl/include" -I"$T/libjnivm/include" -I"$T/libjnivm/src" -I"$T/cordial/native" -I"$T/cordial/native/jnivm_logger")
N=$T/cordial/native
S=("$T"/libjnivm/src/jnivm/*.cpp "$T"/libjnivm/src/jnivm/internal/*.cpp "$T"/libjnivm/src/jnivm/internal/codegen/*.cpp "$N/jnivm_logger/log.cpp" "$ROOT"/android/java/*.cpp)
for f in jni_shim android_classes game_activity init_params accessibility cookies audio_classes deeplink clipboard permissions_transport local_storage platform_classes battery unanswered_classes aaudio; do S+=("$N/$f.cpp"); done
export W; printf '%s\n' "${S[@]}" | xargs -P "$(nproc)" -I{} bash -c 'o="$W/$(basename "$(dirname "$1")")_$(basename "$1").o"; f=$1; shift; [ "$o" -nt "$f" ] || clang++ "$@" -c "$f" -o "$o"' _ {} "${F[@]}"
O=(); for f in "${S[@]}"; do O+=("$W/$(basename "$(dirname "$f")")_$(basename "$f").o"); done
clang --target=x86_64-linux-musl -fuse-ld=lld -shared -nostdlib -Wl,-Bsymbolic,--gc-sections,-z,max-page-size=16384,--eh-frame-hdr,-soname,rxjava.so ${LINK:-} -Wl,--version-script="$ROOT/android/java/exports.map" -o "$OUT" "${O[@]}" "$ROOT/build/cxx/libcxx.a"
