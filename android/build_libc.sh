#!/usr/bin/env bash
# Builds the Android-side C library: musl (MIT licence) with its system calls sent to the host app, plus Android's differences.
# Usage: android/build_libc.sh output.so
set -euo pipefail
ROOT=$(cd "$(dirname "$0")/.." && pwd); DEPS=${DEPS:-$ROOT/.deps}; OUT=$(realpath -m "$1"); W=$ROOT/build/libc
export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH; mkdir -p "$DEPS" "$W"
if [ ! -d "$DEPS/musl" ]; then
  curl -fL --retry 3 -o "$DEPS/musl.tgz" http://archive.ubuntu.com/ubuntu/pool/universe/m/musl/musl_1.2.5.orig.tar.gz
  echo "a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4  $DEPS/musl.tgz" | sha256sum -c
  mkdir -p "$DEPS/musl.tmp"; tar xzf "$DEPS/musl.tgz" -C "$DEPS/musl.tmp" --strip-components=1; mv "$DEPS/musl.tmp" "$DEPS/musl"
fi
M=$DEPS/musl; mkdir -p "$W/inc/bits" "$W/obj"
sed -f "$M/tools/mkalltypes.sed" "$M/arch/x86_64/bits/alltypes.h.in" "$M/include/alltypes.h.in" > "$W/inc/bits/alltypes.h"
cp "$M/arch/x86_64/bits/syscall.h.in" "$W/inc/bits/syscall.h"; sed -n 's/__NR_/SYS_/p' < "$M/arch/x86_64/bits/syscall.h.in" >> "$W/inc/bits/syscall.h"
echo '#define VERSION "1.2.5"' > "$W/inc/version.h"
# Windows supplies thread stacks, so the block musl maps per thread holds only its own data.
python3 - "$M/src/thread/pthread_create.c" "$W/pthread_create.c" <<'P'
import sys
t=open(sys.argv[1]).read()
for a,b in [("guard = ROUND(attr._a_guardsize);\n\t\tsize = guard + ROUND(attr._a_stacksize\n\t\t\t+ libc.tls_size +  __pthread_tsd_size);","guard = 0;\n\t\tsize = ROUND(512 + libc.tls_size + __pthread_tsd_size);"),
            ("new->stack_size = stack - stack_limit;","new->stack_size = attr._a_stacksize;")]:
    assert t.count(a)==1; t=t.replace(a,b)
open(sys.argv[2],"w").write(t)
P
# Android's long double is 128-bit IEEE; musl's on x86-64 is the 80-bit x87 type. Convert where one crosses the boundary.
python3 - "$M/src/stdio" "$W" <<'P'
import sys
for f,a,b in [("vfprintf.c","arg->f = va_arg(*ap, long double);","arg->f = rx_from_quad(va_arg(*ap, __float128));"),("vfscanf.c","*(long double *)dest = y;","*(__float128 *)dest = rx_to_quad(y);")]:
    t=open(sys.argv[1]+"/"+f).read(); n=t.count(a); assert n>=1,(f,n)
    open(sys.argv[2]+"/"+f,"w").write('#include "rx_quad.h"\n'+t.replace(a,b))
P
find "$ROOT/build/libc/obj" -name "*.o" -delete # stale objects would be linked twice
FLAGS=(--target=x86_64-linux-musl -std=gnu11 -O2 -fPIC -ffreestanding -nostdinc -fno-stack-protector -mno-red-zone -fno-strict-aliasing -frounding-math
  -ffunction-sections -fdata-sections -fno-asynchronous-unwind-tables -w -D_XOPEN_SOURCE=700
  -I"$ROOT/android/guest" -I"$M/arch/x86_64" -I"$M/arch/generic" -I"$W/inc" -I"$M/src/include" -I"$M/src/internal" -I"$M/include" -idirafter "$(clang -print-resource-dir)/include")
cd "$M"
# Left out: process creation, dynamic loading, cancellation and everything the host app replaces.
{ find src -name '*.c' -not -path 'src/*/*/*' ; find src/malloc/mallocng -name '*.c'; } | grep -vE '^src/(ldso|ipc|mq|aio|crypt|passwd|temp)/|thread/(pthread_cancel|synccall|clone|__unmapself|__set_thread_area|pthread_create|vmlock_dummy)\.c|stdio/(vfprintf|vfscanf)\.c|process/(vfork|_Fork)\.c' | sort > "$W/c.txt"
find src/math/x86_64 -name '*.c' >> "$W/c.txt"
S="src/string/x86_64/memmove.s src/string/x86_64/memcpy.s src/string/x86_64/memset.s src/signal/x86_64/sigsetjmp.s src/setjmp/x86_64/longjmp.s src/setjmp/x86_64/setjmp.s src/fenv/x86_64/fenv.s $(find src/math/x86_64 -name '*.s')"
# An assembly or arch-specific file replaces the generic one of the same name.
for f in $S $(find src/math/x86_64 -name '*.c'); do d=$(dirname "$(dirname "$f")"); b=$(basename "${f%.*}"); echo "$d/$b.c"; done > "$W/skip.txt"
printf '%s\n' src/time/clock_gettime.c src/string/{memcmp,strlen,memchr,strchrnul,strcmp,strncmp}.c src/math/{floorf,ceilf,round}.c >> "$W/skip.txt"; S=$(printf '%s\n' $S | grep -vE '/mem(move|cpy|set)\.s$') # ours: android/guest/memory.c, clock.c and strings.c
grep -vxFf "$W/skip.txt" "$W/c.txt" > "$W/use.txt" || true
export W; one() { local f=$1; shift; clang "$@" -c "$f" -o "$W/obj/$(echo "${f#/}" | tr / _).o"; }; export -f one
{ cat "$W/use.txt"; printf '%s\n' $S "$W/pthread_create.c" "$W/vfprintf.c" "$W/vfscanf.c" "$ROOT/android/guest/bionic.c" "$ROOT/android/guest/ndk.c" "$ROOT/android/guest/memory.c" "$ROOT/android/guest/clock.c" "$ROOT/android/guest/strings.c"; } | xargs -P "$(nproc)" -I{} bash -c 'one "$@"' _ {} "${FLAGS[@]}"
# Only what the engine asks for is exported, plus our own entry points.
{ echo '{ global: rx_*; bx_*;'; sed 's/$/;/' "$ROOT/docs/engine-imports.txt"; echo 'malloc; free; calloc; realloc; memalign; __errno_location; aligned_alloc; posix_memalign; bcmp; catopen; catgets; catclose; getifaddrs; freeifaddrs; isalnum; isalpha; isdigit; isxdigit; isupper; islower; ispunct; toupper; isdigit_l; isxdigit_l; islower_l; isupper_l; strtod_l; strtof_l; strdup; setenv; unsetenv; usleep; send; recv; htonl; htons; ntohl; ntohs; local: *; };'; } > "$W/exports.map"
clang --target=x86_64-linux-musl -fuse-ld=lld -shared -nostdlib -Wl,-Bsymbolic,--gc-sections,--no-undefined,-z,max-page-size=16384,--version-script="$W/exports.map",--undefined-version,-soname,rxlibc.so -o "$OUT" "$W"/obj/*.o
if llvm-objdump -d --no-show-raw-insn "$OUT" | grep -E $'\t(syscall|sysenter)|%fs:'; then echo "the library still contains a raw system call or FS access" >&2; exit 1; fi
