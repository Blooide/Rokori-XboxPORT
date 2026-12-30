#!/usr/bin/env bash
# Checks the library's own text and rounding functions on Linux, against the system's.
set -euo pipefail; cd "$(dirname "$0")/.."; T=$(mktemp -d); trap 'rm -rf "$T"' EXIT; CC=${LLVM_BIN:-/usr/lib/llvm-18/bin}/clang
D=(); for n in memcmp strlen memchr __strchrnul strcmp strncmp floorf ceilf round; do D+=("-D$n=rx_$n"); done
sed 's/alias("__strchrnul")/alias("rx___strchrnul")/' android/guest/strings.c > "$T/s.c"; "$CC" -O2 -ffreestanding -fno-builtin -Dstrchrnul=rx_strchrnul "${D[@]}" -c "$T/s.c" -o "$T/s.o"; "$CC" -O1 -fno-builtin -D_GNU_SOURCE -w tests/basics.c "$T/s.o" -lm -o "$T/t"; "$T/t"
