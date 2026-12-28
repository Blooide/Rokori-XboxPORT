#!/usr/bin/env bash
# Signs build/RokoriXbox.msix with a self-signed certificate made once and kept in ./signing (git-ignored).
set -euo pipefail
cd "$(dirname "$0")"
DEPS=${DEPS:-$PWD/.deps}; mkdir -p signing
if [ ! -f signing/dev.pfx ]; then
  (umask 077; python3 -c 'import secrets;print(secrets.token_urlsafe(24))' > signing/password.txt)
  OPENAPPX_PFX_PASSWORD=$(cat signing/password.txt) "$DEPS/venv/bin/openappx" sign --make-test-cert "CN=RokoriXboxDev" --cert-out signing/dev.pfx
fi
OPENAPPX_PFX_PASSWORD=$(cat signing/password.txt) "$DEPS/venv/bin/openappx" sign --package build/RokoriXbox.msix --pfx signing/dev.pfx --out build/RokoriXbox-signed.msix
"$DEPS/venv/bin/openappx" inspect --package build/RokoriXbox-signed.msix
