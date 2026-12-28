#!/usr/bin/env bash
# Starts the real engine off screen under Wine with a software renderer. Usage: tests/engine.sh Rokori.apk libroblox.so [seconds]
set -euo pipefail
cd "$(dirname "$0")/.."; DEPS=${DEPS:-$PWD/.deps}; W=build/wine; export PATH=${LLVM_BIN:-/usr/lib/llvm-18/bin}:$PATH
cp build/rxjava.so build/rxlibc.so build/gles/{libGLESv2.dll,CoreMessaging.dll,d3dcompiler_47.dll} $W/; mkdir -p $W/rx_root/data
[ -s $W/rx_root/data/client_settings.json ] || curl -fsS -o $W/rx_root/data/client_settings.json https://clientsettingscdn.rokori.com/v2/settings/application/AndroidApp
# With RELAY=1, connections go through this machine's HTTP proxy, whose certificate the test copy of the assets must trust.
if [ -n "${RELAY:-}" ]; then python3 -I tests/relay.py > build/relay.txt 2>&1 & R=$!; trap 'kill $R' EXIT; fi
z() { echo "Z:$(realpath "$1" | tr / '\\')"; }; A=$(z "$1"); E=$(z "$2"); cd $W
env -i ${RELAY:+RX_RELAY=1} RX_KEYS="${KEYS:-}" LC_ALL=C.UTF-8 HOME="$HOME" PATH="$PATH" WINEPREFIX="${WINEPREFIX:-$DEPS/wine}" WINEDLLOVERRIDES=d3dcompiler_47=n WINEDEBUG="${WINEDEBUG:--all}" timeout "${3:-45}" xvfb-run -a /usr/lib/wine/wine64 host_test.exe rxlibc.so libc_test.so "$E" rxjava.so "$A"
