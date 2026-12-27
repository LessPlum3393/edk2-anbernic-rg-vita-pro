#!/usr/bin/env bash
# Write the stub .tmh headers the Microsoft sample includes.
#
# The upstream sample gets these from the WPP preprocessor.  Here they are
# hand written stubs that pull in wpp-stub.h, so the upstream sources stay
# unchanged.
set -euo pipefail
SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)/src"

for f in driver.tmh fdo.tmh Device.tmh IO.tmh pdo.tmh; do
    cat > "$SRC/$f" <<'EOF'
/* Generated stand-in for the WPP header of the Microsoft sample: see
   wpp-stub.h for why the tracing is stubbed out. */
#include "wpp-stub.h"
EOF
done

echo "wrote:"
ls -1 "$SRC"/*.tmh
