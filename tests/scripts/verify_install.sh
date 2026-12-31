#!/usr/bin/env bash
# End-to-end native verification for the Quirewise Image SDK:
#   static build -> CTest -> install -> external C/C++ consumers (installed package)
#   shared build -> CTest -> install -> external consumers -> export / NEEDED checks
#   optional ASan/UBSan/LSan build -> CTest
#
# Required environment (colon- or semicolon-separated CMake prefix paths;
# colons are converted to CMake's list separator before use):
#   QWI_STATIC_DEPS  dependency prefixes for the static build, e.g.
#                    "<image-ir-static-prefix>:<ir-static-prefix>:<baseline-static-prefix>"
#   QWI_SHARED_DEPS  dependency prefixes for the shared build (same libraries built shared)
# Optional:
#   QWI_WORK_DIR     scratch directory (default: ${TMPDIR:-/tmp}/quirewise-image-sdk-verify)
#   QWI_VERIFY_STATIC=1 QWI_VERIFY_SHARED=1 QWI_VERIFY_ASAN=0
#   QWI_CMAKE_GENERATOR (e.g. "Ninja" or "Unix Makefiles"; default: CMake's)
#   QWI_JOBS         parallel build jobs (default: nproc)
#
# The Image dependency must be built with -DQUIREWISE_IMAGE_BUILD_IR_DIALECT=ON
# and expose Quirewise::ImageIr + include/quirewise/image/image_ir.h.  A
# baseline Image prefix that predates ImageIr is rejected by configure with a
# clear error; see docs/BUILDING.md.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
WORK="${QWI_WORK_DIR:-${TMPDIR:-/tmp}/quirewise-image-sdk-verify}"
JOBS="${QWI_JOBS:-$( (command -v nproc >/dev/null && nproc) || echo 4 )}"
VERIFY_STATIC="${QWI_VERIFY_STATIC:-1}"
VERIFY_SHARED="${QWI_VERIFY_SHARED:-1}"
VERIFY_ASAN="${QWI_VERIFY_ASAN:-0}"
GEN_ARGS=()
if [ -n "${QWI_CMAKE_GENERATOR:-}" ]; then
    GEN_ARGS=(-G "$QWI_CMAKE_GENERATOR")
fi

die() { echo "error: $*" >&2; exit 2; }
[ -n "${QWI_STATIC_DEPS:-}" ] || die "QWI_STATIC_DEPS is required"
if [ "$VERIFY_SHARED" = "1" ]; then [ -n "${QWI_SHARED_DEPS:-}" ] || die "QWI_SHARED_DEPS is required for the shared build"; fi
mkdir -p "$WORK"
echo "repo:     $REPO_ROOT"
echo "work dir: $WORK"
echo "cmake:    $(cmake --version | head -1)"
if command -v cc >/dev/null; then echo "cc:       $(cc --version | head -1)"; fi

