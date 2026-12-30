#!/usr/bin/env bash
# Usage: tests/net_diff.sh [first seed] [how many] [steps]. Run android/test.sh once before.
set -euo pipefail
cd "$(dirname "$0")/.."; A=${1:-1}; N=${2:-3}; T=${3:-2500}; mkdir -p build/net
printf '#include <stdlib.h>\n#include "../../tests/net_diff.h"\nstatic void say(const char* s) { puts(s); }\nint main(int n, char** v) { net_diff((unsigned)atoi(v[1]), atoi(v[2]), say); }\n' > build/net/m.c; clang-18 -O1 -w -o build/net/linux build/net/m.c
cd build/wine; for s in $(seq "$A" $((A + N - 1))); do ../net/linux "$s" "$T" > ../net/linux.$s & env -i RX_NETDIFF="$s" RX_NETSTEPS="$T" LC_ALL=C.UTF-8 HOME="$HOME" PATH="$PATH" WINEPREFIX="${WINEPREFIX:-$PWD/../../.deps/wine}" WINEDEBUG=-all timeout 100 /usr/lib/wine/wine64 host_test.exe rxlibc.so libc_test.so 2>&1 | grep -a 'I/diff: ' | sed 's#.*I/diff: ##; s/\r//' > ../net/ours.$s || true; wait || true || true
  if cmp -s ../net/linux.$s ../net/ours.$s; then echo "PASS network as on Linux: seed $s, $(wc -l < ../net/ours.$s) calls"; else echo "FAIL seed $s: $(wc -l < ../net/linux.$s) and $(wc -l < ../net/ours.$s) lines, $(diff ../net/linux.$s ../net/ours.$s | grep -c '^<') differ"; diff ../net/linux.$s ../net/ours.$s | head -${SHOW:-6} || true; fi; done
