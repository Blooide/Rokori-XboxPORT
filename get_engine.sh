#!/usr/bin/env bash
# Downloads Rokori's official Android app, checks Rokori's signature, and extracts the engine for the Xbox app.
# Usage: ./get_engine.sh [already-downloaded Rokori.apk]
set -euo pipefail
cd "$(dirname "$0")"; mkdir -p input/apk; apk=${1:-input/apk/Rokori.apk}
[ -f "$apk" ] || curl -fL --retry 3 -o "$apk" https://setup.rokori.com/Rokori.apk
[ -x .deps/venv/bin/python ] || { mkdir -p .deps; python3 -m venv .deps/venv; }
.deps/venv/bin/python -c 'import cryptography' 2>/dev/null || .deps/venv/bin/pip -q install 'openappx[sign]==0.7.0'
.deps/venv/bin/python -I tools/verify_apk.py "$apk" 836d0ca5ee0d91631ea6b1c1a3a9c6478674b158a2e644d7c7431a50b5bed6f4
unzip -qoj "$apk" lib/x86_64/libroblox.so -d input/apk
echo "Copy this file to the app's LocalState folder: $PWD/input/apk/libroblox.so"
