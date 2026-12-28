#!/usr/bin/env bash
# Tests the loader on Linux. Optional argument: path to Rokori's lib/x86_64/libroblox.so
set -euo pipefail
cd "$(dirname "$0")"; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p build
clang++ --target=x86_64-linux-android29 -fuse-ld=lld -shared -fPIC -O1 -nostdlib -fno-exceptions -fstack-protector-all -Wl,--pack-dyn-relocs=android -Wl,-z,max-page-size=16384 -Wl,-soname,selftest.so -o build/selftest.so tests/selftest.cpp
g++ -std=c++20 -g -O1 -Wall -fsanitize=address,undefined -fno-stack-protector -o build/loader_test loader/elf_loader.cpp tests/loader_test.cpp
ASAN_OPTIONS=detect_leaks=0 ./build/loader_test build/selftest.so "$@"
