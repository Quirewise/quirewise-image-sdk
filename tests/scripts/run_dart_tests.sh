#!/usr/bin/env bash
# Run the Dart FFI test suite for quirewise_image against a REAL shared library.
#
# Usage (from anywhere):
#   QWI_LIBRARY=/abs/path/libquirewise_image_sdk.so \
#   QWI_WRONG_LIBRARY=/abs/path/libquirewise_ir.so \
#   QWI_FAKE_WRONG_ABI=/abs/path/libqwi_fake_wrong_abi.so \
#   QWI_FAKE_WRONG_IDENTITY=/abs/path/libqwi_fake_wrong_identity.so \
#   [DART=/abs/path/to/dart] [QWI_EXPECT_SHA256=<hex>] \
#   bash tests/scripts/run_dart_tests.sh
#
# Required environment:
#   QWI_LIBRARY              the ABI 1 quirewise_image_sdk shared library
#   QWI_WRONG_LIBRARY        a real, different shared library (e.g. libquirewise_ir.so)
#   QWI_FAKE_WRONG_ABI       test fake reporting ABI 99 (built under <build>/test-fakes)
#   QWI_FAKE_WRONG_IDENTITY  test fake reporting the wrong identity string
# Optional:
#   DART                     dart executable (default: dart on PATH)
#   QWI_EXPECT_SHA256        pin the SHA-256 of QWI_LIBRARY
#   QWI_FIXTURE_DIR          defaults to <repo>/tests/fixtures
#   PUB_CACHE                pub cache containing ffi/test/lints when offline
#
# The script fails loudly when a required variable is missing; no test is
# skipped and no library is simulated.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
DART_BIN="${DART:-dart}"

for name in QWI_LIBRARY QWI_WRONG_LIBRARY QWI_FAKE_WRONG_ABI QWI_FAKE_WRONG_IDENTITY; do
    if [ -z "${!name:-}" ]; then
        echo "error: $name is required (see header of $0)" >&2
        exit 2
    fi
done
export QWI_FIXTURE_DIR="${QWI_FIXTURE_DIR:-$REPO_ROOT/tests/fixtures}"

cd "$REPO_ROOT/bindings/dart"
echo "== dart: $("$DART_BIN" --version 2>&1 | head -1)"
echo "== library: $QWI_LIBRARY"
if command -v sha256sum >/dev/null 2>&1; then
    sha256sum "$QWI_LIBRARY"
fi
echo "== pub get =="
"$DART_BIN" pub get --offline 2>/dev/null || "$DART_BIN" pub get
echo "== analyze =="
"$DART_BIN" analyze
echo "== test =="
"$DART_BIN" test -r expanded