build_variant() {
    local variant="$1" shared="$2" deps="$3"
    local build="$WORK/$variant-build" prefix="$WORK/$variant-prefix" consumer="$WORK/$variant-consumer"
    local deps_pp link_flags=()
    deps_pp="$(printf '%s' "$deps" | tr ':' ';')"
    if [ "$shared" = "ON" ]; then
        # GNU ld needs to resolve the dependency libraries of libquirewise_image.so
        # while linking the consumer executable.  (At run time the SDK's DT_RPATH
        # makes the installed .so self-contained; the link-time path is only for
        # the executable link against a dependency chain in non-system dirs.)
        local rpath_link_dirs="$prefix/lib" dep
        local old_ifs="$IFS"
        IFS=';'
        for dep in $deps_pp; do
            [ -n "$dep" ] && rpath_link_dirs="$rpath_link_dirs:$dep/lib"
        done
        IFS="$old_ifs"
        link_flags=("-DCMAKE_EXE_LINKER_FLAGS=\"-Wl,-rpath-link,$rpath_link_dirs\"")
    fi
    echo
    echo "================ $variant build (shared=$shared) ================"
    rm -rf "$build" "$prefix" "$consumer"
    cmake -S "$REPO_ROOT" -B "$build" "${GEN_ARGS[@]}" -DCMAKE_BUILD_TYPE=Release \
        -DQUIREWISE_IMAGE_SDK_BUILD_SHARED="$shared" \
        -DQUIREWISE_IMAGE_SDK_BUILD_TESTS=ON \
        -DQUIREWISE_IMAGE_SDK_BUILD_EXAMPLES=ON \
        -DQUIREWISE_IMAGE_SDK_WERROR=ON \
        -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_PREFIX_PATH="$deps_pp" > "$WORK/$variant-configure.log" 2>&1 || { tail -40 "$WORK/$variant-configure.log"; return 1; }
    cmake --build "$build" -j"$JOBS" > "$WORK/$variant-build.log" 2>&1 || { tail -60 "$WORK/$variant-build.log"; return 1; }
    ctest --test-dir "$build" --output-on-failure 2>&1 | tee "$WORK/$variant-ctest.log"
    cmake --install "$build" > "$WORK/$variant-install.log" 2>&1
    echo "-- installed artifacts --"
    (cd "$prefix" && find . -type f -o -type l | sort | sed 's#^\./##') > "$WORK/$variant-files.txt"
    cat "$WORK/$variant-files.txt"

    echo "-- external C/C++ consumers against the installed package --"
    cmake -S "$REPO_ROOT/tests/external_consumer" -B "$consumer" "${GEN_ARGS[@]}" -DCMAKE_BUILD_TYPE=Release \
        "${link_flags[@]}" \
        -DCMAKE_PREFIX_PATH="$prefix;$deps_pp" > "$WORK/$variant-consumer-configure.log" 2>&1 || { tail -30 "$WORK/$variant-consumer-configure.log"; return 1; }
    cmake --build "$consumer" -j"$JOBS" > "$WORK/$variant-consumer-build.log" 2>&1 || { tail -40 "$WORK/$variant-consumer-build.log"; return 1; }
    env -u LD_LIBRARY_PATH "$consumer/qwi_external_c" "$REPO_ROOT/tests/fixtures/m61"
    env -u LD_LIBRARY_PATH "$consumer/qwi_external_cpp" "$REPO_ROOT/tests/fixtures/m61"

    if [ "$shared" = "ON" ]; then
        local so
        so="$(ls "$prefix"/lib/libquirewise_image_sdk.so 2>/dev/null | head -1 || true)"
        [ -n "$so" ] || { echo "cannot find shared library under $prefix/lib"; return 1; }
        echo "-- exports (must be exactly 116 qwi_* symbols, nothing else) --"
        nm -D --defined-only "$so" | awk '$2 ~ /^[TDBR]$/ {print $3}' | sort > "$WORK/shared-exports.txt"
        wc -l < "$WORK/shared-exports.txt"
        if grep -Ev '^qwi_' "$WORK/shared-exports.txt" | grep -q .; then
            echo "non-qwi exports found:"; grep -Ev '^qwi_' "$WORK/shared-exports.txt"; return 1
        fi
        [ "$(wc -l < "$WORK/shared-exports.txt")" = "116" ] || { echo "expected 116 exports"; return 1; }
        awk '/^[[:space:]]+qwi_/ {sub(/\r$/, "", $1); print $1}' \
            "$REPO_ROOT/native/cmake/quirewise_image_sdk.def" | sort > "$WORK/expected-exports.txt"
        diff -u "$WORK/expected-exports.txt" "$WORK/shared-exports.txt"
        echo "exports: 116, matching the Windows declaration"
        echo "-- direct NEEDED --"
        readelf -d "$so" | grep NEEDED | tee "$WORK/shared-needed.txt"
        if readelf -d "$so" | grep NEEDED | grep -Eiq 'pdf|qwv|quirewise-cli'; then echo "FORBIDDEN dependency"; return 1; fi
        echo "-- rpath --"
        local paths entry
        paths="$(readelf -d "$so" | sed -n 's/.*(RPATH).*\[\(.*\)\].*/\1/p')"
        echo "$paths"
        [ -n "$paths" ] || die "missing DT_RPATH"
        local -a entries
        IFS=: read -ra entries <<< "$paths"
        for entry in "${entries[@]}"; do
            case "$entry" in
                '$ORIGIN'|'$ORIGIN/'*) ;;
                *) die "unexpected runtime search directory: $entry" ;;
            esac
        done
    fi
    echo "== $variant OK =="
}

if [ "$VERIFY_STATIC" = "1" ]; then
    build_variant static OFF "$QWI_STATIC_DEPS"
fi
if [ "$VERIFY_SHARED" = "1" ]; then
    build_variant shared ON "$QWI_SHARED_DEPS"
fi

if [ "$VERIFY_ASAN" = "1" ]; then
    echo
    echo "================ asan build (static, ASan+UBSan+LSan) ================"
    asan_build="$WORK/asan-build"
    rm -rf "$asan_build"
    static_pp="$(printf '%s' "$QWI_STATIC_DEPS" | tr ':' ';')"
    cmake -S "$REPO_ROOT" -B "$asan_build" "${GEN_ARGS[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DQUIREWISE_IMAGE_SDK_BUILD_SHARED=OFF \
        -DQUIREWISE_IMAGE_SDK_BUILD_TESTS=ON \
        -DQUIREWISE_IMAGE_SDK_BUILD_EXAMPLES=OFF \
        -DCMAKE_C_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
        -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer -g" \
        -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined" \
        -DCMAKE_PREFIX_PATH="$static_pp" > "$WORK/asan-configure.log" 2>&1 || { tail -30 "$WORK/asan-configure.log"; exit 1; }
    cmake --build "$asan_build" -j"$JOBS" > "$WORK/asan-build.log" 2>&1 || { tail -50 "$WORK/asan-build.log"; exit 1; }
    ASAN_OPTIONS="detect_leaks=1:halt_on_error=1:abort_on_error=0" \
    UBSAN_OPTIONS="halt_on_error=1:print_stacktrace=1" \
        ctest --test-dir "$asan_build" --output-on-failure 2>&1 | tee "$WORK/asan-ctest.log"
fi

echo
echo "ALL REQUESTED NATIVE VERIFICATION STEPS PASSED"
